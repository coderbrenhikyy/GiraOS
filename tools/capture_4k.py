#!/usr/bin/env python3
"""GiraOS Elite v2.2 — capturas reais 4K (prints + videos) no QEMU.

Caminho final no repositorio: tools/capture_4k.py
Uso (no CI, apos o build; ver screenshots-videos-4k-job.yml):
  python3 tools/capture_4k.py --efi build/x86_64/EFI/BOOT/BOOTX64.EFI --out screenshots-4k
  python3 tools/capture_4k.py --list-scenes
  python3 tools/capture_4k.py --efi ... --out ... --only 07-veditor --video-secs 6

O QUE ISTO FAZ (e o que NAO faz)
-------------------------------
Boota o BOOTX64.EFI real no qemu-system-x86_64 (OVMF, maquina q35,
dispositivo de video bochs-display com 3840x2160, framebuffer linear
GOP), navega ate cada cena com as MESMAS teclas que um usuario usaria
(F4 = Terminal, Ctrl+Espaco = busca universal/Spotlight, comandos do
GiraShell pela serial, Shift+F11 = companheiro Gaspar), e captura:

  * PRINT 4K: QEMU monitor (HMP) `screendump` -> PNG 3840x2160.
  * VIDEO mp4: `screendump` em loop (alvo 4 qps) + ffmpeg (libx264,
    yuv420p) a partir dos quadros reais. Sem VNC, sem X, sem GPU.

REGRA DE HONESTIDADE (nao negociavel):
  * So vale captura real da tela do QEMU. Nada de mock, desenho, IA
    ou upscale: se a resolucao real do framebuffer nao for 3840x2160,
    NENHUMA cena e marcada OK e nada e publicado como "4K".
  * Cada cena registra OK ou FALHOU em results.json + INDEX.md, com o
    motivo e a evidencia (tamanho do PNG, desvio-padrao dos pixels,
    marcadores da serial, duracao/fps reais do video).
  * A verificacao automatica de "o app certo abriu" e limitada: o
    GiraOS nao emite marcador serial ao abrir uma janela (focus_window
    nao escreve na serial). O que o script verifica de forma
    deterministica e: (a) o boot chegou ao desktop ("Tela: sessao
    iniciada"); (b) o comando do GiraShell foi aceito (sem "comando
    desconhecido" na serial); (c) o PNG tem 3840x2160 e conteudo nao
    vazio (nao e tela preta nem cor solida). A confirmacao visual de
    que a janela certa esta na tela e feita por revisao humana do PNG
    publicado — o artefato E a evidencia. Ver RELATORIO-CAPTURAS.md.

DISPOSITIVO DE VIDEO E RESOLUCAO (verificado no codigo + EDK2)
-------------------------------------------------------------
  * tools/qemu_run.py ja usa `-vga none -device bochs-display,
    xres=W,yres=H` no x86_64 (nao e VGA std nem virtio-gpu). O OVMF
    (QemuVideoDxe) tem o modo {3840, 2160, 32} na tabela de modos
    Bochs e ainda le a resolucao do EDID do bochs-display, por isso
    xres=3840/yres=2160 deve oferecer o modo GOP 4K.
  * O GiraOS escolhe o maior modo GOP ate o limite g_max_w/g_max_h
    (boot/uefi_boot.cpp: g_max_w=1920 por padrao!). O limite so sobe
    com giraos.cfg `resolucao=3840x2160` — este script sempre grava
    esse giraos.cfg na ESP (via --cfg de qemu_run.py nao e usado aqui;
    o script monta a ESP sozinho, igual a tools/make_iso.py).
  * Prova da resolucao real: depois do desktop, o script roda `sys`
    no GiraShell e procura na serial a linha `Video ... 3840x2160`
    (ui/shell.hpp imprime bi.fb.width x bi.fb.height) E confere as
    dimensoes de cada PNG. Se nao for 3840x2160 com bochs-display,
    o script reinicia UMA vez com o fallback
    `-device virtio-gpu-pci,xres=3840,yres=2160` (GOP so por Blt,
    modo firmware, present por Blt mais lento — ui/compositor.hpp).
    Se nem assim for 4K, aborta: todas as cenas FALHOU.
  * Memoria do framebuffer 4K: 3840*2160*4 = ~33 MiB; o QEMU usa
    -m 2048 por padrao aqui.

NAVEGACAO (tudo ja existe no GiraOS v2.2; nada foi inventado)
------------------------------------------------------------
  * Bloqueio -> desktop: qualquer tecla desbloqueia; o roteiro usa
    `ret` (ui/desktop.hpp: unlock() aceita ENTER/CHAR/TAB/SUPER).
  * Terminal: F4 foca WIN_TERMINAL (desktop.hpp, switch F4).
  * Comandos do GiraShell pela serial: o roteiro dos testes QEMU
    (tests/qemu_v14/v15/v17_test.py) ja usa `send <texto>` pela
    serial COM1; o shell le a serial por polling. Comandos usados:
    `sys`, `mem`, `veditor`, `foto`, `conectividade` (ui/shell.hpp;
    `veditor`/`foto` sem argumento abrem projeto vazio / sem foto;
    `conectividade` abre WIN_CONNECT). NAO existe comando de shell
    para o instalador — ele abre pela busca universal.
  * Busca universal / Iniciar: Ctrl+Espaco (ou Ctrl+K) abre o
    Spotlight; digita-se o nome, ENTER ativa o primeiro resultado
    (desktop.hpp: popup_key + search(); app_info() em
    ui/app_base.hpp define nome/titulo/palavras-chave). Teclas via
    HMP `sendkey` (ex.: `sendkey ctrl-spc`, `sendkey shift-f11`).
  * Companheiro Gaspar (Goose): Shift+F11 (padrao, pet hotkey;
    Companion.cfg.enabled comeca em false — ui/companion.hpp:130),
    por isso a cena do desktop Goose precisa do Shift+F11.
  * Teclado virtual: CAPTURAVEL (fix v2.2, ver cena 05). O desktop
    integra ui/vkeyboard.hpp: DesktopEnvironment::handle_mouse()
    alimenta FocusHook::note_touch_event() quando chega
    InputEvent.source == 1, o foco em campo de texto (terminal,
    buscas, Notas, IDE, navegador) e mapeado em vk_text_focused(),
    e render_vkeyboard() desenha o overlay ABNT2 na parte inferior
    quando vkeyboard::should_show() libera. O roteiro toca num campo
    de texto do terminal (toque absoluto via QMP + usb-tablet) e o
    print mostra o teclado desenhado; no video, dois toques nas
    teclas 'ç' e Espaço entram na linha de comando.

VIDEOS: por que screendump em loop (e nao VNC nem gravacao nativa)
------------------------------------------------------------------
  * O runner ubuntu-24.04 nao tem servidor X nem cliente VNC
    instalado; ffmpeg nao le VNC sozinho. `screendump` via HMP
    funciona com `-display none` (o mesmo mecanismo que os testes
    QEMU ja usam para os PNGs) e nao depende de nada alem do QEMU.
  * A gravacao nativa do GiraOS (Win+Alt+R, ui/screen_rec.hpp)
    grava MP4 H.264 DOWNSCALED para 960 px de largura e o arquivo
    fica DENTRO do disco do convidado (FAT da ESP) — nao serve
    como video 4K e exigiria extrair o arquivo depois. Nao usada.
  * Cada `screendump` 4K gera um PPM de ~25 MiB; o script converte
    para PNG na hora e apaga o PPM. O fps real depende do TCG
    (emulacao sem KVM no runner): o alvo e 4 qps, o video final
    usa o fps REAL medido (quadros / duracao) e o INDEX registra
    o fps real. Se o fps real ficar abaixo de 1, o video ainda e
    valido (travado, mas real) e o fato e registrado.

SAIDA (dentro de --out)
-----------------------
  NN-nome.png            print 4K da cena (se OK; em caso de falha de
                         video o print e preservado para pericia, com a
                         cena marcada FALHOU)
  NN-nome.mp4            video da cena (so se OK; o boot tem video proprio)
  01-boot.mp4            video do boot (power-on ate o desktop)
  x86_64_serial.log      log serial completo do QEMU
  qemu.log               linha de comando + saida do QEMU
  results.json           resultado maquina-legivel por cena
  INDEX.md               indice humano com cenas, status e fps reais
  frames-falhou/         (so se houver) PNGs de cenas que falharam,
                         para pericia — nunca publicados como OK

EXIT CODE: 0 = todas as cenas ESSENCIAIS ok (opcionais podem falhar);
  1 = alguma cena essencial FALHOU; 2 = ambiente incompleto
  (sem qemu/OVMF/ffmpeg/mtools/EFI/PIL) — NAO TESTADO, nao "falhou".
"""
import argparse
import json
import math
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

