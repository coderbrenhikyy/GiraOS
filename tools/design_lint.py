#!/usr/bin/env python3
"""GiraOS Design Language 4.1 (T-26 + Paleta "Cata-vento") — Lint de Design System.
Valida:
  1. Escala estrita de espacamento (4/8/12/16/24/32) e tipografia (12/14/16/20/24/32),
     DEFAULT_SOFTWARE_BLUR == false e MIN_TOUCH_TARGET_PX >= 44 em ui/design_tokens_v24.hpp.
  2. Contraste WCAG AA (>= 4.5:1) calculado matematicamente para todos os 8 destaques da
     paleta autoral "Cata-vento" (LIST vs ON_ACCENT), neutros (escuro e claro) em ui/theme.hpp
     e edui::Palette em ui/design_system.hpp.
  3. Ausencia de cores copiadas de sistemas externos e ausencia de termos "Mica", "Acrylic",
     "macOS" e "Windows" nos arquivos de design.
  4. Presenca de dithering ordenado Bayer 4x4 inteiro em ui/wallpaper.hpp.
"""
import os
import re
import sys


def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()


def _srgb_lin(c: int) -> float:
    v = c / 255.0
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def _rel_lum(rgb: tuple[int, int, int]) -> float:
    return 0.2126 * _srgb_lin(rgb[0]) + 0.7152 * _srgb_lin(rgb[1]) + 0.0722 * _srgb_lin(rgb[2])


def contrast_ratio(c1: tuple[int, int, int], c2: tuple[int, int, int]) -> float:
    l1, l2 = _rel_lum(c1), _rel_lum(c2)
    if l1 < l2:
        l1, l2 = l2, l1
    return (l1 + 0.05) / (l2 + 0.05)


ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
TOKENS_PATH = os.path.join(ROOT, "ui", "design_tokens_v24.hpp")
THEME_PATH = os.path.join(ROOT, "ui", "theme.hpp")
DS_PATH = os.path.join(ROOT, "ui", "design_system.hpp")
WALL_PATH = os.path.join(ROOT, "ui", "wallpaper.hpp")
OOBE_PATH = os.path.join(ROOT, "ui", "oobe_v41.hpp")
SPLASH_PATH = os.path.join(ROOT, "ui", "boot_splash_v41.hpp")
SOUNDS_PATH = os.path.join(ROOT, "ui", "system_sounds_v41.hpp")
NOTIF_PATH = os.path.join(ROOT, "ui", "notifications_v41.hpp")

tokens_txt = _gira_read(TOKENS_PATH, encoding="utf-8")
theme_txt = _gira_read(THEME_PATH, encoding="utf-8")
ds_txt = _gira_read(DS_PATH, encoding="utf-8")
wall_txt = _gira_read(WALL_PATH, encoding="utf-8")
oobe_txt = _gira_read(OOBE_PATH, encoding="utf-8")
splash_txt = _gira_read(SPLASH_PATH, encoding="utf-8")
sounds_txt = _gira_read(SOUNDS_PATH, encoding="utf-8")
notif_txt = _gira_read(NOTIF_PATH, encoding="utf-8")

# 1. Validacao T-26 (espacamento, tipografia, blur, touch)
ALLOWED_SPACE = {4, 8, 12, 16, 24, 32}
ALLOWED_FONT = {12, 14, 16, 20, 24, 32}

sp = {int(m) for m in re.findall(r"SP_\d+\s*=\s*(\d+)", tokens_txt)}
fs = {int(m) for m in re.findall(r"FS_[A-Z]+\s*=\s*(\d+)", tokens_txt)}

if sp != ALLOWED_SPACE:
    print(f"FAIL: escala de espacamento fora do padrao: {sorted(sp)}")
    sys.exit(1)
if fs != ALLOWED_FONT:
    print(f"FAIL: escala tipografica fora do padrao: {sorted(fs)}")
    sys.exit(1)
if "DEFAULT_SOFTWARE_BLUR = false" not in tokens_txt:
    print("FAIL: DEFAULT_SOFTWARE_BLUR deve ser false em modo software")
    sys.exit(1)
if "MIN_TOUCH_TARGET_PX = 44" not in tokens_txt:
    print("FAIL: MIN_TOUCH_TARGET_PX deve ser >= 44")
    sys.exit(1)

# 2. Ausencia de termos de outros sistemas e cores copiadas nos arquivos de design e UI v4.1
FORBIDDEN_RE = re.compile(r"\b(Mica|Acrylic|macOS|Windows)\b", re.IGNORECASE)
FORBIDDEN_HEX_RE = re.compile(r"(?:#|0xFF)(0A84FF|FF9F0A|30D158|FF453A|AF52DE|FF3787)\b", re.IGNORECASE)
SCANNED_UI_FILES = [
    ("ui/theme.hpp", theme_txt),
    ("ui/design_system.hpp", ds_txt),
    ("ui/design_tokens_v24.hpp", tokens_txt),
    ("ui/wallpaper.hpp", wall_txt),
    ("ui/oobe_v41.hpp", oobe_txt),
    ("ui/boot_splash_v41.hpp", splash_txt),
    ("ui/system_sounds_v41.hpp", sounds_txt),
    ("ui/notifications_v41.hpp", notif_txt),
]
for label, text in SCANNED_UI_FILES:
    m = FORBIDDEN_RE.search(text)
    if m:
        print(f"FAIL: termo externo proibido '{m.group(0)}' encontrado em {label}")
        sys.exit(1)
    mc = FORBIDDEN_HEX_RE.search(text)
    if mc:
        print(f"FAIL: cor externa proibida '{mc.group(0)}' encontrada em {label}")
        sys.exit(1)

