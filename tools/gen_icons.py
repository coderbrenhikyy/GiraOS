#!/usr/bin/env python3
"""Gera ui/icon_data.hpp: icones vetoriais autorais do GiraOS Elite 1.0.

Grade de 1000 unidades (y para cima, origem no canto inferior esquerdo),
mesma linguagem de tracos da fonte GiraSans (M L Q C A O D P).
"""
import math, os, sys

def rr(x0, y0, x1, y1, r):
    """Retangulo arredondado como tracos (linhas + arcos)."""
    return (f"M {x0+r} {y0} L {x1-r} {y0} A {x1-r} {y0+r} {r} {r} -90 0 "
            f"M {x1} {y0+r} L {x1} {y1-r} A {x1-r} {y1-r} {r} {r} 0 90 "
            f"M {x1-r} {y1} L {x0+r} {y1} A {x0+r} {y1-r} {r} {r} 90 180 "
            f"M {x0} {y1-r} L {x0} {y0+r} A {x0+r} {y0+r} {r} {r} 180 270")

def poly_fill(pts):
    return "P %d " % len(pts) + " ".join(f"{int(round(x))} {int(round(y))}" for x, y in pts)

def polyline(pts, close=False):
    s = "M %d %d" % (round(pts[0][0]), round(pts[0][1]))
    for x, y in pts[1:]:
        s += " L %d %d" % (round(x), round(y))
    if close:
        s += " L %d %d" % (round(pts[0][0]), round(pts[0][1]))
    return s

def gear():
    pts = []
    teeth = 8
    for k in range(teeth):
        a = k * 360 / teeth
        for da, r in ((-14, 420), (14, 420), (24, 330), (-24 + 360 / teeth, 330)):
            t = math.radians(a + da)
            pts.append((500 + r * math.cos(t), 500 + r * math.sin(t)))
    return polyline(pts, True) + " O 500 500 140 140"

def sun():
    s = "O 500 500 170 170"
    for k in range(8):
        t = math.radians(k * 45)
        s += " M %d %d L %d %d" % (500 + 280 * math.cos(t), 500 + 280 * math.sin(t),
                                   500 + 410 * math.cos(t), 500 + 410 * math.sin(t))
    return s

def star(filled=False, r1=430, r2=180):
    pts = []
    for k in range(10):
        t = math.radians(90 + k * 36)
        r = r1 if k % 2 == 0 else r2
        pts.append((500 + r * math.cos(t), 470 + r * math.sin(t)))
    return poly_fill(pts) if filled else polyline(pts, True)

def moon():
    # crescente: arco externo + arco interno ligando as pontas
    R = 380; cx, cy = 470, 500
    a0, a1 = 60, 300
    p0 = (cx + R * math.cos(math.radians(a0)), cy + R * math.sin(math.radians(a0)))
    p1 = (cx + R * math.cos(math.radians(a1)), cy + R * math.sin(math.radians(a1)))
    # circulo interno passando por p0 e p1 com centro deslocado para a direita
    mx = (p0[0] + p1[0]) / 2; half = abs(p0[1] - p1[1]) / 2
    ccx = mx + 170; r2 = math.hypot(ccx - p0[0], half)
    b0 = math.degrees(math.atan2(p0[1] - cy, p0[0] - ccx))
    b1 = math.degrees(math.atan2(p1[1] - cy, p1[0] - ccx))
    return f"A {cx} {cy} {R} {R} {a0} {a1} A {int(ccx)} {cy} {int(r2)} {int(r2)} {int(b1)} {int(b0)}"

def refresh():
    s = "A 500 500 320 320 40 320"
    t = math.radians(40)
    ex, ey = 500 + 320 * math.cos(t), 500 + 320 * math.sin(t)
    return s + " M %d %d L %d %d L %d %d" % (ex - 10, ey + 190, ex, ey, ex + 190, ey + 30)

def wifi():
    return ("A 500 200 460 460 50 130 A 500 200 310 310 50 130 A 500 200 160 160 50 130 D 500 200 55")

def logo_blades(filled=True):
    """Catavento de 4 pas: a marca do GiraOS ("gira")."""
    out = []
    for k in range(4):
        base = math.radians(k * 90)
        pts = []
        # pa: meia-lua apoiada no centro, girada 90 graus a cada passo
        cx = 500 + 190 * math.cos(base + math.pi / 2)
        cy = 500 + 190 * math.sin(base + math.pi / 2)
        for i in range(0, 19):
            a = base + math.pi / 2 + math.pi * i / 18 - math.pi
            pts.append((cx + 210 * math.cos(a + math.pi), cy + 210 * math.sin(a + math.pi)))
        pts.append((500, 500))
        out.append(poly_fill(pts) if filled else polyline(pts, True))
    return out