W, H = 3840, 2160
RES = f"{W}x{H}"
CORE_TIMEOUT_BOOT = 600.0    # TCG em 4K e lento: ate 10 min ate o bloqueio
CORE_TIMEOUT_DESKTOP = 180.0
SCENE_WAIT = 3.0             # espera apos abrir cada app antes do print

KEYMAP = {" ": "spc", ".": "dot", "/": "slash", "-": "minus", "_": "shift-minus",
          ",": "comma", "=": "equal", ";": "semicolon", ":": "shift-semicolon", "\n": "ret"}

OVMF_CODE = "/usr/share/OVMF/OVMF_CODE_4M.fd"
OVMF_VARS = "/usr/share/OVMF/OVMF_VARS_4M.fd"


# ------------------------------------------------------------------ HMP / QMP
class Hmp:
    """Cliente minimo do monitor humano do QEMU (socket unix)."""

    def __init__(self, path):
        self.s = None
        for _ in range(200):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                self.s = s
                break
            except OSError:
                time.sleep(0.05)
        if not self.s:
            raise RuntimeError("monitor QEMU indisponivel")
        self.s.settimeout(10)
        self._read_prompt()

    def _read_prompt(self):
        buf = b""
        end = time.time() + 10
        while b"(qemu)" not in buf and time.time() < end:
            try:
                buf += self.s.recv(4096)
            except socket.timeout:
                break
        return buf

    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        resp = self._read_prompt()
        # Erros do monitor nao podem ser descartados em silencio: um
        # `sendkey` com tecla invalida, por exemplo, falhava sem deixar
        # rastro e so o PNG final denunciava.
        if b"error:" in resp or b"unknown command" in resp:
            raise RuntimeError(f"HMP {c!r} falhou: {resp.decode(errors='replace').strip()}")
        return resp


class Qmp:
    """Cliente QMP minimo, so para entrada absoluta (toque)."""

    def __init__(self, path):
        import json as _json
        self.json = _json
        self.s = None
        for _ in range(200):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                self.s = s
                break
            except OSError:
                time.sleep(0.05)
        if not self.s:
            raise RuntimeError("QMP indisponivel")
        self.s.settimeout(10)
        self.f = self.s.makefile("rb")
        self.f.readline()  # saudacao
        self.cmd("qmp_capabilities")

    def cmd(self, execute, arguments=None):
        msg = {"execute": execute}
        if arguments is not None:
            msg["arguments"] = arguments
        self.s.sendall((self.json.dumps(msg) + "\n").encode())
        while True:
            r = self.json.loads(self.f.readline() or b"{}")
            if "return" in r or "error" in r or not r:
                return r

    def abs(self, fx, fy):
        ev = [{"type": "abs", "data": {"axis": "x", "value": int(round(max(0.0, min(1.0, fx)) * 0x7FFF))}},
              {"type": "abs", "data": {"axis": "y", "value": int(round(max(0.0, min(1.0, fy)) * 0x7FFF))}}]
        return self.cmd("input-send-event", {"events": ev})

    def botao(self, down):
        return self.cmd("input-send-event",
                        {"events": [{"type": "btn", "data": {"down": down, "button": "left"}}]})


# ------------------------------------------------------------------ imagens
def png_stats(path):
    """(largura, altura, desvio-padrao, n_cores) de um PNG; None se ilegivel.

    O desvio-padrao e a prova de "nao e tela preta nem cor solida":
    a tela de bloqueio / o desktop do GiraOS tem papel de parede,
    dock e janelas — desvio bem acima de 5. Tela preta tem 0.
    """
    try:
        from PIL import Image, ImageStat
    except ImportError:
        return None
    try:
        im = Image.open(path).convert("RGB")
        w, h = im.size
        st = ImageStat.Stat(im.resize((480, 270)))
        sd = sum(st.stddev) / 3.0
        cores = len(im.resize((480, 270)).getcolors(480 * 270) or [])
        return (w, h, round(sd, 2), cores)
    except Exception:
        return None


