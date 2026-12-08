#!/usr/bin/env python3
"""GiraOS Elite — gera uma ISO UEFI hibrida (CD-ROM e disco) para emuladores e pendrive.

  python3 tools/make_iso.py --arch x86_64 --out giraos-x86_64.iso
  python3 tools/make_iso.py --arch arm64 --out giraos-arm64.iso --disk PASTA --cfg "resolucao=1280x720"

Layout (o mesmo das ISOs do Ubuntu desde a 20.10):
- Uma imagem FAT (particao de sistema EFI) com EFI/BOOT/BOOTX64.EFI (ou BOOTAA64.EFI),
  giraos.cfg e a pasta giraos_disk/, que vira /disco no GiraOS.
- O catalogo El Torito da ISO 9660 tem uma entrada so, de plataforma UEFI (0xEF), que
  aponta para essa imagem. A imagem vai anexada no fim da ISO como particao 2 de uma GPT.
  Por isso o firmware acha o sistema lendo o arquivo como CD-ROM (El Torito) ou como
  disco (GPT), e a mesma ISO pode ser gravada num pendrive.
- Nao ha entrada de BIOS: o GiraOS so da boot por UEFI. Quem escolhe BIOS ou UEFI olhando
  a ISO (emuladores como o Zelicra, o UTM e o Vectras) encontra so a opcao UEFI.
- O .EFI tambem fica na arvore ISO 9660 (/EFI/BOOT/), onde os detectores procuram a
  arquitetura pelo nome do arquivo (BOOTX64 ou BOOTAA64).

Requer xorriso e mtools (mformat, mcopy). Nao precisa de root. Depois de gerar, confere a
ISO com o proprio xorriso (catalogo El Torito e GPT) e le a imagem FAT de volta, pela
GPT e pelo catalogo, comparando cada arquivo byte a byte com o original.
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ARCH = {
    'x86_64': ('BOOTX64.EFI', 'X64'),
    'arm64': ('BOOTAA64.EFI', 'ARM64'),
}
SETOR = 512
CLUSTER = 4096


def versao():
    """Versao do sistema, lida de include/versao.hpp."""
    try:
        h = open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'include', 'versao.hpp')).read()
        m = re.search(r'#define GIRAOS_VERSAO "([^"]+)"', h)
        return m.group(1) if m else '?'
    except OSError:
        return '?'


def rodar(cmd, **kw):
    env = dict(os.environ, LC_ALL='C.UTF-8', MTOOLS_SKIP_CHECK='1')
    r = subprocess.run(cmd, capture_output=True, text=True, env=env, **kw)
    if r.returncode != 0:
        sys.exit('falhou: %s\n%s%s' % (' '.join(cmd), r.stdout, r.stderr))
    return r.stdout + r.stderr


def arvore(raiz):
    """{caminho relativo: caminho no disco} de todos os arquivos, mais a lista de pastas."""
    arquivos, pastas = {}, []
    for base, dirs, nomes in os.walk(raiz):
        dirs.sort()
        rel = os.path.relpath(base, raiz)
        if rel != '.':
            pastas.append(rel.replace(os.sep, '/'))
        for n in sorted(nomes):
            caminho = os.path.join(base, n)
            arquivos[os.path.relpath(caminho, raiz).replace(os.sep, '/')] = caminho
    return arquivos, pastas


def tamanho_fat(arquivos, pastas):
    """Bytes da imagem FAT: dados arredondados ao cluster, pastas, FATs e 1 MiB de folga."""
    dados = sum(-(-os.path.getsize(c) // CLUSTER) * CLUSTER for c in arquivos.values())
    dados += (len(pastas) + 1) * 2 * CLUSTER
    total = dados + dados // 64 + (1 << 20)
    mib = max(4, -(-total // (1 << 20)))
    return mib << 20


def montar_esp(esp, img, folga=0):
    """Imagem FAT com o conteudo de esp; folga (bytes, multiplo de 1 MiB) fica livre para gravacoes."""
    arquivos, pastas = arvore(esp)
    tam = tamanho_fat(arquivos, pastas) + folga
    with open(img, 'wb') as f:
        f.truncate(tam)
    rodar(['mformat', '-i', img, '-T', str(tam // SETOR), '-h', '64', '-s', '32', '-v', 'GIRAOS_EFI', '::'])
    for p in pastas:
        rodar(['mmd', '-i', img, '::/' + p])
    for rel, caminho in arquivos.items():
        rodar(['mcopy', '-m', '-i', img, caminho, '::/' + rel])
    return arquivos, tam


def gpt_particoes(iso):
    """Le a GPT da ISO (LBA 1, setores de 512): [(tipo GUID, primeiro LBA, ultimo LBA)]."""
    with open(iso, 'rb') as f:
        f.seek(SETOR)
        h = f.read(92)
        if h[:8] != b'EFI PART':
            sys.exit('ISO sem GPT')
        lba_ent, n, tam_ent = struct.unpack_from('<QII', h, 72)
        f.seek(lba_ent * SETOR)
        tab = f.read(n * tam_ent)
    out = []
    for i in range(n):
        e = tab[i * tam_ent:(i + 1) * tam_ent]
        tipo = e[:16]
        if tipo == bytes(16):
            continue
        primeiro, ultimo = struct.unpack_from('<QQ', e, 32)
        out.append((tipo, primeiro, ultimo))
    return out


# GUID da particao de sistema EFI (C12A7328-F81F-11D2-BA4B-00A0C93EC93B), como fica no disco
GUID_ESP = bytes.fromhex('28732ac11ff8d211ba4b00a0c93ec93b')


def eltorito(iso):
    """Le o catalogo El Torito direto da ISO: [(plataforma, emulacao, LBA de 2048, setores)]."""
    with open(iso, 'rb') as f:
        f.seek(17 * 2048)
        brvd = f.read(2048)
        if brvd[0] != 0 or brvd[1:6] != b'CD001' or not brvd[7:39].startswith(b'EL TORITO SPECIFICATION'):
            sys.exit('ISO sem descritor El Torito no setor 17')
        cat = struct.unpack_from('<I', brvd, 0x47)[0]
        f.seek(cat * 2048)
        c = f.read(2048)
    if c[0] != 1 or c[0x1E:0x20] != b'\x55\xAA':
        sys.exit('catalogo El Torito invalido')
    soma = sum(struct.unpack_from('<16H', c, 0)) & 0xFFFF
    if soma != 0:
        sys.exit('soma do catalogo El Torito nao fecha')
    entradas = []
    plat = c[1]
    ent = c[32:64]
    entradas.append((plat, ent[1], struct.unpack_from('<I', ent, 8)[0], struct.unpack_from('<H', ent, 6)[0], ent[0]))
    k = 64
    while k + 32 <= 2048 and c[k] in (0x90, 0x91):
        plat, n = c[k + 1], struct.unpack_from('<H', c, k + 2)[0]
        for j in range(n):
            ent = c[k + 32 * (j + 1):k + 32 * (j + 2)]
            entradas.append((plat, ent[1], struct.unpack_from('<I', ent, 8)[0], struct.unpack_from('<H', ent, 6)[0], ent[0]))
        k += 32 * (n + 1)
    return entradas


def conferir(iso, arquivos, tam_fat, nome_efi):
    # 1) GPT: particao 2 do tipo sistema EFI, com o tamanho da imagem FAT
    parts = gpt_particoes(iso)
    esp = [p for p in parts if p[0] == GUID_ESP]
    if len(esp) != 1:
        sys.exit('GPT sem exatamente uma particao de sistema EFI: %r' % parts)
    _, primeiro, ultimo = esp[0]
    if (ultimo - primeiro + 1) * SETOR < tam_fat:
        sys.exit('particao EFI menor que a imagem FAT')
    # 2) El Torito: so entradas UEFI (0xEF), sem emulacao, apontando para a mesma imagem
    ents = eltorito(iso)
    if not ents or any(p != 0xEF or em != 0 or boot != 0x88 for p, em, _, _, boot in ents):
        sys.exit('catalogo El Torito deveria ter so entradas UEFI inicializaveis: %r' % ents)
    if ents[0][2] * 4 != primeiro:
        sys.exit('El Torito (LBA %d) e GPT (LBA %d) apontam para lugares diferentes' % (ents[0][2] * 4, primeiro))
    # 3) Le a FAT de volta pela GPT e compara cada arquivo
    with tempfile.TemporaryDirectory() as tmp:
        img = os.path.join(tmp, 'esp.img')
        with open(iso, 'rb') as f, open(img, 'wb') as g:
            f.seek(primeiro * SETOR)
            g.write(f.read(tam_fat))
        for rel, caminho in arquivos.items():
            dst = os.path.join(tmp, 'x')
            rodar(['mcopy', '-n', '-i', img, '::/' + rel, dst])
            if _gira_read(dst, 'rb') != _gira_read(caminho, 'rb'):
                sys.exit('arquivo diferente dentro da FAT: ' + rel)
        # 4) O .EFI tambem na arvore ISO 9660 (detectores de arquitetura olham ali)
        dst = os.path.join(tmp, 'iso.efi')
        rodar(['xorriso', '-osirrox', 'on', '-indev', iso, '-extract', '/EFI/BOOT/' + nome_efi, dst])
        if _gira_read(dst, 'rb') != _gira_read(arquivos['EFI/BOOT/' + nome_efi], 'rb'):
            sys.exit('.EFI da arvore ISO 9660 difere do original')
    rel = rodar(['xorriso', '-indev', iso, '-report_el_torito', 'plain', '-report_system_area', 'plain'])
    return ents, esp[0], rel


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--arch', choices=ARCH, required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--efi', help='padrao: build/<arch>/EFI/BOOT/BOOT*.EFI')
    ap.add_argument('--disk', help='pasta copiada para giraos_disk/ (vira /disco)')
    ap.add_argument('--cfg', help="conteudo de giraos.cfg; ';' separa linhas (ex.: 'resolucao=1280x720')")
    ap.add_argument('--label', help='rotulo do volume ISO (padrao GIRAOS_<ARCH>)')
    ap.add_argument('--leia-me', help='texto extra para o LEIA-ME.TXT da raiz da ISO')
    a = ap.parse_args()

    for prog in ('xorriso', 'mformat', 'mcopy', 'mmd'):
        if not shutil.which(prog):
            sys.exit('%s nao encontrado (apt install xorriso mtools)' % prog)
    raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    nome_efi, sufixo = ARCH[a.arch]
    efi = a.efi or os.path.join(raiz, 'build', a.arch, 'EFI', 'BOOT', nome_efi)
    if not os.path.isfile(efi):
        sys.exit('EFI ausente: %s (rode ./build.sh)' % efi)
    label = a.label or 'GIRAOS_' + sufixo
    if not re.fullmatch(r'[A-Z0-9_]{1,32}', label):
        sys.exit('rotulo invalido (use A-Z, 0-9 e _, ate 32): ' + label)

    with tempfile.TemporaryDirectory() as tmp:
        esp = os.path.join(tmp, 'esp')
        os.makedirs(os.path.join(esp, 'EFI', 'BOOT'))
        shutil.copy(efi, os.path.join(esp, 'EFI', 'BOOT', nome_efi))
        if a.cfg:
            with open(os.path.join(esp, 'giraos.cfg'), 'w', newline='\n') as f:
                f.write(a.cfg.replace(';', '\n').strip() + '\n')
        if a.disk:
            shutil.copytree(a.disk, os.path.join(esp, 'giraos_disk'))
        img = os.path.join(tmp, 'esp.img')
        arquivos, tam_fat = montar_esp(esp, img)
        for rel in arquivos:
            arquivos[rel] = os.path.join(esp, rel)

        iso_raiz = os.path.join(tmp, 'iso')
        os.makedirs(os.path.join(iso_raiz, 'EFI', 'BOOT'))
        shutil.copy(efi, os.path.join(iso_raiz, 'EFI', 'BOOT', nome_efi))
        texto = ('GiraOS Elite %s (%s), imagem UEFI.\r\n'
                 'Inicia so por UEFI (sem BIOS). Use como CD-ROM ou disco num emulador, ou grave num pendrive.\r\n'
                 'Os arquivos do sistema estao na particao EFI (El Torito e GPT): EFI/BOOT/%s, giraos.cfg e giraos_disk/.\r\n'
                 'giraos.cfg (uma chave por linha): modo=auto|nativo|firmware  resolucao=LxA  escala=100|125|150|200\r\n'
                 '  teclado=abnt2|us (layout inicial; muda depois em Ajustes ou com "teclado" no terminal)\r\n'
                 '  rotacao=0|90|180|270 (tela girada; muda depois em Ajustes ou com "tela girar" no terminal).\r\n'
                 % (versao(), a.arch, nome_efi))
        if a.leia_me:
            texto += a.leia_me.replace('\n', '\r\n') + '\r\n'
        with open(os.path.join(iso_raiz, 'LEIA-ME.TXT'), 'w', newline='') as f:
            f.write(texto)

        saida = os.path.abspath(a.out)
        if os.path.exists(saida):
            os.remove(saida)
        rodar(['xorriso', '-as', 'mkisofs', '-iso-level', '3', '-r', '-J', '-joliet-long',
               '-V', label, '-A', 'GiraOS Elite', '-o', saida,
               '-append_partition', '2', '0xef', img, '-appended_part_as_gpt',
               '-e', '--interval:appended_partition_2:all::', '-no-emul-boot',
               iso_raiz])
        ents, esp_part, relatorio = conferir(saida, arquivos, tam_fat, nome_efi)

    print('%s: %.1f MB, %s' % (saida, os.path.getsize(saida) / 1e6, a.arch))
    print('  particao EFI (GPT 2): LBA %d a %d, imagem FAT de %.1f MB com %d arquivos' % (esp_part[1], esp_part[2], tam_fat / 1e6, len(arquivos)))
    print('  El Torito: %d entrada(s) UEFI, sem emulacao; nenhuma entrada de BIOS' % len(ents))
    print('  conferido: catalogo, GPT e cada arquivo da FAT iguais ao original')
    if os.environ.get('GIRAOS_ISO_VERBOSO'):
        print(relatorio)


if __name__ == '__main__':
    main()