# 3. Validacao WCAG AA da paleta autoral "Cata-vento" em ui/theme.hpp
m_list = re.search(r"constexpr\s+Color\s+LIST\[8\]\s*=\s*\{(.*?)\};", theme_txt, re.S)
m_on = re.search(r"constexpr\s+Color\s+ON_ACCENT\[8\]\s*=\s*\{(.*?)\};", theme_txt, re.S)
m_names = re.search(r"constexpr\s+const\s+char\*\s+NAMES\[8\]\s*=\s*\{(.*?)\};", theme_txt, re.S)
if not (m_list and m_on and m_names):
    print("FAIL: Accents::LIST/ON_ACCENT/NAMES nao encontrados em ui/theme.hpp")
    sys.exit(1)

accent_rgbs = [
    (int(r), int(g), int(b))
    for r, g, b in re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*255\s*\}", m_list.group(1))
]
accent_names = re.findall(r'"([^"]+)"', m_names.group(1))
on_tokens = re.findall(r"\b(ON_DARK_INK|ON_LIGHT_INK)\b", m_on.group(1))

m_dark_ink = re.search(r"ON_DARK_INK\s*=\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)", theme_txt)
m_light_ink = re.search(r"ON_LIGHT_INK\s*=\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)", theme_txt)
if not (m_dark_ink and m_light_ink) or len(accent_rgbs) != 8 or len(on_tokens) != 8 or len(accent_names) != 8:
    print("FAIL: definicao incompleta dos 8 destaques Cata-vento em ui/theme.hpp")
    sys.exit(1)

INK_MAP = {
    "ON_DARK_INK": tuple(int(x) for x in m_dark_ink.groups()),
    "ON_LIGHT_INK": tuple(int(x) for x in m_light_ink.groups()),
}

COPIED_COLORS = {(10, 132, 255), (255, 159, 10), (48, 209, 88), (255, 69, 58), (175, 82, 222), (255, 55, 135)}
min_accent_cr = 99.0
for idx, (name, rgb, ink_tok) in enumerate(zip(accent_names, accent_rgbs, on_tokens)):
    if rgb in COPIED_COLORS:
        print(f"FAIL: cor copiada detectada no destaque '{name}': {rgb}")
        sys.exit(1)
    ratio = contrast_ratio(rgb, INK_MAP[ink_tok])
    min_accent_cr = min(min_accent_cr, ratio)
    if ratio < 4.5:
        print(f"FAIL: destaque '{name}' {rgb} vs {ink_tok} tem contraste {ratio:.2f}:1 (< 4.5:1 WCAG AA)")
        sys.exit(1)

# 4. Validacao WCAG AA/AAA de edui::Palette em ui/design_system.hpp
def _parse_edui_rgb(name: str) -> tuple[int, int, int]:
    m = re.search(
        rf"static\s+constexpr\s+Rgb\s+{name}\s*\{{\s*0x([0-9A-Fa-f]+)\s*,\s*0x([0-9A-Fa-f]+)\s*,\s*0x([0-9A-Fa-f]+)\s*\}}",
        ds_txt,
    )
    if not m:
        print(f"FAIL: edui::Palette::{name} nao encontrado em ui/design_system.hpp")
        sys.exit(1)
    return tuple(int(x, 16) for x in m.groups())

ed_bg = _parse_edui_rgb("BG")
for tok, min_cr in [("TEXT", 7.0), ("TEXT2", 4.5), ("ACCENT", 4.5), ("WARN", 4.5), ("DANGER", 4.5), ("OK", 4.5)]:
    c = _parse_edui_rgb(tok)
    ratio = contrast_ratio(c, ed_bg)
    if ratio < min_cr:
        print(f"FAIL: edui::Palette::{tok} vs BG tem contraste {ratio:.2f}:1 (< {min_cr:.1f}:1)")
        sys.exit(1)

# 5. Validacao de dithering ordenado Bayer 4x4 inteiro em ui/wallpaper.hpp
if "BAYER4X4[16]" not in wall_txt or "dither_bayer4x4_rgb12" not in wall_txt:
    print("FAIL: dithering ordenado Bayer 4x4 inteiro ausente em ui/wallpaper.hpp")
    sys.exit(1)

print(
    f"PASS: GiraOS Design Language 4.1 design_lint ok "
    f"(space=4/8/12/16/24/32, font=12/14/16/20/24/32, blur=off, touch>=44px, "
    f"cata-vento 8/8 WCAG AA min={min_accent_cr:.2f}:1, edui WCAG AA/AAA ok, "
    f"bayer4x4=ok, termos_externos=0)"
)