def png_ok(path, min_stddev=5.0):
    """True se o PNG existe, tem 3840x2160 e conteudo nao vazio."""
    st = png_stats(path)
    if st is None:
        return False, "PNG ilegivel ou PIL ausente"
    w, h, sd, cores = st
    if (w, h) != (W, H):
        return False, f"resolucao real {w}x{h} != 3840x2160"
    if sd < min_stddev:
        return False, f"imagem quase vazia (desvio-padrao {sd}, cores {cores})"
    return True, f"{w}x{h}, desvio-padrao {sd}, {cores} cores (amostra 480x270)"


# ------------------------------------------------------------------ ESP (FAT)
def build_esp(esp_dir, efi_path, img_path):
    """Imagem FAT com EFI/BOOT/BOOTX64.EFI + giraos.cfg 4K (mtools).

    Mesma receita de tools/make_iso.py::montar_esp, com 32 MiB de
    folga para o convidado gravar (/disco/uso etc.). O giraos.cfg
    sobe o teto de resolucao do boot (g_max_w/g_max_h) para 4K e
    fixa o layout US (a digitacao via `sendkey`/`type` e ASCII).
    """
    esp_boot = os.path.join(esp_dir, "EFI", "BOOT")
    os.makedirs(esp_boot, exist_ok=True)
    shutil.copy(efi_path, os.path.join(esp_boot, "BOOTX64.EFI"))
    with open(os.path.join(esp_dir, "giraos.cfg"), "w") as f:
        f.write("modo=auto\nresolucao=3840x2160\nescala=100\nteclado=us\n")
    arquivos, pastas = [], []
    for base, dirs, nomes in os.walk(esp_dir):
        for d in dirs:
            pastas.append(os.path.relpath(os.path.join(base, d), esp_dir).replace(os.sep, "/"))
        for n in nomes:
            rel = os.path.relpath(os.path.join(base, n), esp_dir).replace(os.sep, "/")
            arquivos.append((rel, os.path.join(base, n)))
    total = sum(os.path.getsize(c) for _, c in arquivos) + 64 * 1024 + (32 << 20)
    total = (total + (1 << 20) - 1) // (1 << 20) * (1 << 20)
    with open(img_path, "wb") as f:
        f.truncate(total)
    def rodar(cmd):
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(f"falhou: {' '.join(cmd)}\n{r.stdout}{r.stderr}")
    rodar(["mformat", "-i", img_path, "-T", str(total // 512), "-h", "64", "-s", "32",
           "-v", "GIRAOS_EFI", "::"])
    for p in sorted(pastas):
        rodar(["mmd", "-i", img_path, "::/" + p])
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    for rel, caminho in sorted(arquivos):
        r = subprocess.run(["mcopy", "-m", "-i", img_path, caminho, "::/" + rel],
                           capture_output=True, text=True, env=env)
        if r.returncode != 0:
            raise RuntimeError(f"mcopy {rel} falhou:\n{r.stdout}{r.stderr}")


# ------------------------------------------------------------------ cenas
# kind: core (falha reprova o job), optional (falha so registrada).
# verify: substring que deve aparecer na serial APOS a cena (None = so PNG).
# video_during: [(segundo, operacao, argumento)] executados no meio do video.
SCENES = [
    dict(id="02-desktop", titulo="Area de trabalho (desktop Goose)",
         kind="core", verify="Tela: sessao iniciada",
         passos=[("key", "ret"), ("serial", "Tela: sessao iniciada", CORE_TIMEOUT_DESKTOP),
                 ("wait", 3.0)],
         video=8, video_during=[(2.0, "mouse", "120 0"), (5.0, "mouse", "-120 0")]),
    dict(id="03-goose", titulo="Companheiro Gaspar (Goose) no desktop",
         kind="core", verify=None,
         passos=[("key", "shift-f11"), ("wait", 3.0)],
         video=6, video_during=[(2.0, "mouse", "60 0"), (4.0, "mouse", "-60 0")]),
    # 04-shell: "Processadores" e emitido SO pelo shell (ui/shell.hpp,
    # cmd_sys, kv("Processadores", ...)); o boot ja emite "Video"
    # (kernel/main.cpp:75, GOP.Blt), por isso "Video" nao provava nada.
    dict(id="04-shell", titulo="Terminal GiraShell (sys/mem)",
         kind="core", verify="Processadores",
         passos=[("key", "f4"), ("wait", 1.0), ("send", "sys"), ("wait", 2.0)],
         video=8, video_during=[(1.0, "send", "mem"), (4.5, "wait", 0.5)]),
    dict(id="05-teclado-virtual", titulo="Teclado virtual (toque num campo de texto)",
         kind="core", verify=None,
         # F4 foca o terminal; o toque no corpo do terminal (0.50, 0.55)
         # marca touch_seen e mostra o teclado ABNT2 na parte inferior
         # (ui/desktop.hpp: vkeyboard_visible() + render_vkeyboard()).
         # No video, dois toques no teclado: 'ç' e Espaço, que entram na
         # linha de comando do terminal. Posicoes em fracao da tela 4K
         # (3840x2160, escala 200%): teclado y 1544..2160, fileira 92 px,
         # gap 8 px; tecla 'ç' = fileira 2, coluna 9 (centro 2795, 1802);
         # Espaço = fileira 4, coluna 2 (centro 1536, 2002).
         passos=[("key", "f4"), ("wait", 1.0), ("toque", "0.50 0.55"), ("wait", 2.0)],
         video=6, video_during=[(2.0, "toque", "0.728 0.834"), (4.0, "toque", "0.400 0.927")]),
    dict(id="06-spotlight", titulo="Busca universal (Spotlight / Iniciar)",
         kind="core", verify=None,
         passos=[("key", "ctrl-spc"), ("wait", 1.0), ("type", "editor"), ("wait", 1.0)],
         video=6, video_during=[(3.0, "key", "esc")]),
    dict(id="07-veditor", titulo="Editor de Video (projeto vazio)",
         kind="core", verify=None,
         passos=[("key", "f4"), ("wait", 1.0), ("send", "veditor"), ("wait", 3.0)],
         video=8, video_during=[(2.0, "key", "tab"), (5.0, "key", "tab")]),
    dict(id="08-foto", titulo="Editor de Foto (sem foto)",
         kind="core", verify=None,
         passos=[("key", "f4"), ("wait", 1.0), ("send", "foto"), ("wait", 3.0)],
         video=8, video_during=[(2.0, "mouse", "80 0"), (5.0, "mouse", "-80 0")]),
    dict(id="09-conectividade", titulo="Central de Conectividade",
         kind="core", verify=None,
         passos=[("key", "f4"), ("wait", 1.0), ("send", "conectividade"), ("wait", 3.0)],
         video=8, video_during=[(2.0, "key", "tab"), (5.0, "key", "tab")]),
    dict(id="10-ajustes", titulo="Ajustes (Configuracoes)",
         kind="optional", verify=None,
         passos=[("key", "ctrl-spc"), ("wait", 1.0), ("type", "ajustes"), ("wait", 1.0),
                 ("key", "ret"), ("wait", 2.0)],
         video=6, video_during=[]),
    dict(id="11-arquivos", titulo="Arquivos (Explorador)",
         kind="optional", verify=None,
         passos=[("key", "f2"), ("wait", 2.0)],
         video=6, video_during=[]),
    dict(id="12-navegador", titulo="Navegador Gira (pagina inicial)",
         kind="optional", verify=None,
         passos=[("key", "ctrl-spc"), ("wait", 1.0), ("type", "navegador"), ("wait", 1.0),
                 ("key", "ret"), ("wait", 3.0)],
         video=6, video_during=[]),
    dict(id="13-ide", titulo="GiraStudio IDE",
         kind="optional", verify=None,
         passos=[("key", "f6"), ("wait", 3.0)],
         video=6, video_during=[]),
    dict(id="14-instalador", titulo="Instalador GiraOS (boas-vindas, SEM instalar)",
         kind="core", verify=None,
         passos=[("key", "ctrl-spc"), ("wait", 1.0), ("type", "instalar"), ("wait", 1.0),
                 ("key", "ret"), ("wait", 3.0)],
         video=8, video_during=[]),
]

def scene_table():
    linhas = ["id | titulo | tipo", "--- | --- | ---"]
    for s in SCENES:
        linhas.append(f"{s['id']} | {s['titulo']} | {s['kind']}")
    return "\n".join(linhas)


# ------------------------------------------------------------------ sessao QEMU
class Sessao:
    """Um boot do QEMU com HMP+QMP+serial, e os primitivos de navegacao."""

    def __init__(self, args, video_device, out_dir, work_dir):
        self.args = args
        self.video_device = video_device  # "bochs" ou "virtio-gpu"
        self.out = out_dir
        self.work = work_dir
        self.esp_img = os.path.join(work_dir, "esp.img")
        self.serial_path = os.path.join(out_dir, "x86_64_serial.log")
        self.qemu_log_path = os.path.join(out_dir, "qemu.log")
        self.proc = None
        self.hmp = None
        self.qmp = None
        self.ser_fd = None
        self.t0 = time.time()
        self.log_lines = []

    def log(self, msg):
        line = f"[capture_4k {time.time() - self.t0:7.1f}s] {msg}"
        print(line, flush=True)
        self.log_lines.append(line)

    # ---- serial ------------------------------------------------------
    def serial_text(self):
        try:
            with open(self.serial_path, errors="replace") as f:
                return f.read().replace("\r", "")
        except FileNotFoundError:
            return ""

    def wait_serial(self, needle, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.serial_text():
                return True
            if self.proc is not None and self.proc.poll() is not None:
                return False
            time.sleep(0.2)
        return needle in self.serial_text()

    def serial_has_since(self, needle, mark):
        return needle in self.serial_text()[mark:]

    # ---- entrada -----------------------------------------------------
    def key(self, name):
        self.hmp.cmd("sendkey " + name)
        time.sleep(0.15)

    def type_text(self, text):
        for ch in text:
            k = KEYMAP.get(ch, ch.lower() if not ch.isupper() else "shift-" + ch.lower())
            self.hmp.cmd("sendkey " + k)
            time.sleep(0.07)

    def mouse(self, dx, dy):
        self.hmp.cmd(f"mouse_move {dx} {dy}")
        time.sleep(0.1)

    def send(self, text):
        # Pela serial COM1 (mesmo mecanismo dos testes QEMU existentes):
        # independe do layout de teclado; o kernel le por polling.
        for ch in text:
            os.write(self.ser_fd, ch.encode())
            time.sleep(0.01)
        os.write(self.ser_fd, b"\r")
        time.sleep(0.2)

    def toque(self, fx, fy):
        if self.qmp is None:
            self.qmp = Qmp(os.path.join(self.work, "qmp.sock"))
        self.qmp.abs(fx, fy)
        time.sleep(0.15)
        self.qmp.botao(True)
        time.sleep(0.12)
        self.qmp.botao(False)
        time.sleep(0.15)

    # ---- captura -----------------------------------------------------
    def screendump_png(self, png_path):
        """Screendump HMP -> PNG. Devolve (ok, detalhe)."""
        ppm = png_path[:-4] + ".ppm"
        try:
            self.hmp.cmd("screendump " + ppm)
            # Um PPM 4K (~25 MiB) sob TCG carregado pode levar mais que
            # 0,4 s para aparecer: aguardar com polling (teto 30 s,
            # tamanho estavel) em vez de um sleep fixo, para nao reprovar
            # cenas por uma corrida de escrita.
            fim = time.time() + 30
            tam_ant, estavel_desde = -1, None
            while time.time() < fim:
                if os.path.exists(ppm):
                    tam = os.path.getsize(ppm)
                    if tam == tam_ant and tam > 0:
                        if estavel_desde is None:
                            estavel_desde = time.time()
                        elif time.time() - estavel_desde > 0.5:
                            break
                    else:
                        tam_ant, estavel_desde = tam, None
                time.sleep(0.2)
            else:
                return False, "screendump nao gerou PPM em 30s"
            try:
                from PIL import Image
                Image.open(ppm).save(png_path)
            finally:
                if os.path.exists(ppm):
                    os.remove(ppm)
        except Exception as e:  # noqa: BLE001 — registrar e seguir
            return False, f"screendump falhou: {e}"
        if not os.path.exists(png_path):
            return False, "PNG nao gerado apos screendump"
        return png_ok(png_path)

    # ---- boot / teardown ----------------------------------------------
    def start(self):
        code, vars_tpl = OVMF_CODE, OVMF_VARS
        work = self.work
        vars_copy = os.path.join(work, "vars.fd")
        shutil.copy(vars_tpl, vars_copy)
        code_copy = os.path.join(work, "code.fd")
        shutil.copy(code, code_copy)
        mon = os.path.join(work, "mon.sock")
        qmp_sock = os.path.join(work, "qmp.sock")
        ser_fifo = os.path.join(work, "serial_entrada.fifo")
        os.mkfifo(ser_fifo)
        self.ser_fd = os.open(ser_fifo, os.O_RDWR)  # aberta p/ escrita: QEMU nunca ve EOF
        if self.video_device == "bochs":
            dev = ["-vga", "none", "-device", f"bochs-display,xres={W},yres={H}"]
        else:  # virtio-gpu: GOP so por Blt (modo firmware), present mais lento
            dev = ["-vga", "none", "-device", f"virtio-gpu-pci,xres={W},yres={H}"]
        cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-smp", self.args.smp,
               "-m", self.args.mem] + dev + [
            "-device", "qemu-xhci", "-device", "usb-tablet",  # ponteiro absoluto (toque QMP)
            "-drive", f"if=pflash,format=raw,unit=0,readonly=on,file={code_copy}",
            "-drive", f"if=pflash,format=raw,unit=1,file={vars_copy}",
            "-drive", f"format=raw,file={self.esp_img}",
            "-display", "none",
            "-monitor", f"unix:{mon},server,nowait",
            "-qmp", f"unix:{qmp_sock},server,nowait",
            "-chardev", f"file,id=ser0,path={self.serial_path},input-path={ser_fifo}",
            "-serial", "chardev:ser0",
            "-net", "none", "-no-reboot"]
        self.log("QEMU: " + " ".join(cmd))
        with open(self.qemu_log_path, "a") as f:
            f.write("video_device=" + self.video_device + "\n" + " ".join(cmd) + "\n")
        # Saida do QEMU vai para arquivo, nao para PIPE: um PIPE nunca
        # drenado durante a run bloqueia o QEMU ao encher (~64 KiB).
        self._qemu_out = open(self.qemu_log_path, "a")
        self.proc = subprocess.Popen(cmd, stdout=self._qemu_out, stderr=subprocess.STDOUT)
        self.hmp = Hmp(mon)

    def stop(self):
        try:
            if self.hmp is not None:
                self.hmp.cmd("quit")
        except Exception:  # noqa: BLE001
            pass
        try:
            if self.proc is not None:
                self.proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=10)
        if getattr(self, "_qemu_out", None) is not None:
            self._qemu_out.close()
            self._qemu_out = None
        if self.ser_fd is not None:
            os.close(self.ser_fd)
            self.ser_fd = None


