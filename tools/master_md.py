#!/usr/bin/env python3
"""Monta e confere o relatorio MASTER (.md) do GiraOS: narrativa + apendice com o codigo-fonte.

  python3 tools/master_md.py montar   <narrativa.md> <saida.md>  # anexa os arquivos de texto do git
  python3 tools/master_md.py extrair  <MASTER.md> <pasta>         # recria a arvore a partir do apendice
  python3 tools/master_md.py conferir <MASTER.md>                 # extrai e compara byte a byte com o git

Formato do apendice: cada arquivo vira um titulo "## `caminho`" seguido de um bloco cercado por
crases. A cerca tem uma crase a mais que a maior sequencia de crases do proprio arquivo (no minimo
3), entao qualquer conteudo passa sem escapar e sem ambiguidade. Todos os arquivos do repositorio
sao UTF-8 e terminam com quebra de linha; 'montar' recusa os que nao forem, para que 'extrair'
devolva exatamente os mesmos bytes.

Ficam so no .zip: imagens (capturas) e os dois arquivos de dados gerados, grandes demais para ler
num relatorio; cada um tem o seu gerador no proprio apendice.
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import os
import re
import subprocess
import sys
import tempfile

# arquivos de dados gerados: ficam fora do apendice (o .zip os traz prontos)
GERADOS = {
    'ui/font_faces.hpp': 'contornos das fontes Inter, JetBrains Mono e Source Serif 4; gerado por tools/gen_fonts.py',
    'net/roots.hpp': '119 certificados raiz do pacote Mozilla; gerado por tools/gen_roots.py',
}
LINGUAGEM = {
    '.hpp': 'cpp', '.cpp': 'cpp', '.h': 'c', '.c': 'c', '.py': 'python', '.sh': 'bash', '.md': 'markdown',
    '.js': 'javascript', '.json': 'json', '.txt': 'text',
}
TITULO = re.compile(r'^## `([^`]+)`$')
APENDICE = '# Apêndice'


def arquivos_git():
    raiz = subprocess.check_output(['git', 'rev-parse', '--show-toplevel'], text=True).strip()
    nomes = subprocess.check_output(['git', 'ls-files'], cwd=raiz, text=True).splitlines()
    # O relatorio MASTER (.md) documenta a arvore, nao faz parte dela: um
    # relatorio nao pode se conter. Arquivos `GiraOS-Elite-*.md` na raiz sao
    # o proprio relatorio (ex.: o .md da v4.5 publicado no repo) e ficam
    # fora do apendice e da conferencia, como os gerados e os binarios.
    nomes = [n for n in nomes
             if not (n.startswith('GiraOS-Elite-') and n.endswith('.md')
                     and '/' not in n)]
    return raiz, sorted(nomes)


def eh_texto(dados):
    if b'\0' in dados:
        return False
    try:
        dados.decode('utf-8')
    except UnicodeDecodeError:
        return False
    return True


def cerca(texto):
    maior = max((len(m) for m in re.findall(r'`+', texto)), default=0)
    return '`' * max(3, maior + 1)


def linguagem(nome):
    base = os.path.basename(nome)
    if base == 'Makefile':
        return 'makefile'
    if base == 'CMakeLists.txt':
        return 'cmake'
    return LINGUAGEM.get(os.path.splitext(base)[1], 'text')


def montar(narrativa, saida):
    raiz, nomes = arquivos_git()
    incluidos, fora = [], []
    for n in nomes:
        dados = open(os.path.join(raiz, n), 'rb').read()
        if n in GERADOS:
            fora.append((n, len(dados), GERADOS[n]))
        elif n.endswith('.bin') or not eh_texto(dados):
            fora.append((n, len(dados), 'binario'))
        else:
            texto = dados.decode('utf-8')
            if not texto.endswith('\n') or '\r' in texto:
                sys.exit('%s: precisa terminar com \\n e nao ter \\r (senao a extracao nao seria exata)' % n)
            incluidos.append((n, texto))
    corpo = _gira_read(narrativa, encoding='utf-8').rstrip('\n') + '\n'
    if APENDICE in corpo:
        sys.exit('a narrativa nao pode conter o titulo do apendice')
    out = [corpo, '\n---\n\n']
    out.append('%s — Código-fonte completo (%d arquivos)\n\n' % (APENDICE, len(incluidos)))
    binarios = [f for f in fora if f[2] == 'binario']
    gerados = [f for f in fora if f[2] != 'binario']
    out.append('> Mesma árvore do commit incluído no .zip, arquivo por arquivo. '
               'Para recriar a árvore a partir deste relatório: `python3 tools/master_md.py extrair <este.md> <pasta>` '
               '(o script também está aqui embaixo, em `tools/master_md.py`).\n')
    out.append('> Ficam **só no .zip**:\n')
    for n, tam, nota in gerados:
        out.append('> - `%s` (%s KB): %s;\n' % (n, format(round(tam / 1024), ',').replace(',', '.'), nota))
    mb = lambda fs: ('%.1f' % (sum(t for _, t, _ in fs) / 1e6)).replace('.', ',')
    png = [f for f in binarios if f[0].endswith('.png')]
    outros = [f for f in binarios if not f[0].endswith('.png')]
    out.append('> - %d imagens PNG de `docs/capturas/` (%s MB);\n' % (len(png), mb(png)))
    for n, tam, _ in outros:
        out.append('> - `%s` (%s MB, binário);\n' % (n, mb([(n, tam, '')])))
    out.append('> - os binários UEFI compilados, as fixtures de teste e as capturas da vitrine (gerados pelo `./build.sh test`).\n\n')
    for n, _ in incluidos:
        out.append('- `%s`\n' % n)
    out.append('\n')
    for n, texto in incluidos:
        c = cerca(texto)
        out.append('\n## `%s`\n\n%s%s\n%s%s\n' % (n, c, linguagem(n), texto, c))
    with open(saida, 'w', encoding='utf-8', newline='\n') as f:
        f.write(''.join(out))
    print('%s: %d arquivos no apendice, %d so no .zip, %.2f MB' % (saida, len(incluidos), len(fora), os.path.getsize(saida) / 1e6))


def ler_apendice(master):
    linhas = _gira_read(master, encoding='utf-8').split('\n')
    i = next((k for k, l in enumerate(linhas) if l.startswith(APENDICE)), None)
    if i is None:
        sys.exit('apendice nao encontrado')
    arquivos = {}
    while i < len(linhas):
        m = TITULO.match(linhas[i])
        i += 1
        if not m:
            continue
        while i < len(linhas) and linhas[i] == '':
            i += 1
        abre = re.match(r'^(`{3,})[^`]*$', linhas[i]) if i < len(linhas) else None
        if not abre:
            sys.exit('%s: bloco de codigo nao encontrado depois do titulo' % m.group(1))
        fecha, i, conteudo = abre.group(1), i + 1, []
        while i < len(linhas) and linhas[i] != fecha:
            conteudo.append(linhas[i])
            i += 1
        if i >= len(linhas):
            sys.exit('%s: bloco sem fechamento' % m.group(1))
        i += 1
        nome = m.group(1)
        if nome.startswith('/') or '..' in nome.split('/'):
            sys.exit('%s: caminho invalido' % nome)
        arquivos[nome] = '\n'.join(conteudo) + '\n'
    return arquivos


def extrair(master, pasta):
    arquivos = ler_apendice(master)
    for nome, texto in arquivos.items():
        destino = os.path.join(pasta, nome)
        os.makedirs(os.path.dirname(destino) or '.', exist_ok=True)
        with open(destino, 'w', encoding='utf-8', newline='\n') as f:
            f.write(texto)
    print('%d arquivos extraidos em %s' % (len(arquivos), pasta))
    return arquivos


def conferir(master):
    raiz, nomes = arquivos_git()
    with tempfile.TemporaryDirectory() as tmp:
        arquivos = extrair(master, tmp)
        diferentes = [n for n in arquivos if open(os.path.join(tmp, n), 'rb').read() != open(os.path.join(raiz, n), 'rb').read()]
    faltam = [n for n in nomes if n not in arquivos and n not in GERADOS and not n.endswith('.bin') and eh_texto(open(os.path.join(raiz, n), 'rb').read())]
    sobram = [n for n in arquivos if n not in nomes]
    print('conferidos %d arquivos: %d diferentes, %d faltando, %d a mais' % (len(arquivos), len(diferentes), len(faltam), len(sobram)))
    for n in diferentes + faltam + sobram:
        print('  ', n)
    return not (diferentes or faltam or sobram)


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == 'montar':
        montar(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 4 and sys.argv[1] == 'extrair':
        extrair(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 3 and sys.argv[1] == 'conferir':
        sys.exit(0 if conferir(sys.argv[2]) else 1)
    else:
        sys.exit(__doc__)