ICONS = [
    ("FOLDER",    80, "M 90 230 L 90 770 L 390 770 L 470 680 L 910 680 L 910 230 L 90 230 M 90 560 L 910 560"),
    ("FILE",      80, "M 220 900 L 600 900 L 810 690 L 810 100 L 220 100 L 220 900 M 590 900 L 590 690 L 810 690"),
    ("TERMINAL",  85, rr(80, 140, 920, 860, 110) + " M 260 620 L 430 470 L 260 320 M 520 320 L 740 320"),
    ("CODE",      85, "M 330 760 L 90 500 L 330 240 M 670 760 L 910 500 L 670 240 M 570 860 L 430 140"),
    ("MUSIC",     80, "O 270 230 115 105 O 730 330 115 105 M 385 230 L 385 800 L 845 900 L 845 330 M 385 680 L 845 780"),
    ("SETTINGS",  75, gear()),
    ("CALCULATOR",80, rr(200, 80, 800, 920, 90) + " " + rr(310, 640, 690, 810, 30) +
                      " D 360 500 45 D 500 500 45 D 640 500 45 D 360 360 45 D 500 360 45 D 640 360 45 D 360 220 45 D 500 220 45 D 640 220 45"),
    ("NOTE",      80, rr(180, 80, 820, 920, 90) + " M 320 680 L 680 680 M 320 520 L 680 520 M 320 360 L 560 360"),
    ("CALENDAR",  80, rr(110, 110, 890, 820, 100) + " M 110 600 L 890 600 M 330 900 L 330 740 M 670 900 L 670 740 D 330 440 45 D 500 440 45 D 670 440 45 D 330 280 45 D 500 280 45"),
    ("CLOCK",     80, "O 500 500 400 400 M 500 740 L 500 500 L 670 400"),
    ("PALETTE",   80, "A 500 500 400 380 -60 260 M 700 154 Q 600 130 600 230 Q 600 330 700 330 L 760 330 Q 900 330 900 470 D 320 640 55 D 510 730 55 D 700 640 55 D 290 420 55"),
    ("IMAGE",     80, rr(100, 150, 900, 850, 90) + " M 100 300 L 370 570 L 590 350 L 700 460 L 900 270 O 690 680 70 70"),
    ("GLOBE",     75, "O 500 500 400 400 O 500 500 170 400 M 100 500 L 900 500 M 170 280 L 830 280 M 170 720 L 830 720"),
    ("MONITOR",   80, rr(90, 300, 910, 860, 80) + " M 500 300 L 500 150 M 320 150 L 680 150"),
    ("GAME",      80, "M 300 750 L 700 750 Q 890 750 915 470 Q 940 210 805 220 Q 720 230 650 350 L 350 350 Q 280 230 195 220 Q 60 210 85 470 Q 110 750 300 750 M 210 540 L 390 540 M 300 630 L 300 450 D 660 570 45 D 750 480 45"),
    ("INFO",      80, "O 500 500 400 400 M 500 460 L 500 270 D 500 650 48"),
    ("SEARCH",    90, "O 430 570 280 280 M 635 365 L 880 120"),
    ("POWER",     90, "A 500 450 330 330 120 420 M 500 880 L 500 500"),
    ("LOCK",      80, rr(190, 90, 810, 560, 70) + " A 500 600 200 230 0 180 M 300 600 L 300 560 M 700 600 L 700 560 D 500 330 55"),
    ("WIFI",      85, wifi()),
    ("VOLUME",    80, "M 130 380 L 290 380 L 500 200 L 500 800 L 290 620 L 130 620 L 130 380 A 500 500 190 210 -45 45 A 500 500 340 370 -45 45"),
    ("SUN",       80, sun()),
    ("MOON",      80, "A 480 500 380 380 60 300 A 820 500 361 361 115 245"),
    ("BELL",      80, "M 240 330 L 240 560 Q 240 830 500 830 Q 760 830 760 560 L 760 330 L 840 230 L 160 230 L 240 330 M 410 130 Q 500 60 590 130 M 500 830 L 500 900"),
    ("APPS",      80, rr(110, 560, 440, 890, 70) + " " + rr(560, 560, 890, 890, 70) + " " + rr(110, 110, 440, 440, 70) + " " + rr(560, 110, 890, 440, 70)),
    ("HOME",      80, "M 100 470 L 500 860 L 900 470 M 210 570 L 210 110 L 790 110 L 790 570 M 410 110 L 410 370 L 590 370 L 590 110"),
    ("DOWNLOAD",  85, "M 500 880 L 500 300 M 290 510 L 500 300 L 710 510 M 140 140 L 860 140"),
    ("TRASH",     80, "M 140 760 L 860 760 M 370 760 L 400 890 L 600 890 L 630 760 M 230 760 L 270 100 L 730 100 L 770 760 M 420 600 L 420 270 M 580 600 L 580 270"),
    ("PLUS",      90, "M 500 140 L 500 860 M 140 500 L 860 500"),
    ("CLOSE",     90, "M 220 780 L 780 220 M 780 780 L 220 220"),
    ("MINIMIZE",  90, "M 200 500 L 800 500"),
    ("MAXIMIZE",  85, rr(200, 200, 800, 800, 60)),
    ("RESTORE",   85, rr(170, 170, 690, 690, 50) + " M 320 830 L 830 830 L 830 320"),
    ("CHEV_LEFT", 95, "M 630 830 L 300 500 L 630 170"),
    ("CHEV_RIGHT",95, "M 370 830 L 700 500 L 370 170"),
    ("CHEV_UP",   95, "M 170 370 L 500 700 L 830 370"),
    ("CHEV_DOWN", 95, "M 170 630 L 500 300 L 830 630"),
    ("ARROW_UP",  90, "M 500 140 L 500 860 M 240 600 L 500 860 L 760 600"),
    ("PLAY",      60, poly_fill([(270, 130), (270, 870), (870, 500)])),
    ("PAUSE",     60, poly_fill([(230, 140), (420, 140), (420, 860), (230, 860)]) + " " + poly_fill([(580, 140), (770, 140), (770, 860), (580, 860)])),
    ("NEXT",      60, poly_fill([(140, 150), (140, 850), (640, 500)]) + " " + poly_fill([(700, 150), (840, 150), (840, 850), (700, 850)])),
    ("PREV",      60, poly_fill([(860, 150), (860, 850), (360, 500)]) + " " + poly_fill([(160, 150), (300, 150), (300, 850), (160, 850)])),
    ("STOP",      60, poly_fill([(210, 210), (790, 210), (790, 790), (210, 790)])),
    ("USER",      80, "O 500 670 190 190 A 500 110 350 330 15 165"),
    ("CHIP",      75, rr(240, 240, 760, 760, 60) + " " + rr(380, 380, 620, 620, 30) +
                      " M 370 760 L 370 900 M 500 760 L 500 900 M 630 760 L 630 900 M 370 240 L 370 100 M 500 240 L 500 100 M 630 240 L 630 100"
                      " M 760 370 L 900 370 M 760 500 L 900 500 M 760 630 L 900 630 M 240 370 L 100 370 M 240 500 L 100 500 M 240 630 L 100 630"),
    ("DISK",      80, rr(90, 250, 910, 750, 90) + " M 90 470 L 910 470 D 760 360 48 D 620 360 48"),
    ("ARCHIVE",   80, rr(100, 610, 900, 820, 40) + " M 170 610 L 170 120 L 830 120 L 830 610 M 400 470 L 600 470"),
    ("PACKAGE",   75, "M 500 900 L 870 700 L 870 300 L 500 100 L 130 300 L 130 700 L 500 900 M 130 700 L 500 500 L 870 700 M 500 500 L 500 100 M 315 800 L 685 600"),
    ("STAR",      75, star(False)),
    ("STAR_FILL", 60, star(True)),
    ("REFRESH",   85, refresh()),
    ("BLUETOOTH", 85, "M 300 700 L 700 300 L 500 100 L 500 900 L 700 700 L 300 300"),
    ("BATTERY",   75, rr(80, 290, 830, 710, 70) + " M 900 420 L 900 580 " + poly_fill([(170, 380), (600, 380), (600, 620), (170, 620)])),
    ("SNAP",      80, rr(90, 140, 910, 860, 80) + " M 500 140 L 500 860 M 500 500 L 910 500"),
    ("DESKTOPS",  80, rr(90, 120, 680, 640, 60) + " M 320 640 L 320 820 Q 320 880 380 880 L 850 880 Q 910 880 910 820 L 910 420 Q 910 360 850 360 L 680 360"),
    ("EDIT",      80, "M 640 860 L 860 640 L 330 110 L 110 110 L 110 330 L 640 860 M 540 760 L 760 540"),
    ("SAVE",      80, "M 140 860 L 700 860 L 860 700 L 860 140 L 140 140 L 140 860 M 300 860 L 300 620 L 660 620 L 660 860 M 280 140 L 280 420 L 720 420 L 720 140"),
    ("COPY",      80, rr(310, 110, 890, 690, 70) + " M 690 690 L 690 820 Q 690 890 620 890 L 180 890 Q 110 890 110 820 L 110 380 Q 110 310 180 310 L 310 310"),
    ("SIDEBAR",   80, rr(90, 140, 910, 860, 80) + " M 380 140 L 380 860"),
    ("LIST",      85, "M 330 760 L 890 760 M 330 500 L 890 500 M 330 240 L 890 240 D 150 760 55 D 150 500 55 D 150 240 55"),
    ("BUG",       75, "O 500 430 220 300 A 500 740 150 120 0 180 M 500 730 L 500 130 M 280 560 L 110 640 M 280 370 L 110 300 M 720 560 L 890 640 M 720 370 L 890 300 M 290 470 L 100 470 M 710 470 L 900 470"),
    ("BRANCH",    80, "O 250 800 95 95 O 250 200 95 95 O 750 660 95 95 M 250 705 L 250 295 M 750 565 Q 750 380 345 245"),
    ("EXTENSIONS",80, rr(110, 110, 440, 440, 50) + " " + rr(110, 560, 440, 890, 50) + " " + rr(560, 110, 890, 440, 50) + " M 725 930 L 900 755 L 725 580 L 550 755 L 725 930"),
    ("KEYBOARD",  75, rr(60, 220, 940, 780, 80) + " D 230 620 40 D 380 620 40 D 530 620 40 D 680 620 40 D 800 620 40 D 230 480 40 D 380 480 40 D 530 480 40 D 680 480 40 D 800 480 40 M 290 340 L 710 340"),
    ("NETWORK",   75, rr(380, 690, 620, 900, 40) + " " + rr(100, 100, 340, 310, 40) + " " + rr(660, 100, 900, 310, 40) + " M 500 690 L 500 500 L 220 500 L 220 310 M 500 500 L 780 500 L 780 310"),
    ("SHIELD",    80, "M 500 910 L 850 770 L 850 460 Q 850 200 500 80 Q 150 200 150 460 L 150 770 L 500 910 M 340 500 L 460 380 L 680 620"),
    ("CHECK",     95, "M 170 500 L 400 270 L 830 700"),
    ("WARN",      80, "M 500 880 L 920 140 L 80 140 L 500 880 M 500 620 L 500 410 D 500 260 50"),
    ("BOOK",      80, "M 500 780 Q 300 880 100 820 L 100 150 Q 300 220 500 120 Q 700 220 900 150 L 900 820 Q 700 880 500 780 L 500 120"),
    ("LOGO",      70, " ".join(logo_blades(False))),
    ("SPLIT",     80, rr(90, 140, 910, 860, 80) + " M 500 140 L 500 860"),
    ("FULLSCREEN",90, "M 120 360 L 120 120 L 360 120 M 640 120 L 880 120 L 880 360 M 880 640 L 880 880 L 640 880 M 360 880 L 120 880 L 120 640"),
    ("UPLOAD",    85, "M 500 120 L 500 700 M 290 490 L 500 700 L 710 490 M 140 860 L 860 860"),
    ("FILTER",    80, "M 100 860 L 900 860 L 580 470 L 580 140 L 420 230 L 420 470 L 100 860"),
    ("DOTS",      60, "D 200 500 70 D 500 500 70 D 800 500 70"),
    ("HEART",     80, "M 500 160 L 140 520 Q 40 640 120 760 Q 240 900 400 820 L 500 720 L 600 820 Q 760 900 880 760 Q 960 640 860 520 L 500 160"),
    ("SNAKE",     80, "M 140 150 L 620 150 Q 820 150 820 330 Q 820 500 620 500 L 400 500 Q 200 500 200 670 Q 200 840 400 840 L 740 840 D 700 860 40 M 820 840 L 900 880 M 820 840 L 900 800"),
    ("MINES",     75, "O 500 500 260 260 M 500 900 L 500 100 M 100 500 L 900 500 M 220 780 L 780 220 M 780 780 L 220 220 D 420 580 50"),
    ("CPU_GRAPH", 80, rr(90, 140, 910, 860, 80) + " M 180 360 L 340 520 L 470 400 L 620 660 L 820 470"),
    ("TEXT",      85, "M 180 820 L 820 820 M 500 820 L 500 160 M 380 160 L 620 160"),
    ("RUN",       75, "O 500 500 400 400 " + poly_fill([(410, 320), (410, 680), (690, 500)])),
    ("LOGO_B0",   60, logo_blades(True)[0]),
    ("LOGO_B1",   60, logo_blades(True)[1]),
    ("LOGO_B2",   60, logo_blades(True)[2]),
    ("LOGO_B3",   60, logo_blades(True)[3]),
    # v1.1: Musica, 3D, Video/Cor, perifericos
    ("SHUFFLE",   75, "M 110 300 L 280 300 Q 400 300 480 480 Q 570 700 700 700 L 870 700 M 780 790 L 880 700 L 780 610 "
                      "M 110 700 L 280 700 Q 360 700 420 610 M 560 390 Q 620 300 700 300 L 870 300 M 780 390 L 880 300 L 780 210"),
    ("REPEAT",    75, "M 190 470 L 190 420 Q 190 270 340 270 L 830 270 M 740 180 L 840 270 L 740 360 "
                      "M 810 530 L 810 580 Q 810 730 660 730 L 170 730 M 260 820 L 160 730 L 260 640"),
    ("REPEAT_ONE", 75, "M 190 470 L 190 420 Q 190 270 340 270 L 830 270 M 740 180 L 840 270 L 740 360 "
                       "M 810 530 L 810 580 Q 810 730 660 730 L 170 730 M 260 820 L 160 730 L 260 640 M 450 540 L 520 590 L 520 410"),
    ("EQUALIZER", 75, "M 240 140 L 240 860 M 500 140 L 500 860 M 760 140 L 760 860 D 240 610 80 D 500 360 80 D 760 680 80"),
    ("CUBE",      70, "M 500 900 L 870 710 L 870 290 L 500 100 L 130 290 L 130 710 L 500 900 M 130 710 L 500 520 L 870 710 M 500 520 L 500 100"),
    ("FILM",      70, rr(150, 110, 850, 890, 70) + " M 310 110 L 310 890 M 690 110 L 690 890 M 150 500 L 850 500"
                      " M 150 300 L 310 300 M 150 700 L 310 700 M 690 300 L 850 300 M 690 700 L 850 700"),
    ("GAMEPAD",   70, "M 290 280 Q 150 250 115 420 L 95 600 Q 90 740 230 740 L 770 740 Q 910 740 905 600 L 885 420 Q 850 250 710 280"
                      " Q 610 340 500 340 Q 390 340 290 280 M 250 560 L 410 560 M 330 480 L 330 640 D 650 600 42 D 750 510 42"),
    ("TOUCH",     70, "D 500 500 95 O 500 500 240 240 O 500 500 390 390"),
    ("SPHERE",    70, "O 500 500 380 380 A 500 500 380 130 180 360 A 500 500 130 380 270 450"),
    ("LAYERS",    70, "M 500 880 L 880 680 L 500 480 L 120 680 L 500 880 M 120 500 L 500 300 L 880 500 M 120 320 L 500 120 L 880 320"),
]