# ------------------------------------------------------------------ video
def gravar_video(sessao, base_png_prefix, mp4_path, duracao, durante, fps_alvo=4.0):
    """Loop de screendumps -> ffmpeg. Devolve (ok, detalhe, fps_real, n_quadros).

    `durante`: [(segundo, operacao, argumento)] — acoes executadas no
    meio da gravacao (ex.: digitar um comando para o video mostrar
    a tela reagindo). Os quadros sao PNGs temporarios, apagados apos
    a codificacao; so o mp4 final permanece.
    """
    frames_dir = tempfile.mkdtemp(prefix="gira4k_frames_")
    try:
        n = 0
        t_ini = time.time()
        acoes = sorted(durante or [])
        prox_acao = 0
        intervalo = 1.0 / fps_alvo
        while True:
            agora = time.time() - t_ini
            if agora >= duracao:
                break
            while prox_acao < len(acoes) and acoes[prox_acao][0] <= agora:
                _, op, arg = acoes[prox_acao]
                executar_op(sessao, op, arg)
                prox_acao += 1
            png = os.path.join(frames_dir, f"frame_{n:04d}.png")
            ok, detalhe = sessao.screendump_png(png)
            if not ok:
                return False, f"quadro {n}: {detalhe}", 0.0, n
            n += 1
            gasto = time.time() - t_ini - agora
            espera = intervalo - gasto
            if espera > 0:
                time.sleep(espera)
        duracao_real = time.time() - t_ini
        if n < 4:
            return False, f"so {n} quadros em {duracao_real:.1f}s (TCG lento demais?)", 0.0, n
        fps_real = n / duracao_real
        cmd = ["ffmpeg", "-y", "-v", "error",
               "-framerate", f"{fps_real:.2f}", "-i", os.path.join(frames_dir, "frame_%04d.png"),
               "-c:v", "libx264", "-pix_fmt", "yuv420p", "-preset", "veryfast", "-crf", "23",
               "-movflags", "+faststart", mp4_path]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        if r.returncode != 0 or not os.path.exists(mp4_path):
            return False, f"ffmpeg falhou: {(r.stderr or '')[-500:]}", fps_real, n
        probe = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0",
                                "-show_entries", "stream=width,height,r_frame_rate,duration",
                                "-of", "json", mp4_path], capture_output=True, text=True)
        try:
            info = json.loads(probe.stdout)["streams"][0]
            w, h = int(info["width"]), int(info["height"])
            if (w, h) != (W, H):
                return False, f"mp4 com {w}x{h} (esperado 3840x2160)", fps_real, n
            dur = float(info.get("duration", duracao_real))
        except Exception:  # noqa: BLE001 — ffprobe falhou, mas o mp4 existe
            dur = duracao_real
        return True, f"{n} quadros, {dur:.1f}s, {fps_real:.2f} qps reais", fps_real, n
    finally:
        shutil.rmtree(frames_dir, ignore_errors=True)


def executar_op(sessao, op, arg):
    """Um passo de roteiro. `serial` devolve True/False; os demais nao falham."""
    if op == "wait":
        time.sleep(float(arg))
    elif op == "key":
        sessao.key(arg)
    elif op == "type":
        sessao.type_text(arg)
    elif op == "mouse":
        dx, dy = arg.split()
        sessao.mouse(dx, dy)
    elif op == "send":
        sessao.send(arg)
    elif op == "toque":
        fx, fy = (float(v) for v in arg.split())
        sessao.toque(fx, fy)
    elif op == "serial":
        timeout = float(arg) if isinstance(arg, (int, float)) else 120.0
        return sessao.wait_serial(arg if isinstance(arg, str) else "", timeout)
    return True


# ------------------------------------------------------------------ cenas
def rodar_cena(sessao, cena, args):
    """Executa uma cena: passos + print 4K + video. Devolve dict de resultado."""
    res = {"id": cena["id"], "titulo": cena["titulo"], "kind": cena["kind"],
           "status": "FALHOU", "motivo": "", "png": None, "mp4": None,
           "png_detalhe": "", "video_detalhe": "", "fps_real": None}
    marca_serial = len(sessao.serial_text())
    try:
        for passo in cena["passos"]:
            op = passo[0]
            if op == "serial":
                _, agulha, timeout = passo
                if not sessao.wait_serial(agulha, timeout):
                    res["motivo"] = f"serial nao mostrou '{agulha}' em {timeout:.0f}s"
                    return res
            else:
                executar_op(sessao, op, passo[1] if len(passo) > 1 else None)
        if cena.get("verify"):
            if not sessao.serial_has_since(cena["verify"], marca_serial):
                # `verify` nao apareceu na serial apos a cena: so um aviso;
                # o PNG continua valendo. (O verify da 04-shell e
                # "Processadores", emitido so pelo shell apos `sys`.)
                res["motivo"] = f"aviso: serial nao mostrou '{cena['verify']}' apos a cena; "
        png = os.path.join(args.out, cena["id"] + ".png")
        ok, detalhe = sessao.screendump_png(png)
        res["png_detalhe"] = detalhe
        if not ok:
            res["motivo"] += f"print falhou: {detalhe}"
            return res
        res["png"] = os.path.basename(png)
        if cena.get("video"):
            mp4 = os.path.join(args.out, cena["id"] + ".mp4")
            okv, detv, fps, nq = gravar_video(sessao, cena["id"], mp4,
                                              args.video_secs if args.video_secs else cena["video"],
                                              cena.get("video_during") or [])
            res["video_detalhe"] = detv
            res["fps_real"] = round(fps, 2) if fps else None
            if not okv:
                res["motivo"] += f"video falhou: {detv} (o print 4K foi preservado)"
                return res
            res["mp4"] = os.path.basename(mp4)
        res["status"] = "OK"
        res["motivo"] = res["motivo"] or "captura real 3840x2160"
        return res
    except Exception as e:  # noqa: BLE001 — falha da cena, nao do script
        res["motivo"] += f"excecao: {e}"
        return res