def main(out):
    lines = []
    lines.append("#pragma once")
    lines.append("// GERADO por tools/gen_icons.py — icones vetoriais autorais do GiraOS Elite 1.0.")
    lines.append("// Grade de 1000 unidades, y para cima; mesma linguagem de tracos da GiraSans.")
    lines.append('#include "../include/types.hpp"')
    lines.append("")
    lines.append("namespace gfont {")
    lines.append("struct IconDef { uint16_t id; uint16_t stroke; const char* path; };")
    lines.append("")
    lines.append("enum Icon : uint16_t {")
    for i, (name, _, _) in enumerate(ICONS):
        lines.append(f"    ICON_{name} = {i},")
    lines.append(f"    ICON_COUNT = {len(ICONS)}")
    lines.append("};")
    lines.append("")
    lines.append("constexpr IconDef ICONS[] = {")
    for i, (name, stroke, path) in enumerate(ICONS):
        lines.append(f'    {{ICON_{name}, {stroke}, "{path}"}},')
    lines.append("};")
    lines.append("")
    lines.append("// Pas do logotipo (catavento) para desenho colorido.")
    lines.append("constexpr const char* LOGO_BLADES[4] = {")
    for b in logo_blades(True):
        lines.append(f'    "{b}",')
    lines.append("};")
    lines.append("")
    lines.append("inline const IconDef* find_icon(uint16_t id) { return id < ICON_COUNT ? &ICONS[id] : nullptr; }")
    lines.append("} // namespace gfont")
    with open(out, "w") as f:
        f.write("\n".join(lines) + "\n")

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "ui", "icon_data.hpp"))