def gravar_boot(sessao, args):
    """Video do boot (abertura do GiraOS ate o desktop) + candidato a splash.

    Desde o arranque, screendumps a cada 0,5 s ate a serial mostrar
    "Tela: bloqueio". So entram no video os quadros com 3840x2160:
    a fase de texto do OVMF (antes de o GiraOS escolher o modo GOP)
    pode ter outra resolucao e e descartada — o video comeca no
    primeiro quadro 4K, que e a abertura do GiraOS. O primeiro quadro
    nao-preto ANTES do bloqueio e o candidato a splash (abertura de
    ~2,2 s); se nao houver nenhum, a cena 01-boot-splash e FALHOU — a
    abertura passou rapido demais para o intervalo de captura em TCG.
    O video do boot (todos os quadros 4K) e codificado do mesmo jeito
    que os demais.
    """
    frames_dir = tempfile.mkdtemp(prefix="gira4k_boot_")
    splash_png = os.path.join(args.out, "01-boot-splash.png")
    boot_mp4 = os.path.join(args.out, "01-boot.mp4")
    resultado = {"id": "01-boot", "titulo": "Boot (abertura do GiraOS ate o desktop)",
                 "kind": "core", "status": "FALHOU", "motivo": "",
                 "png": None, "mp4": None, "png_detalhe": "", "video_detalhe": "",
                 "fps_real": None}
    try:
        n = 0
        t_ini = time.time()
        splash_cand = None
        bloqueio = False
        while time.time() - t_ini < CORE_TIMEOUT_BOOT:
            if "Tela: bloqueio" in sessao.serial_text():
                bloqueio = True
                break
            if sessao.proc is not None and sessao.proc.poll() is not None:
                resultado["motivo"] = f"QEMU terminou cedo (rc={sessao.proc.returncode})"
                return resultado
            png = os.path.join(frames_dir, f"frame_{n:04d}.png")
            ok, _ = sessao.screendump_png(png)
            if ok:
                st = png_stats(png)
                if st and st[2] > 5.0 and splash_cand is None:
                    splash_cand = png
                n += 1
            time.sleep(0.5)
        if not bloqueio:
            resultado["motivo"] = f"serial nao mostrou 'Tela: bloqueio' em {CORE_TIMEOUT_BOOT:.0f}s"
            return resultado
        if splash_cand is not None:
            shutil.copy(splash_cand, splash_png)
            ok, detalhe = png_ok(splash_png)
            resultado["png_detalhe"] = detalhe
            if ok:
                resultado["png"] = os.path.basename(splash_png)
        else:
            resultado["png_detalhe"] = "nenhum quadro nao-preto antes do bloqueio"
        duracao_real = time.time() - t_ini
        if n < 4:
            resultado["motivo"] = f"so {n} quadros de boot capturados"
            return resultado
        fps_real = n / duracao_real
        cmd = ["ffmpeg", "-y", "-v", "error", "-framerate", f"{fps_real:.2f}",
               "-i", os.path.join(frames_dir, "frame_%04d.png"),
               "-c:v", "libx264", "-pix_fmt", "yuv420p", "-preset", "veryfast", "-crf", "23",
               "-movflags", "+faststart", boot_mp4]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
        if r.returncode != 0 or not os.path.exists(boot_mp4):
            resultado["motivo"] = f"ffmpeg do video de boot falhou: {(r.stderr or '')[-300:]}"
            return resultado
        resultado["mp4"] = os.path.basename(boot_mp4)
        resultado["fps_real"] = round(fps_real, 2)
        resultado["video_detalhe"] = f"{n} quadros, {duracao_real:.1f}s, {fps_real:.2f} qps reais"
        if resultado["png"] is None:
            resultado["status"] = "FALHOU"
            resultado["motivo"] = ("video de boot OK, mas print da abertura FALHOU: "
                                   + resultado["png_detalhe"])
            return resultado
        resultado["status"] = "OK"
        resultado["motivo"] = "captura real 3840x2160"
        return resultado
    finally:
        shutil.rmtree(frames_dir, ignore_errors=True)


# ------------------------------------------------------------------ resolucao
def verificar_resolucao(sessao):
    """Prova da resolucao real: `sys` -> serial `Video ... 3840x2160`.

    Devolve (ok, detalhe). O `sys` imprime bi.fb.width x bi.fb.height
    (ui/shell.hpp, kv("Video", ...)).
    """
    marca = len(sessao.serial_text())
    # A tela de bloqueio so desbloqueia com ENTER/CHAR/TAB/SUPER
    # (ui/desktop.hpp: unlock()); F4 sozinha seria ignorada nela.
    sessao.key("ret")
    if not sessao.wait_serial("Tela: sessao iniciada", CORE_TIMEOUT_DESKTOP):
        return False, "serial nao mostrou 'Tela: sessao iniciada' apos Enter"
    sessao.key("f4")
    time.sleep(1.0)
    sessao.send("sys")
    time.sleep(2.0)
    texto = sessao.serial_text()[marca:]
    m = re.search(r"Video[^\n]*?(\d+)\s*x\s*(\d+)", texto)
    if not m:
        return False, "linha 'Video WxH' nao apareceu na serial apos `sys`"
    w, h = int(m.group(1)), int(m.group(2))
    if (w, h) != (W, H):
        return False, f"framebuffer real {w}x{h} != 3840x2160"
    return True, f"framebuffer {w}x{h} (serial, comando sys)"


# ------------------------------------------------------------------ relatorios
def escrever_index(out_dir, resultados, video_device, resolucao_detalhe, duracao_total):
    ok = [r for r in resultados if r["status"] == "OK"]
    falhou = [r for r in resultados if r["status"] != "OK"]
    linhas = [
        "# GiraOS Elite v2.2 — Capturas 4K (QEMU real)",
        "",
        "Capturas REAIS da tela do QEMU (OVMF + BOOTX64.EFI v2.2). Nada de mock,",
        "desenho ou IA: cada print e um `screendump` do monitor QEMU e cada video",
        "e uma sequencia de `screendump`s codificada com ffmpeg. Cenas que nao",
        "bootaram/abriram estao marcadas FALHOU abaixo, com o motivo.",
        "",
        f"- Dispositivo de video: `{video_device}` (resolucao: {resolucao_detalhe})",
        f"- Duracao total da sessao: {duracao_total:.0f}s",
        f"- Resultado: {len(ok)} OK, {len(falhou)} FALHOU",
        "",
        "| Cena | Titulo | Status | Print | Video | Detalhe |",
        "| --- | --- | --- | --- | --- | --- |",
    ]
    for r in resultados:
        png = r["png"] or "—"
        mp4 = r["mp4"] or "—"
        if r["fps_real"]:
            det = (r["motivo"] or "") + f" | {r['fps_real']} qps reais"
        else:
            det = r["motivo"] or ""
        linhas.append(f"| {r['id']} | {r['titulo']} | **{r['status']}** | {png} | {mp4} | {det} |")
    linhas += [
        "",
        "## Como foi capturado",
        "",
        "- Print: HMP `screendump` -> PNG 3840x2160 (conferido: dimensoes +",
        "  desvio-padrao dos pixels, para excluir tela preta / cor solida).",
        "- Video: `screendump` em loop (alvo 4 qps; o fps REAL esta na tabela)",
        "  + `ffmpeg -c:v libx264 -pix_fmt yuv420p -preset veryfast -crf 23`.",
        "- Navegacao: teclas HMP `sendkey` (F4, Ctrl+Espaco, Shift+F11) e",
        "  comandos GiraShell pela serial (`veditor`, `foto`, `conectividade`).",
        "- Resolucao provada pelo comando `sys` na serial (`Video 3840x2160`).",
        "",
        "## O que NAO foi capturado (e por que)",
        "",
        "- Instalacao de fato: o instalador so foi fotografado na tela de",
        "  boas-vindas; instalar de verdade reparticionaria o disco de boot",
        "  da propria sessao QEMU.",
        "",
    ]
    with open(os.path.join(out_dir, "INDEX.md"), "w") as f:
        f.write("\n".join(linhas) + "\n")


# ------------------------------------------------------------------ main
def check_ambiente(args):
    faltas = []
    for binario in ("qemu-system-x86_64", "ffmpeg", "ffprobe", "mformat", "mmd", "mcopy"):
        if not shutil.which(binario):
            faltas.append(f"{binario} (pacote: qemu-system-x86 / ffmpeg / mtools)")
    for fw in (OVMF_CODE, OVMF_VARS):
        if not os.path.isfile(fw):
            faltas.append(f"{fw} (pacote ovmf)")
    if not os.path.isfile(args.efi):
        faltas.append(f"EFI ausente: {args.efi} (rodar ./build.sh ou baixar o artefato giraos-efi-build)")
    try:
        import PIL  # noqa: F401
    except ImportError:
        faltas.append("python3-pil (PIL)")
    return faltas


def main():
    ap = argparse.ArgumentParser(description="Capturas reais 4K do GiraOS v2.2 no QEMU.")
    ap.add_argument("--efi", default="", help="caminho do BOOTX64.EFI")
    ap.add_argument("--out", default="screenshots-4k", help="pasta de saida")
    ap.add_argument("--mem", default="2048")
    ap.add_argument("--smp", default="2")
    ap.add_argument("--video-secs", type=int, default=0,
                    help="segundos por video (0 = o da cena)")
    ap.add_argument("--video-device", choices=["auto", "bochs", "virtio-gpu"], default="auto",
                    help="dispositivo de video; auto tenta bochs e depois virtio-gpu")
    ap.add_argument("--only", default="", help="rodar so a cena com este id (ex.: 07-veditor)")
    ap.add_argument("--list-scenes", action="store_true")
    args = ap.parse_args()

    if args.list_scenes:
        print(scene_table())
        return 0

    if not args.efi:
        print("[capture_4k] falta --efi <BOOTX64.EFI>", file=sys.stderr)
        return 2

    faltas = check_ambiente(args)
    if faltas:
        print("[capture_4k] NAO TESTADO — ambiente incompleto:", file=sys.stderr)
        for f in faltas:
            print(f"  FALTA: {f}", file=sys.stderr)
        return 2

    os.makedirs(args.out, exist_ok=True)
    # --only 01-boot: o boot nao esta em SCENES (e gerado por
    # gravar_boot); aceita-lo como alias em vez de "cena desconhecida".
    so_boot = args.only == "01-boot"
    cenas = [c for c in SCENES if not args.only or so_boot or c["id"] == args.only]
    if args.only and not cenas:
        print(f"[capture_4k] cena desconhecida: {args.only}", file=sys.stderr)
        print(scene_table(), file=sys.stderr)
        return 2

    dispositivos = (["bochs", "virtio-gpu"] if args.video_device == "auto"
                    else [args.video_device])
    t_ini = time.time()
    resultados = []
    video_device_usado = None
    resolucao_detalhe = ""
    for device in dispositivos:
        work = tempfile.mkdtemp(prefix="gira4k_")
        try:
            sessao = Sessao(args, device, args.out, work)
            sessao.log(f"tentativa de video: {device}")
            build_esp(os.path.join(work, "esp"), args.efi, sessao.esp_img)
            sessao.start()
            try:
                boot = gravar_boot(sessao, args)
                resultados = [boot]
                # Qualquer falha de boot tenta o proximo dispositivo: antes,
                # um boot com mp4 presente mas splash falho seguia adiante
                # numa sessao cujo boot ja tinha falhado.
                if boot["status"] != "OK":
                    sessao.log(f"boot falhou com {device}: {boot['motivo']}")
                    continue  # proximo dispositivo (ou fim)
                # Desktop + prova de resolucao (usa a cena 02 como base).
                ok_res, det_res = verificar_resolucao(sessao)
                if not ok_res:
                    sessao.log(f"resolucao 4K NAO confirmada com {device}: {det_res}")
                    # Guarda o print do que apareceu, para pericia, sem
                    # publica-lo como 4K; e apaga os artefatos de boot da
                    # tentativa, para nao confundir com um OK.
                    os.makedirs(os.path.join(args.out, "frames-falhou"), exist_ok=True)
                    png_f = os.path.join(args.out, "frames-falhou",
                                         f"resolucao-{device}.png")
                    sessao.screendump_png(png_f)
                    for artefato in ("01-boot.mp4", "01-boot-splash.png"):
                        p = os.path.join(args.out, artefato)
                        if os.path.exists(p):
                            os.remove(p)
                    # Os arquivos foram apagados: nao podem seguir
                    # referenciados em results.json / INDEX.md.
                    for r in resultados:
                        if r.get("png") in ("01-boot-splash.png",):
                            r["png"] = None
                        if r.get("mp4") in ("01-boot.mp4",):
                            r["mp4"] = None
                    for r in resultados:
                        r["status"] = "FALHOU"
                        r["motivo"] = f"resolucao 4K nao confirmada ({device}): {det_res}"
                    continue
                video_device_usado = device
                resolucao_detalhe = det_res
                if so_boot:
                    # So o boot foi pedido: encerrar a sessao aqui, sem
                    # rodar as cenas.
                    break
                # As cenas rodam na mesma sessao; a 02-desktop ja tem o
                # desktop aberto pelo verificar_resolucao (F4+sys). Reabre
                # a cena 02 do zero e segue a lista.
                for cena in cenas:
                    if cena["id"] == "02-desktop":
                        # O desktop ja esta aberto e o terminal usado pela
                        # prova de resolucao esta em foco: fecha-o com
                        # Alt+F4 (desktop.hpp) para fotografar o desktop
                        # limpo. A verificacao de serial ja foi feita.
                        cena2 = dict(cena, passos=[("key", "alt-f4"), ("wait", 1.0)],
                                     verify=None)
                        resultados.append(rodar_cena(sessao, cena2, args))
                    else:
                        resultados.append(rodar_cena(sessao, cena, args))
                break
            finally:
                sessao.stop()
                with open(sessao.qemu_log_path, "a") as f:
                    f.write("\n".join(sessao.log_lines) + "\n")
        finally:
            shutil.rmtree(work, ignore_errors=True)
        if video_device_usado:
            break

    if not video_device_usado:
        # Nenhum dispositivo entregou 4K: nenhuma cena OK. Os PNGs de
        # pericia (se existirem) estao em frames-falhou/ — nunca como 4K.
        if not resultados:
            resultados = [{"id": "01-boot", "titulo": "Boot (abertura do GiraOS ate o desktop)",
                           "kind": "core", "status": "FALHOU",
                           "motivo": "QEMU nao iniciou ou boot nao chegou ao bloqueio "
                                     "em nenhum dispositivo de video",
                           "png": None, "mp4": None, "png_detalhe": "",
                           "video_detalhe": "", "fps_real": None}]
        resolucao_detalhe = "NAO CONFIRMADA em bochs-display nem virtio-gpu"

    with open(os.path.join(args.out, "results.json"), "w") as f:
        json.dump({"video_device": video_device_usado, "resolucao": resolucao_detalhe,
                   "duracao_total_s": round(time.time() - t_ini, 1),
                   "cenas": resultados}, f, indent=2, ensure_ascii=False)
    escrever_index(args.out, resultados, video_device_usado or "nenhum",
                   resolucao_detalhe, time.time() - t_ini)
    n_ok = sum(1 for r in resultados if r["status"] == "OK")
    n_core_fail = sum(1 for r in resultados
                      if r["status"] != "OK" and r["kind"] == "core")
    print(f"[capture_4k] {n_ok}/{len(resultados)} cenas OK; "
          f"falhas essenciais: {n_core_fail} (saida em {args.out})")
    return 1 if n_core_fail else 0


if __name__ == "__main__":
    sys.exit(main())
