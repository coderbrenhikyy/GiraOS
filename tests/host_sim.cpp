// GiraOS Elite v0.4.1 — simulador hospedeiro e suite de testes.
//   giraos_sim unit
//   giraos_sim unit [fixtures]
//   giraos_sim scenario <saida> <largura> <altura> <pitch> <bgrx:0|1> [fixtures]
// Executa o kernel REAL (mesmo codigo do EFI) sobre uma HAL virtual,
// verifica invariantes e grava capturas de tela em PPM.
#include "../kernel/kernel.hpp"
#include "../arch/host/hal_host.hpp"
#include "../arch/host/vnet_sim.hpp"
#include "../arch/ps2_keyboard.hpp"
#include "../arch/ps2_mouse.hpp"
#include "../arch/serial_decoder.hpp"
#include "../arch/input_map.hpp"
#include "../arch/xhci.hpp"
#include "../arch/nvme.hpp"
#include "../arch/soc.hpp"
#include "../kernel/archive.hpp"
#include "../kernel/fat.hpp"
#include "../kernel/audio/player.hpp"
#include "../kernel/audio/aac.hpp"
#include "../kernel/audio/m4a.hpp"
#include "../kernel/compat/compat.hpp"
// v2.1 (M3): os headers de desempenho declaram `namespace perf` e DEVEM ser
// incluidos aqui, em escopo global, ANTES do `namespace {` (linha 59). Se
// fossem incluidos primeiro dentro do namespace anonimo (via
// perf_stress_tests.hpp), criariam um {anonimo}::perf distinto do ::perf
// ja criado por shell.hpp -> shell_perf.hpp -> perf_profiler.hpp, e
// perf_overload.hpp nao enxergaria `Perfil` (erro de compilacao).
#include "../kernel/perf_bench.hpp"
#include "../kernel/perf_overload.hpp"
#include "../kernel/perf_profiler.hpp"
#include "../ui/perf_panel.hpp"
// [GPU-HD5500] intel_hd5500_boot.hpp declara `namespace intel_gpu` e DEVE ser
// incluido aqui, em escopo global, ANTES do `namespace {` (linha 69) — mesmo
// motivo dos headers de desempenho acima. Se fosse incluido primeiro dentro
// do namespace anonimo (via gpu_hd5500_linked_tests.hpp), `intel_gpu` viraria
// um namespace novo e vazio la dentro (intel_hd5500.hpp ja foi consumido pelo
// #pragma once no nivel superior) e nada compilaria. O include dentro do
// header de testes vira no-op pelo #pragma once.
#include "../arch/intel_hd5500_boot.hpp"

extern "C" {
void* malloc(size_t);
void  free(void*);
void* memcpy(void*, const void*, size_t);
int   printf(const char*, ...);
char* getenv(const char*);
int   fflush(void*);
int   open(const char*, int, ...);
long  write(int, const void*, size_t);
int   close(int);
long  read(int, void*, size_t);
}

namespace hal { extern UsbDevRecord g_host_usb[MAX_USB_RECORDS]; extern int g_host_usb_n; }
static const char* g_fixtures = "build/fixtures";

// Le um arquivo do hospedeiro para um kbuf (fixtures reais).
static bool host_read(const char* rel, kbuf& out) {
    char path[512];
    kstd::strcpy_safe(path, g_fixtures, sizeof(path));
    kstd::strcat_safe(path, "/", sizeof(path));
    kstd::strcat_safe(path, rel, sizeof(path));
    int fd = open(path, 0);
    if (fd < 0) { printf("  [fixture ausente] %s\n", path); return false; }
    out.clear();
    char tmp[65536];
    for (;;) {
        long n = read(fd, tmp, sizeof(tmp));
        if (n <= 0) break;
        out.append(tmp, static_cast<size_t>(n));
    }
    close(fd);
    return true;
}

namespace {
int g_fail = 0, g_pass = 0;

// fflush: a falha aparece mesmo se um sanitizador abortar logo depois.
#define CHECK(cond, msg) do { if (cond) { ++g_pass; } else { ++g_fail; printf("  [FALHA] %s (linha %d)\n", msg, __LINE__); fflush(nullptr); } } while (0)
#include "tls_bridge.hpp"

// ------------------------------------------------------------------ unitarios
void test_strings() {
    char b[32];
    kstd::i64_to_str(-1234, b); CHECK(kstd::streq(b, "-1234"), "i64_to_str negativo");
    kstd::u64_to_hex(0x9000000, b, 8); CHECK(kstd::streq(b, "0x09000000"), "u64_to_hex");
    const char* s = "ação";
    CHECK(kstd::utf8_len(s) == 4, "utf8_len");
    uint32_t a = kstd::utf8_next(s), c = kstd::utf8_next(s), t = kstd::utf8_next(s);
    CHECK(a == 'a' && c == 0xE7 && t == 0xE3, "utf8_next decodifica ç/ã");
    const char* bad = "\xE2\x80";  // sequencia truncada
    uint32_t r = kstd::utf8_next(bad);
    CHECK(r == 0xFFFD, "utf8 truncado vira U+FFFD sem ler alem do NUL");
    int64_t v;
    CHECK(kstd::parse_i64("-3", v) && v == -3, "parse_i64");
    CHECK(!kstd::parse_i64("3x", v), "parse_i64 rejeita lixo");
    // Fonte vetorial GiraSans/GiraMono (v1.0)
    static uint8_t* farena = static_cast<uint8_t*>(malloc(2 << 20));
    gfont::engine().init(farena, 2 << 20);
    Font f16{16, Weight::REGULAR, false};
    const gfont::Glyph* gc = gfont::engine().get('c', f16);
    int32_t c_h = gc ? gc->h : 0;
    const gfont::Glyph* gcc = gfont::engine().get(0xE7, f16);
    CHECK(gcc && gcc->w > 0 && gcc->h > c_h, "ç composto (cedilha abaixo do c)");
    const gfont::Glyph* go = gfont::engine().get('O', f16);
    int32_t o_top = go ? go->top : 0;
    const gfont::Glyph* got = gfont::engine().get(0xD5, f16);
    CHECK(got && got->top > o_top, "Õ composto (til acima do O)");
    const gfont::Glyph* gu = gfont::engine().get(0x2603, f16);
    CHECK(gu && gu->w > 0, "glifo desconhecido vira caixa de substituicao");
    const gfont::Glyph* gd = gfont::engine().get('$', f16);
    int32_t d_w = gd ? gd->w : 0;
    const gfont::Glyph* gp = gfont::engine().get('.', f16);
    CHECK(d_w > 0 && gp && gp->w < d_w, "glifo $ existe e difere de '.'");
    Font m14{14, Weight::REGULAR, true};
    CHECK(gfont::engine().advance('i', m14) == gfont::engine().advance('m', m14) && gfont::engine().advance('i', f16) < gfont::engine().advance('m', f16),
          "GiraMono monoespacada, GiraSans proporcional");
    CHECK(gfont::engine().metrics(f16).line > 16 && gfont::engine().metrics(f16).ascent > gfont::engine().metrics(f16).cap, "metricas da fonte coerentes");
}

void test_clock() {
    using namespace wallclock;
    int64_t t = days_from_civil(2026, 11, 29) * 86400 + 10 * 3600 + 18 * 60;
    DateTime d = from_epoch(t);
    CHECK(d.year == 2026 && d.month == 11 && d.day == 29 && d.hour == 10 && d.minute == 18, "epoch ida e volta");
    CHECK(d.weekday == 0, "29/11/2026 e domingo");
    DateTime l = from_epoch(days_from_civil(2024, 2, 29) * 86400);
    CHECK(l.month == 2 && l.day == 29 && l.weekday == 4, "ano bissexto 29/02/2024 quinta");
    DateTime z = from_epoch(t - 3 * 3600);
    CHECK(z.hour == 7, "fuso -3");
}

void test_serial_decoder() {
    SerialDecoder d;
    EventQueue q;
    InputEvent e;
    const char* seq = "s\x1b[A\x1b[3~\x1bOP\xc3\xa7\r\n";
    for (const char* p = seq; *p; ++p) d.feed(static_cast<uint8_t>(*p), 0, q);
    CHECK(q.pop(e) && e.key == Key::CHAR && e.cp == 's', "'s' digitavel (v0.3 movia o cursor)");
    CHECK(q.pop(e) && e.key == Key::UP, "ESC[A = seta acima");
    CHECK(q.pop(e) && e.key == Key::DEL, "ESC[3~ = Delete");
    CHECK(q.pop(e) && e.key == Key::F1, "ESC O P = F1");
    CHECK(q.pop(e) && e.key == Key::CHAR && e.cp == 0xE7, "UTF-8 ç");
    CHECK(q.pop(e) && e.key == Key::ENTER, "CR = Enter");
    CHECK(!q.pop(e), "CRLF gera um unico Enter");
    d.feed(0x1b, 100, q);
    d.flush(101, 1000000, q);
    CHECK(q.empty(), "ESC aguarda possivel sequencia");
    d.flush(100 + 1000000 / 16, 1000000, q);
    CHECK(q.pop(e) && e.key == Key::ESC, "ESC isolado apos silencio");
    d.feed(3, 0, q);
    CHECK(q.pop(e) && e.key == Key::CHAR && (e.mods & Mod::CTRL) && e.cp == 'c', "Ctrl+C");
    for (const char* p = "\x1b[1;5C"; *p; ++p) d.feed(static_cast<uint8_t>(*p), 0, q);
    CHECK(q.pop(e) && e.key == Key::RIGHT && (e.mods & Mod::CTRL), "Ctrl+Direita com modificador");
}

// ------------------------------------------------------------------ HID generico (controles, toque, tablet)
void test_soc() {
    soc::Info a = soc::classify("Snapdragon(R) X Elite - X1E78100 - Qualcomm(R) Oryon(TM) CPU", "LENOVO", "ThinkPad T14s", 0x51, 0x001);
    CHECK(a.vendor == soc::Vendor::QUALCOMM && a.core == soc::CoreClass::BIG, "soc: Snapdragon X (Oryon) pelo SMBIOS");
    soc::Info b = soc::classify("MediaTek Kompanio 1380 (MT8195)", "Google", "Chromebook", 0x41, 0xD41);
    CHECK(b.vendor == soc::Vendor::MEDIATEK && b.core == soc::CoreClass::MID, "soc: MediaTek Kompanio + Cortex-A78");
    soc::Info c = soc::classify("", "", "", 0x53, 0x004);
    CHECK(c.vendor == soc::Vendor::SAMSUNG, "soc: Exynos pelo MIDR (sem SMBIOS)");
    soc::Info d = soc::classify("Google Tensor G3", "", "", 0x41, 0xD82);
    CHECK(d.vendor == soc::Vendor::GOOGLE && d.core == soc::CoreClass::BIG, "soc: Tensor G3 + Cortex-X3/X4");
    soc::Info e = soc::classify("", "Raspberry Pi Foundation", "Raspberry Pi 5 Model B", 0x41, 0xD0B);
    CHECK(e.vendor == soc::Vendor::BROADCOM, "soc: Raspberry Pi pelo SMBIOS (UEFI da comunidade)");
    soc::Info f = soc::classify("", "", "", 0x41, 0xD05);
    CHECK(f.core == soc::CoreClass::LITTLE, "soc: Cortex-A55 e nucleo eficiente");
}

void test_hid() {
    // controle generico (12 botoes, X/Y/Z/Rz de 8 bits, direcional de 4 bits)
    static const uint8_t PAD[] = {0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01, 0x75, 0x01, 0x95, 0x0C, 0x05, 0x09,
                                  0x19, 0x01, 0x29, 0x0C, 0x81, 0x02, 0x95, 0x04, 0x81, 0x01, 0x05, 0x01, 0x26, 0xFF, 0x00, 0x46, 0xFF, 0x00, 0x09, 0x30,
                                  0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x75, 0x08, 0x95, 0x04, 0x81, 0x02, 0x25, 0x07, 0x46, 0x3B, 0x01, 0x75, 0x04, 0x95,
                                  0x01, 0x65, 0x14, 0x09, 0x39, 0x81, 0x42, 0x65, 0x00, 0x95, 0x01, 0x81, 0x01, 0xC0};
    hid::Device pad;
    CHECK(hid::parse(PAD, sizeof(PAD), pad) && pad.kind == hid::Kind::GAMEPAD, "hid: controle generico reconhecido");
    const uint8_t rep[7] = {0x01, 0x00, 0x80, 0x00, 0x80, 0x80, 0x02};   // botao 1, Y para cima, direcional a direita
    hid::PadState ps;
    CHECK(hid::decode_pad(pad, rep, sizeof(rep), ps) && (ps.buttons & 1) && ps.axis[1] < -900 && ps.hat_x == 1 && ps.hat_y == 0, "hid: relatorio do controle decodificado");
    EventQueue q;
    inmap::PadMapper pm;
    pm.update(ps, 1000, q);
    bool enter = false, up = false, right = false;
    InputEvent e;
    while (q.pop(e)) { if (e.key == Key::ENTER) enter = true; if (e.key == Key::UP) up = true; if (e.key == Key::RIGHT) right = true; }
    CHECK(enter && right && !up, "controle: A = Enter, direcional tem prioridade sobre o analogico");
    hid::PadState held = ps; held.buttons = 0; held.hat_x = 0;
    pm.update(held, 1100, q);
    int ups = 0;
    for (uint64_t t = 1100; t <= 2000; t += 50) pm.idle(held, t, q);
    while (q.pop(e)) if (e.key == Key::UP) ++ups;
    CHECK(ups >= 4, "controle: analogico segurado repete a seta");

    // tela de toque com dois contatos (Report ID 1, X/Y de 12 bits)
    static const uint8_t TOUCH[] = {
        0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01, 0x85, 0x01,
        0x09, 0x22, 0xA1, 0x02, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x75, 0x07, 0x81, 0x03,
        0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0x05, 0x01, 0x26, 0xFF, 0x0F, 0x75, 0x10, 0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02, 0xC0,
        0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x75, 0x07, 0x81, 0x03,
        0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0x05, 0x01, 0x26, 0xFF, 0x0F, 0x75, 0x10, 0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02, 0xC0,
        0x05, 0x0D, 0x09, 0x54, 0x15, 0x00, 0x25, 0x02, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xC0};
    hid::Device td;
    CHECK(hid::parse(TOUCH, sizeof(TOUCH), td) && td.kind == hid::Kind::TOUCH && td.uses_ids, "hid: tela de toque reconhecida");
    auto touch_rep = [](uint8_t* r, bool d1, int x1, int y1, bool d2, int x2, int y2) {
        r[0] = 1;
        r[1] = d1; r[2] = 0; r[3] = static_cast<uint8_t>(x1); r[4] = static_cast<uint8_t>(x1 >> 8); r[5] = static_cast<uint8_t>(y1); r[6] = static_cast<uint8_t>(y1 >> 8);
        r[7] = d2; r[8] = 1; r[9] = static_cast<uint8_t>(x2); r[10] = static_cast<uint8_t>(x2 >> 8); r[11] = static_cast<uint8_t>(y2); r[12] = static_cast<uint8_t>(y2 >> 8);
        r[13] = static_cast<uint8_t>((d1 ? 1 : 0) + (d2 ? 1 : 0));
    };
    uint8_t tr[14];
    hid::TouchState ts;
    touch_rep(tr, true, 2048, 1024, false, 0, 0);
    CHECK(hid::decode_touch(td, tr, sizeof(tr), ts) && ts.down && !ts.down2 && ts.x > 32000 && ts.x < 33500 && ts.y > 16000 && ts.y < 16500, "hid: contato decodificado (0..65535)");
    // toque longo = clique direito
    inmap::TouchGestures tg;
    while (q.pop(e)) {}
    tg.update(ts, 5000, q);
    tg.idle(5700, q);
    bool right_click = false;
    while (q.pop(e)) if (e.type == InputEvent::Type::MOUSE && (e.buttons & 2) && e.source == 1) right_click = true;
    CHECK(right_click, "toque: toque longo vira clique direito");
    touch_rep(tr, false, 2048, 1024, false, 0, 0); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 5800, q);
    // dois dedos = rolagem
    while (q.pop(e)) {}
    touch_rep(tr, true, 1500, 1000, true, 2500, 1000); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 6000, q);
    touch_rep(tr, true, 1500, 1400, true, 2500, 1400); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 6050, q);
    int wheels = 0;
    while (q.pop(e)) if (e.wheel) ++wheels;
    CHECK(wheels >= 2, "toque: dois dedos rolam");
    touch_rep(tr, false, 0, 0, false, 0, 0); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 6100, q);
    // deslizar da borda inferior = Iniciar
    while (q.pop(e)) {}
    touch_rep(tr, true, 2048, 4090, false, 0, 0); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 7000, q);
    touch_rep(tr, true, 2048, 3000, false, 0, 0); hid::decode_touch(td, tr, sizeof(tr), ts); tg.update(ts, 7100, q);
    bool start = false;
    while (q.pop(e)) if (e.key == Key::SUPER) start = true;
    CHECK(start, "toque: deslizar da borda inferior abre o Iniciar");

    // tablet absoluto (descritor do usb-tablet do QEMU)
    static const uint8_t TAB[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
                                  0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00,
                                  0x26, 0xFF, 0x7F, 0x35, 0x00, 0x46, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0x05, 0x01, 0x09, 0x38, 0x15, 0x81,
                                  0x25, 0x7F, 0x35, 0x00, 0x45, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xC0, 0xC0};
    hid::Device tb;
    CHECK(hid::parse(TAB, sizeof(TAB), tb) && tb.kind == hid::Kind::TABLET, "hid: tablet absoluto reconhecido");
    const uint8_t trp[6] = {0x01, 0x00, 0x40, 0x00, 0x20, 0xFF};
    hid::PointerState pp;
    CHECK(hid::decode_pointer(tb, trp, sizeof(trp), pp) && pp.absolute && pp.buttons == 1 && pp.x > 32700 && pp.x < 32800 && pp.y > 16300 && pp.y < 16450 && pp.wheel == -1,
          "hid: relatorio do tablet (absoluto + roda)");
}

void test_keyboard() {
    Ps2KeyboardDecoder k;
    EventQueue q;
    InputEvent e;
    k.feed(0x1A, q); k.feed(0x9A, q); k.feed(0x1E, q); // ´ + a (ABNT2)
    CHECK(q.pop(e) && e.cp == 0xE1, "ABNT2: ´ + a = á");
    k.feed(0x28, q); k.feed(0x18, q);                   // ~ + o
    CHECK(q.pop(e) && e.cp == 0xF5, "ABNT2: ~ + o = õ");
    k.feed(0x2A, q); k.feed(0x28, q); k.feed(0xAA, q); k.feed(0x12, q); // Shift+~ = ^, depois e
    CHECK(q.pop(e) && e.cp == 0xEA, "ABNT2: ^ + e = ê");
    k.feed(0x27, q);
    CHECK(q.pop(e) && e.cp == 0xE7, "ABNT2: tecla ç");
    k.feed(0x1A, q); k.feed(0x39, q);
    CHECK(q.pop(e) && e.cp == '\'', "acento + espaco = acento literal");
    k.feed(0x2A, q); k.feed(0x1F, q); k.feed(0xAA, q);
    CHECK(q.pop(e) && e.cp == 'S', "Shift+s = S");
    k.feed(0x3A, q); k.feed(0x1F, q); k.feed(0x3A, q);
    CHECK(q.pop(e) && e.cp == 'S', "CapsLock");
    k.feed(0xE0, q); k.feed(0x48, q); k.feed(0xE0, q); k.feed(0xC8, q);
    CHECK(q.pop(e) && e.key == Key::UP && !e.released && q.pop(e) && e.key == Key::UP && e.released && q.empty(), "E0 48 = seta; E0 C8 = soltura (so teclas de jogo)");
    k.feed(0x1E, q); k.feed(0x9E, q); k.feed(0x26, q); k.feed(0xA6, q);   // a (jogo) e l (nao e de jogo)
    CHECK(q.pop(e) && e.cp == 'a' && !e.released && q.pop(e) && e.cp == 'a' && e.released && q.pop(e) && e.cp == 'l' && q.empty(), "soltura so para teclas de jogo");
    k.feed(0x1D, q); k.feed(0x26, q); k.feed(0x9D, q);
    CHECK(q.pop(e) && e.cp == 'l' && (e.mods & Mod::CTRL), "Ctrl+L");
    k.set_layout(KbLayout::US);
    k.feed(0x27, q);
    CHECK(q.pop(e) && e.cp == ';', "US: ponto e virgula");

    Ps2MouseDecoder m;
    m.feed(0x00, q);              // fora de sincronia: descartado
    m.feed(0x19, q); m.feed(0xF6, q); m.feed(0x05, q); // esq + dx=-10 (sinal 9 bits) dy=5
    CHECK(q.pop(e) && e.type == InputEvent::Type::MOUSE && e.dx == -10 && e.dy == -5 && (e.buttons & 1), "mouse PS/2 sinal de 9 bits");
}

void test_vfs() {
    BootInfo bi{};
    OmniFS fs;
    fs.init(bi, "x", "y");
    int adm = fs.resolve("/usuarios/admin", OmniFS::ROOT);
    CHECK(adm > 0, "resolve absoluto");
    CHECK(fs.resolve("../..", adm) == OmniFS::ROOT, "resolve ..");
    CHECK(fs.resolve("./boas_vindas.txt", adm) > 0, "resolve relativo");
    int d = fs.create(adm, "docs", true);
    CHECK(d > 0, "mkdir");
    CHECK(fs.create(adm, "docs", true) == static_cast<int>(FsError::EXISTS), "nome duplicado");
    CHECK(fs.create(adm, "a/b", false) == static_cast<int>(FsError::INVALID_NAME), "nome com barra");
    int f = fs.create(d, "x.txt", false);
    CHECK(fs.remove(d) == FsError::NOT_EMPTY, "rmdir de pasta com conteudo");
    CHECK(fs.write(f, "olá", false) == FsError::OK && fs.node(f).size_bytes == 4, "write UTF-8");
    CHECK(fs.rename(f, "y.txt") == FsError::OK && fs.resolve("/usuarios/admin/docs/y.txt", 0) == f, "rename");
    char leaf[32];
    CHECK(fs.resolve_parent("docs/novo.txt", adm, leaf, sizeof(leaf)) == d && kstd::streq(leaf, "novo.txt"), "resolve_parent");
    char path[96];
    fs.build_path(f, path, sizeof(path));
    CHECK(kstd::streq(path, "/usuarios/admin/docs/y.txt"), "build_path");
    CHECK(fs.remove(fs.resolve("/sistema/boot.log", 0)) == FsError::PROTECTED, "arquivo de sistema protegido");
    kvec<int> kids;
    fs.children_of(adm, kids);
    CHECK(kids.size >= 3 && fs.node(kids[0]).is_dir, "pastas listadas primeiro");
    kids.release();
    OmniFS::StressResult r = fs.run_stress_test();
    CHECK(r.ok && r.ops == 114, "stress OmniFS (inclui arquivo de 1 MiB)");
    // Sem limite fixo: 5000 arquivos numa pasta e um arquivo de 24 MiB.
    int many = fs.create(adm, "muitos", true);
    bool all = true;
    for (int i = 0; i < 5000; ++i) { char nm[16] = "f"; kstd::cat_u64(nm, static_cast<uint64_t>(i), sizeof(nm)); if (fs.create(many, nm, false, "x") < 0) all = false; }
    CHECK(all && fs.child_count(many) == 5000, "5000 nos (v0.4 limitava a 96)");
    const OmniNode& ref_before = fs.node(d);
    CHECK(&ref_before == &fs.node(d), "referencias estaveis apos crescer");
    size_t big = 24u << 20;
    auto* blob = static_cast<uint8_t*>(kmalloc(big));
    for (size_t i = 0; i < big; i += 4096) blob[i] = static_cast<uint8_t>(i >> 12);
    int bf = fs.create_bin(adm, "grande.bin", false, blob, big);
    CHECK(bf > 0 && fs.node(bf).size_bytes == big && memcmp(fs.node(bf).content, blob, big) == 0, "arquivo de 24 MiB (v0.4 limitava a 511 bytes)");
    kfree(blob);
    CHECK(fs.remove_tree(many) == FsError::OK && fs.resolve("/usuarios/admin/muitos", 0) < 0, "remove_tree recursivo");
    CHECK(kheap().check(), "KHeap integro apos estresse do OmniFS");
}

void test_heap() {
    KHeap& h = kheap();
    h.set_quarantine(false);       // semantica do alocador (reuso imediato) sem a quarentena do ASan
    uint64_t base_used = h.used();
    void* a = h.alloc(100);
    void* b = h.alloc(5000);
    void* c = h.alloc(33);
    CHECK(a && b && c && (reinterpret_cast<uintptr_t>(b) & 15) == 0, "alocacoes alinhadas em 16");
    h.free(b);
    void* d = h.alloc(4000);
    CHECK(d == b, "first-fit reutiliza o bloco liberado");
    h.free(a); h.free(c); h.free(d);
    CHECK(h.used() == base_used && h.check(), "coalescencia devolve tudo");
    void* blocks[512];
    for (int i = 0; i < 512; ++i) blocks[i] = h.alloc(static_cast<size_t>((i * 7919) % 3000 + 1));
    for (int i = 0; i < 512; i += 2) h.free(blocks[i]);
    for (int i = 1; i < 512; i += 2) blocks[i] = h.realloc(blocks[i], 6000);
    bool ok = true;
    for (int i = 1; i < 512; i += 2) if (!blocks[i]) ok = false;
    for (int i = 1; i < 512; i += 2) h.free(blocks[i]);
    CHECK(ok && h.used() == base_used && h.check(), "fragmentacao + realloc sem vazamento");
#if !KHEAP_ASAN
    h.free(blocks[0]); // double free ignorado (no simulador com ASan, liberar duas vezes e erro detectado)
#endif
    CHECK(h.check(), "double free nao corrompe");
    h.set_quarantine(true);
}

void test_fat() {
    kbuf img;
    // v1.2: a imagem de cartao SD gerada por tools/make_sd_image.py (MBR + FAT32)
    // e lida pelo driver FAT do proprio sistema, nao so pelo leitor do script.
    if (host_read("sd/giraos-rpi.img", img)) {
        BootInfo bi{};
        static OmniFS sdfs;
        sdfs.init(bi, "x", "y");
        int dst = sdfs.create(OmniFS::ROOT, "sd", true);
        fat::MountResult r = fat::mount_image(sdfs, reinterpret_cast<const uint8_t*>(img.data), img.size, dst);
        CHECK(r.ok && r.fat_bits == 32u, "imagem de cartao SD: MBR + FAT32 montada pelo driver do sistema");
        int efi = sdfs.resolve("/sd/EFI/BOOT/BOOTAA64.EFI", 0);
        CHECK(efi > 0 && sdfs.node(efi).size_bytes == 40002 && sdfs.node(efi).content[0] == 'M' && static_cast<uint8_t>(sdfs.node(efi).content[40001]) == ((39999 * 13) & 255), "cartao SD: EFI/BOOT/BOOTAA64.EFI integro");
        int cfg = sdfs.resolve("/sd/giraos.cfg", 0);
        CHECK(cfg > 0 && __builtin_strstr(sdfs.node(cfg).content, "modo=firmware") != nullptr, "cartao SD: giraos.cfg (nome longo) com modo=firmware");
        int fw = sdfs.resolve("/sd/RPI_EFI.fd", 0);
        int ov = sdfs.resolve("/sd/overlays/miniuart-bt.dtbo", 0);
        CHECK(fw > 0 && sdfs.node(fw).size_bytes == 70000 && ov > 0 && sdfs.node(ov).size_bytes == 1200, "cartao SD: firmware e subpasta com nome longo");
        // tabela de particoes hostil: LBA/tamanho fora da imagem nao pode ler fora do buffer
        const uint32_t bads[2] = {0xFFFFFFFFu, 0x00012000u};
        for (uint32_t bad : bads) {
            memcpy(img.data + 446 + 8, &bad, 4);
            memcpy(img.data + 446 + 12, &bad, 4);
            static OmniFS f2;
            f2.init(bi, "x", "y");
            fat::MountResult m = fat::mount_image(f2, reinterpret_cast<const uint8_t*>(img.data), img.size, f2.create(OmniFS::ROOT, "m", true));
            CHECK(!m.ok, "MBR com particao fora dos limites e recusada (sem leitura fora do buffer)");
        }
    } else CHECK(false, "fixture da imagem de cartao SD");
    const char* lst_1[] = {"disk/imagens/volume_fat32.img", "disk/imagens/volume_fat16.img"};
    for (const char* name : lst_1) {
        if (!host_read(name, img)) { CHECK(false, "fixture FAT"); continue; }
        BootInfo bi{};
        OmniFS fs;
        fs.init(bi, "x", "y");
        int dst = fs.create(OmniFS::ROOT, "montado", true);
        fat::MountResult r = fat::mount_image(fs, reinterpret_cast<const uint8_t*>(img.data), img.size, dst);
        CHECK(r.ok, "monta imagem FAT");
        CHECK(r.fat_bits == (archive::ends_with_ci(name, "fat32.img") ? 32u : 16u), "detecta FAT16/FAT32 pela contagem de clusters");
        int rel = fs.resolve("/montado/Documentos/Relatório Técnico.md", 0);
        CHECK(rel > 0 && kstd::starts_with(fs.node(rel).content, "# Relatório"), "nome longo UTF-16 com acentos (LFN)");
        int big = fs.resolve("/montado/grande.bin", 0);
        CHECK(big > 0 && fs.node(big).size_bytes == 20000, "cadeia de clusters de 20000 bytes");
        CHECK(r.files == 4 && r.dirs == 1 && kstd::streq(r.label, "GIRADISK"), "contagem de arquivos e rotulo");
    }
    img.release();
}

void test_archive() {
    using namespace archive;
    CHECK(crc32("123456789", 9) == 0xCBF43926u, "CRC32 padrao");
    kbuf f, out;
    const char* err = nullptr;
    // GZIP (DEFLATE dinamico) + verificacao CRC/ISIZE
    if (host_read("disk/compactados/texto.txt.gz", f)) {
        bool ok = gunzip(reinterpret_cast<const uint8_t*>(f.data), f.size, out, &err);
        CHECK(ok && out.size == 41 * 200 && kstd::starts_with(out.data, "GiraOS Elite descompacta"), "gunzip real");
        f.data[f.size - 9] ^= 0x55; out.clear();
        CHECK(!gunzip(reinterpret_cast<const uint8_t*>(f.data), f.size, out, &err), "gzip corrompido e rejeitado");
    }
    // ZIP (Python zipfile): stored + deflate + pastas + vazio
    BootInfo bi{};
    OmniFS fs;
    fs.init(bi, "x", "y");
    if (host_read("disk/compactados/pacote.zip", f)) {
        Listing L;
        CHECK(list_zip(reinterpret_cast<const uint8_t*>(f.data), f.size, L) && L.entries.size == 6, "lista diretorio central do ZIP");
        L.release();
        int dst = fs.create(OmniFS::ROOT, "zip", true);
        ExtractResult r = extract_all(fs, dst, "pacote.zip", reinterpret_cast<const uint8_t*>(f.data), f.size);
        CHECK(r.failed == 0 && r.files == 5, "extrai ZIP completo com CRC");
        int bin = fs.resolve("/zip/dados.bin", 0);
        bool same = bin > 0 && fs.node(bin).size_bytes == 70000;
        for (size_t i = 0; same && i < 70000; ++i)
            if (static_cast<uint8_t>(fs.node(bin).content[i]) != static_cast<uint8_t>((i * 131 + (i >> 7)) & 0xFF)) same = false;
        CHECK(same, "70000 bytes binarios identicos apos inflate");
        CHECK(fs.resolve("/zip/docs/LEIA-ME.md", 0) > 0, "subpasta do ZIP recriada");
    }
    if (host_read("disk/compactados/cli.zip", f)) {
        int dst = fs.create(OmniFS::ROOT, "cli", true);
        ExtractResult r = extract_all(fs, dst, "cli.zip", reinterpret_cast<const uint8_t*>(f.data), f.size);
        CHECK(r.failed == 0 && r.files == 2, "ZIP do Info-ZIP (Huffman fixo e dinamico)");
    }
    const char* lst_2[] = {"disk/compactados/fonte.tar", "disk/compactados/fonte.tar.gz"};
    for (const char* nm : lst_2) {
        if (!host_read(nm, f)) continue;
        int dst = fs.create(OmniFS::ROOT, archive::ends_with_ci(nm, ".gz") ? "tgz" : "tar", true);
        ExtractResult r = extract_all(fs, dst, nm + 18, reinterpret_cast<const uint8_t*>(f.data), f.size);
        CHECK(r.failed == 0 && r.files >= 1, "TAR / TAR.GZ extraidos");
    }
    CHECK(fs.resolve("/tar/fonte/sub/notas.txt", 0) > 0 && fs.node(fs.resolve("/tar/fonte/sub/notas.txt", 0)).size_bytes == 300, "USTAR com subpastas");
    const char* lst_3[] = {"disk/compactados/armazenado5.rar", "disk/compactados/armazenado4.rar"};
    for (const char* nm : lst_3) {
        if (!host_read(nm, f)) continue;
        Listing L;
        bool ok = list_rar(reinterpret_cast<const uint8_t*>(f.data), f.size, L);
        CHECK(ok && L.entries.size == 3, "cabecalhos RAR (CRC verificado)");
        L.release();
        int dst = fs.create(OmniFS::ROOT, archive::ends_with_ci(nm, "5.rar") ? "rar5" : "rar4", true);
        ExtractResult r = extract_all(fs, dst, "a.rar", reinterpret_cast<const uint8_t*>(f.data), f.size);
        CHECK(r.failed == 0 && r.files == 2, "extracao RAR armazenado");
    }
    int ola = fs.resolve("/rar5/rar/pasta/ola.txt", 0);
    CHECK(ola > 0 && kstd::streq(fs.node(ola).content, "Ola de dentro do RAR!\n"), "conteudo RAR5 correto");
    // deteccao por magic bytes
    struct Case { const char* file; Kind k; };
    Case cases[] = {{"disk/musicas/wav_s16_estereo.wav", Kind::WAV}, {"disk/musicas/mp3_128k_estereo.mp3", Kind::MP3},
                    {"disk/musicas/flac_16_estereo.flac", Kind::FLAC}, {"disk/musicas/ogg_vorbis_estereo.ogg", Kind::OGG},
                    {"disk/binarios/linux_x86_64.elf", Kind::ELF}, {"disk/binarios/windows_x64.exe", Kind::PE},
                    {"disk/binarios/macos_arm64.macho", Kind::MACHO}, {"disk/apps/demo.apk", Kind::APK},
                    {"disk/apps/classes.dex", Kind::DEX}, {"disk/compactados/armazenado4.rar", Kind::RAR},
                    {"disk/compactados/fonte.tar", Kind::TAR}, {"disk/imagens/volume_fat32.img", Kind::DISK_IMAGE},
                    {"disk/musicas/aac_lc_estereo.aac", Kind::AAC}, {"disk/musicas/aac_lc_mono.aac", Kind::AAC}, {"disk/musicas/m4a_aac_estereo.m4a", Kind::M4A}};
    int good = 0;
    for (const auto& c : cases) {
        if (!host_read(c.file, f)) continue;
        const char* base = c.file; for (const char* p = c.file; *p; ++p) if (*p == '/') base = p + 1;
        if (detect(base, reinterpret_cast<const uint8_t*>(f.data), f.size).kind == c.k) ++good;
        else printf("  deteccao falhou: %s\n", c.file);
    }
    CHECK(good == 15, "magic bytes: 15 formatos reconhecidos (inclusive AAC em ADTS com etiqueta ID3 e M4A)");
    CHECK(detect("x.md", reinterpret_cast<const uint8_t*>("# t"), 3).kind == Kind::MARKDOWN && detect("a.json", reinterpret_cast<const uint8_t*>("{}"), 2).kind == Kind::JSON, "extensao .md/.json");
    f.release(); out.release();
}

// SNR (dB) entre a saida decodificada e a referencia do ffmpeg, com busca de atraso.
static double snr_db(const int16_t* a, size_t na, const int16_t* b, size_t nb, int ch, int* lag_out) {
    double best = -1e9;
    int best_lag = 0;
    for (int lag = -64; lag <= 64; ++lag) {
        double sig = 0, err = 0;
        for (size_t i = 2000 * static_cast<size_t>(ch); i < na && i < 80000 * static_cast<size_t>(ch); ++i) {
            long j = static_cast<long>(i) + static_cast<long>(lag) * ch;
            if (j < 0 || static_cast<size_t>(j) >= nb) continue;
            double x = b[j], y = a[i];
            sig += x * x; err += (x - y) * (x - y);
        }
        double s = err > 0 ? 10 * kmath::log(sig / err) / kmath::log(10.0) : 200;
        if (s > best) { best = s; best_lag = lag; }
    }
    if (lag_out) *lag_out = best_lag;
    return best;
}

// AAC-LC: vetores por ferramenta contra o PCM do ffmpeg + contadores provando a cobertura.
static void test_aac_vectors() {
    struct V { const char* name; uint32_t rate, ch; };
    const V vs[] = {{"transientes48.aac", 48000, 2}, {"transientes11.aac", 11025, 2}, {"ruido32.aac", 32000, 2}, {"tom96.aac", 96000, 2},
                    {"tom8_mono.aac", 8000, 1}, {"tom16_tns.aac", 16000, 2}, {"intensidade44.aac", 44100, 2}, {"canais51.aac", 48000, 2}, {"pulsos.aac", 44100, 1}};
    audio::AacDecoder::Stats tot{};
    int good = 0;
    double worst = 999;
    for (const V& v : vs) {
        char path[96] = "aac/", ref[96] = "aac/";
        kstd::strcat_safe(path, v.name, sizeof(path));
        kstd::strcat_safe(ref, v.name, sizeof(ref));
        kstd::strcat_safe(ref, ".s16", sizeof(ref));
        kbuf f, r;
        if (!host_read(path, f) || !host_read(ref, r)) { printf("  [aac] sem %s\n", v.name); continue; }
        audio::AacDecoder* d = new (kmalloc(sizeof(audio::AacDecoder))) audio::AacDecoder();
        kvec<int16_t> out;
        bool ok = d->open(reinterpret_cast<const uint8_t*>(f.data), f.size);
        if (!ok) printf("  [aac] %s: %s\n", v.name, d->error());
        int16_t buf[4096];
        int n;
        while (ok && (n = d->decode(buf, 2048)) > 0) for (int i = 0; i < n * static_cast<int>(d->channels()); ++i) out.push(buf[i]);
        int lag = 99;
        double s = ok ? snr_db(out.data, out.size, reinterpret_cast<const int16_t*>(r.data), r.size / 2, static_cast<int>(v.ch), &lag) : 0;
        ok = ok && s >= 90 && lag == 0 && out.size == r.size / 2 && d->rate() == v.rate && d->channels() == v.ch && d->bad_frames() == 0;
        if (!ok) printf("  [aac] %s: snr %.1f atraso %d tamanho %zu/%zu\n", v.name, s, lag, out.size, r.size / 2);
        if (s < worst) worst = s;
        good += ok;
        const audio::AacDecoder::Stats& st = d->stats;
        tot.short_win += st.short_win; tot.tns += st.tns; tot.pns_bands += st.pns_bands; tot.is_bands += st.is_bands;
        tot.ms_bands += st.ms_bands; tot.pulses += st.pulses; tot.kbd += st.kbd; tot.blocks += st.blocks;
        d->release(); kfree(d);
        out.release(); f.release(); r.release();
    }
    char msg[200] = "AAC-LC: 9 vetores (8 a 96 kHz, 5.1 com downmix, pulsos montados bit a bit) iguais ao ffmpeg, pior SNR ";
    kstd::cat_u64(msg, static_cast<uint64_t>(worst > 0 ? worst : 0), sizeof(msg));
    kstd::strcat_safe(msg, " dB, mesma duracao", sizeof(msg));
    CHECK(good == 9 && worst >= 90, msg);
    printf("  aac: %u blocos; curtas %u, TNS %u, PNS %u bandas, intensidade %u, M/S %u, pulsos %u, KBD %u\n", tot.blocks, tot.short_win, tot.tns, tot.pns_bands,
           tot.is_bands, tot.ms_bands, tot.pulses, tot.kbd);
    CHECK(tot.short_win && tot.tns && tot.pns_bands && tot.is_bands && tot.ms_bands && tot.pulses && tot.kbd,
          "AAC-LC: janelas curtas, TNS, PNS, estereo de intensidade, M/S, pulsos e janela KBD exercitados pelos vetores");
}

// M4A (AAC-LC em MP4): lista de edicao (sem o atraso de 1024 nem o enchimento final),
// metadados iTunes, busca, e o player tocando o arquivo da pasta de musicas.
static void test_m4a() {
    kbuf f, r;
    if (!host_read("disk/musicas/m4a_aac_estereo.m4a", f) || !host_read("ref/m4a_aac_estereo.m4a.s16", r)) { CHECK(false, "m4a: fixture"); return; }
    audio::M4aDecoder* d = new (kmalloc(sizeof(audio::M4aDecoder))) audio::M4aDecoder();
    bool ok = d->open(reinterpret_cast<const uint8_t*>(f.data), f.size);
    if (!ok) printf("  [m4a] %s\n", d->error());
    kvec<int16_t> out;
    int16_t buf[4096];
    int n;
    while (ok && (n = d->decode(buf, 2048)) > 0) for (int i = 0; i < n * 2; ++i) out.push(buf[i]);
    const int16_t* rd = reinterpret_cast<const int16_t*>(r.data);
    size_t frames = out.size / 2, rframes = r.size / 4;
    int lag = 99;
    double s = ok ? snr_db(out.data, out.size, rd, r.size / 2, 2, &lag) : 0;
    // o ffmpeg 6.1 nao corta o enchimento do ultimo quadro; o GiraOS entrega a duracao exata da edicao
    bool dur_ok = frames == d->total_frames() && frames + 1024 > rframes && frames <= rframes && frames >= 119900 && frames <= 120100;
    bool meta_ok = kstd::streq(d->meta().title, "Tom de Teste") && kstd::streq(d->meta().artist, "GiraAudio");
    char msg[200] = "m4a: AAC-LC em MP4 igual ao ffmpeg (SNR ";
    kstd::cat_u64(msg, static_cast<uint64_t>(s > 0 ? s : 0), sizeof(msg));
    kstd::strcat_safe(msg, " dB, atraso 0), duracao exata da lista de edicao, titulo/artista iTunes", sizeof(msg));
    CHECK(ok && s >= 90 && lag == 0 && dur_ok && meta_ok && d->rate() == 48000 && d->channels() == 2, msg);
    bool seek_ok = false;
    if (ok) {
        d->seek(48000);
        int got = d->decode(buf, 16);
        seek_ok = got == 16 && kmath::fabs(static_cast<double>(buf[0]) - rd[48000 * 2]) <= 2 && kmath::fabs(static_cast<double>(buf[31]) - rd[48000 * 2 + 31]) <= 2;
        d->seek(24000);                                    // para tras tambem e direto
        got = d->decode(buf, 4);
        seek_ok = seek_ok && got == 4 && kmath::fabs(static_cast<double>(buf[0]) - rd[24000 * 2]) <= 2;
    }
    CHECK(seek_ok, "m4a: busca para frente e para tras cai na amostra exata");
    d->release(); kfree(d);
    out.release(); f.release(); r.release();
}

template <typename D>
static void check_decoder(const char* name, double min_snr, uint32_t rate, uint32_t ch, const char* title = nullptr) {
    char path[160] = "disk/musicas/", ref[160] = "ref/";
    kstd::strcat_safe(path, name, sizeof(path));
    kstd::strcat_safe(ref, name, sizeof(ref));
    kstd::strcat_safe(ref, ".s16", sizeof(ref));
    kbuf f, r;
    if (!host_read(path, f) || !host_read(ref, r)) { CHECK(false, name); return; }
    D* d = new (kmalloc(sizeof(D))) D();
    bool ok = d->open(reinterpret_cast<const uint8_t*>(f.data), f.size);
    if (!ok) printf("  %s: %s\n", name, d->error());
    kvec<int16_t> out;
    int16_t buf[4096];
    int n;
    while (ok && (n = d->decode(buf, 2048)) > 0) for (int i = 0; i < n * static_cast<int>(d->channels()); ++i) out.push(buf[i]);
    int lag = 0;
    double s = snr_db(out.data, out.size, reinterpret_cast<const int16_t*>(r.data), r.size / 2, static_cast<int>(ch), &lag);
    bool len_ok = out.size == r.size / 2;
    bool meta_ok = !title || kstd::streq(d->meta().title, title);
    char msg[160];
    kstd::strcpy_safe(msg, name, sizeof(msg));
    kstd::strcat_safe(msg, " vs. ffmpeg: SNR ", sizeof(msg));
    kstd::cat_u64(msg, static_cast<uint64_t>(s > 0 ? s : 0), sizeof(msg));
    kstd::strcat_safe(msg, " dB, mesma duracao, atraso 0", sizeof(msg));
    CHECK(ok && s >= min_snr && len_ok && lag == 0 && d->rate() == rate && d->channels() == ch && meta_ok, msg);
    // busca (seek) para 1 s e verificacao da amostra
    if (ok) {
        d->seek(rate);
        int got = d->decode(buf, 16);
        bool seek_ok = got == 16 && kmath::fabs(static_cast<double>(buf[0]) - reinterpret_cast<const int16_t*>(r.data)[rate * ch]) < 600;
        CHECK(seek_ok, "seek para 1 s posiciona corretamente");
    }
    d->release();
    kfree(d);
    out.release(); f.release(); r.release();
}

void test_audio() {
    float X[1024], a[2048], b[2048], sc[8192];
    uint32_t seed = 7;
    for (int k = 0; k < 1024; ++k) { seed = seed * 1103515245 + 12345; X[k] = static_cast<float>((seed >> 16) & 1023) / 512.0f - 1; }
    audio::imdct(X, a, 2048, sc);
    audio::imdct_slow(X, b, 2048);
    double e = 0, m = 0;
    for (int i = 0; i < 2048; ++i) { e += (a[i] - b[i]) * (a[i] - b[i]); m += b[i] * b[i]; }
    CHECK(kmath::sqrt(e / m) < 1e-4, "IMDCT rapida (DCT-IV via FFT) == formula direta");
    CHECK(kmath::fabs(kmath::sin(1.0) - 0.8414709848078965) < 1e-12 && kmath::fabs(kmath::exp(1.0) - 2.718281828459045) < 1e-12 &&
          kmath::fabs(kmath::log(10.0) - 2.302585092994046) < 1e-12 && kmath::fabs(kmath::pow(2.0, 0.5) - 1.4142135623730951) < 1e-12, "kmath (sem libm)");
    check_decoder<audio::WavDecoder>("wav_s16_estereo.wav", 199, 44100, 2, "Tom de Teste");
    check_decoder<audio::WavDecoder>("wav_u8_mono.wav", 199, 22050, 1);
    check_decoder<audio::WavDecoder>("wav_s24_estereo.wav", 199, 48000, 2);
    check_decoder<audio::WavDecoder>("wav_s32_mono.wav", 199, 16000, 1);
    check_decoder<audio::WavDecoder>("wav_f32_estereo.wav", 100, 44100, 2);
    check_decoder<audio::FlacDecoder>("flac_16_estereo.flac", 199, 44100, 2, "Tom de Teste");
    check_decoder<audio::FlacDecoder>("flac_24_mono.flac", 199, 48000, 1);
    check_decoder<audio::Mp3Decoder>("mp3_128k_estereo.mp3", 90, 44100, 2, "Tom de Teste");
    check_decoder<audio::Mp3Decoder>("mp3_vbr_mono.mp3", 90, 44100, 1);
    check_decoder<audio::VorbisDecoder>("ogg_vorbis_estereo.ogg", 90, 44100, 2, "Tom de Teste");
    check_decoder<audio::AacDecoder>("aac_lc_estereo.aac", 90, 44100, 2, "Tom de Teste");
    check_decoder<audio::AacDecoder>("aac_lc_mono.aac", 90, 22050, 1);
    test_aac_vectors();
    test_m4a();

    // Motor do player: fila de uma pasta, reamostragem 44.1k -> 48k no mixer do simulador.
    BootInfo bi{};
    OmniFS fs;
    fs.init(bi, "x", "y");
    int dir = fs.create(OmniFS::ROOT, "m", true);
    kbuf f;
    const char* files[] = {"disk/musicas/flac_16_estereo.flac", "disk/musicas/wav_u8_mono.wav"};
    for (const char* fl : files) { if (host_read(fl, f)) fs.create_bin(dir, fl + 13, false, f.data, f.size); }
    hal::audio_init(bi);
    audio::Player pl;
    pl.init(&fs, hal::audio_sink());
    CHECK(pl.enqueue(dir) == 2, "fila com os audios da pasta");
    CHECK(pl.play_index(0) && pl.state() == audio::PlayState::PLAYING && pl.duration_sec() == 2, "reproduz FLAC");
    uint64_t start = host_audio_frames();
    for (int i = 0; i < 400 && pl.state() != audio::PlayState::STOPPED; ++i) { host_advance_us(16667); pl.pump(); }
    uint64_t got = host_audio_frames() - start;
    CHECK(got >= 2 * 120000 - 4000 && got <= 2 * 120000 + 4000, "2 faixas de 2,5 s -> ~240000 quadros a 48 kHz (avanca a fila)");
    CHECK(host_audio_peak() > 10000, "sinal real chegou ao mixer");
    uint8_t bands[32];
    pl.spectrum(bands, 32);
    int nonzero = 0;
    for (uint8_t v : bands) if (v) ++nonzero;
    CHECK(nonzero > 4, "analisador de espectro ativo");
    f.release();
}

static bool has_c(const char* h, const char* needle) {
    size_t n = kstd::strlen(needle);
    for (const char* p = h; *p; ++p) { size_t i = 0; while (i < n && p[i] == needle[i]) ++i; if (i == n) return true; }
    return false;
}
static bool has(const kbuf& b, const char* needle) {
    size_t n = kstd::strlen(needle);
    for (size_t i = 0; i + n <= b.size; ++i) if (memcmp(b.data + i, needle, n) == 0) return true;
    return false;
}

void test_compat() {
    BootInfo bi{};
    OmniFS fs;
    fs.init(bi, "x", "y");
    struct Case { const char* file; const char* hello; int64_t code; const char* arch; };
    Case cases[] = {
        {"disk/binarios/linux_x86_64.elf", "Ola do Linux x86_64!", 42, "x86_64"},
        {"disk/binarios/linux_arm64.elf", "Ola do Linux ARM64!", 42, "ARM64"},
        {"disk/binarios/windows_x64.exe", "Ola do Windows x64 (PE32+)!", 7, "x86_64"},
        {"disk/binarios/macos_x86_64.macho", "Ola do macOS x86_64!", 42, "x86_64"},
        {"disk/binarios/macos_arm64.macho", "Ola do macOS ARM64!", 42, "ARM64"},
    };
    kbuf f;
    for (const Case& c : cases) {
        if (!host_read(c.file, f)) { CHECK(false, c.file); continue; }
        compat::Result R = compat::run_bytes(c.file, reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        bool ok = R.ok && R.exit_code == c.code && kstd::streq(R.arch, c.arch) && has(R.output, c.hello) && has(R.output, "fib(20)=6765");
        if (!ok) printf("  %s: ok=%d exit=%lld err=%s\n%s\n", c.file, R.ok, static_cast<long long>(R.exit_code), R.error, R.output.c_str());
        char msg[160] = "GiraCompat executa ";
        kstd::strcat_safe(msg, c.file + 14, sizeof(msg));
        kstd::strcat_safe(msg, " (saida identica ao nativo)", sizeof(msg));
        CHECK(ok, msg);
        if (c.code == 42) CHECK(has(R.output, "primos<1000=76127") && has(R.output, "tabela=85920"), "aritmetica (div por constante/umulh) exata");
        R.release();
    }
    // Win32: printf com varargs e MessageBoxA
    if (host_read("disk/binarios/windows_x64.exe", f)) {
        compat::Result R = compat::run_bytes("w.exe", reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        CHECK(has(R.output, "msvcrt puts funcionando") && has(R.output, "hex=ff str=ok") && has(R.events, "[MessageBox] Titulo: Ola GiraOS"), "pontes kernel32/msvcrt/user32");
        R.release();
        kbuf rep;
        compat::inspect("w.exe", reinterpret_cast<const uint8_t*>(f.data), f.size, rep);
        CHECK(has(rep, "kernel32.dll!WriteFile") && has(rep, "user32.dll!MessageBoxA") && has(rep, "PE32+"), "inspecao lista a tabela de importacao");
        rep.release();
        // robustez: binario truncado e corrompido nao derrubam o kernel
        compat::Result T = compat::run_bytes("t.exe", reinterpret_cast<const uint8_t*>(f.data), 300, fs, 0);
        CHECK(!T.ok && T.error[0], "PE truncado rejeitado com erro claro");
        T.release();
        for (size_t i = 0x400; i < f.size; i += 7) f.data[i] = static_cast<char>(0xFF ^ static_cast<uint8_t>(f.data[i]));
        compat::Result X = compat::run_bytes("x.exe", reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        CHECK(X.error[0] != 0 || X.ok, "PE corrompido: execucao contida (erro reportado, sem travar o kernel)");
        X.release();
    }
    if (host_read("disk/binarios/macos_arm64.macho", f)) {
        kbuf rep;
        compat::inspect("m", reinterpret_cast<const uint8_t*>(f.data), f.size, rep);
        CHECK(has(rep, "Mach-O") && has(rep, "__TEXT") && has(rep, "__DATA") && has(rep, "Entrada"), "inspecao Mach-O (segmentos e LC_MAIN)");
        rep.release();
    }
    // Android
    if (host_read("disk/apps/classes.dex", f)) {
        compat::Result R = compat::run_bytes("classes.dex", reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        CHECK(R.ok && has(R.output, "Ola do Android (DEX)!") && has(R.output, "soma 1..100=5050") && has(R.output, "6765\n") &&
              has(R.output, "[Log.I] GiraOS: Log via android.util.Log"), "Dalvik: laco, recursao, StringBuilder e Log");
        R.release();
        f.data[100] ^= 1;
        compat::Result C = compat::run_bytes("classes.dex", reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        CHECK(!C.ok && kstd::starts_with(C.error, "checksum"), "DEX com Adler-32 invalido rejeitado");
        C.release();
    }
    if (host_read("disk/apps/demo.apk", f)) {
        compat::Result R = compat::run_bytes("demo.apk", reinterpret_cast<const uint8_t*>(f.data), f.size, fs, 0);
        CHECK(R.ok && has(R.output, "soma 1..100=5050") && kstd::starts_with(R.detail, "LMain;->main (com.giraos.demo)"), "APK: unzip nativo + manifesto + DEX");
        R.release();
    }
    // Arquivos via syscalls Linux (open/write/read no OmniFS) com um programa montado aqui.
    f.release();
}

void test_sched() {
    TaskScheduler s;
    s.init();
    size_t base = s.active_count();
    uint32_t a = s.spawn_job(JobType::PRIMES);
    CHECK(a >= 100, "spawn");
    CHECK(!s.terminate(100), "servico critico protegido");
    s.run_workers(1000000ULL * 5); // 5 ms virtuais
    CHECK(s.find(a)->st[1] > 10, "worker de primos executou de verdade");
    CHECK(s.set_paused(a, true), "pausar");
    uint64_t before = s.find(a)->st[1];
    s.run_workers(1000000ULL);
    CHECK(s.find(a)->st[1] == before, "tarefa pausada nao executa");
    TaskScheduler::StressResult r = s.run_stress_test();
    CHECK(r.ok && r.ops == 192, "stress do escalonador");
    CHECK(s.terminate(a) && s.active_count() == base, "sem vazamento de slots");
    for (int i = 0; i < 40; ++i) s.spawn_job(JobType::HASH);
    r = s.run_stress_test();
    CHECK(r.skipped, "stress com tabela cheia e pulado");
}

void test_mm_exclusions() {
    const size_t SZ = 64ULL << 20;
    auto* arena = static_cast<uint8_t*>(malloc(SZ));
    BootInfo* bi = static_cast<BootInfo*>(malloc(sizeof(BootInfo)));
    memset(bi, 0, sizeof(BootInfo));
    uint64_t base = (reinterpret_cast<uint64_t>(arena) + 0xFFFFF) & ~0xFFFFFULL;
    bi->region_count = 1;
    bi->regions[0] = {base, (SZ - (2 << 20)) / 4096, EfiMem::CONVENTIONAL, 1};
    bi->kernel_image_base = base + (8 << 20);
    bi->kernel_image_size = 1 << 20;
    bi->boot_stack_ptr = base + (20 << 20);   // pilha NO MEIO da maior regiao
    bi->fb.base_addr = base + (50 << 20);
    bi->fb.size_bytes = 4 << 20;
    MemoryManager mm;
    mm.init(*bi);
    uint64_t hb = mm.heap_base(), he = hb + mm.heap_cap();
    auto overlaps = [&](uint64_t s, uint64_t e) { return hb < e && s < he; };
    CHECK(hb != 0, "heap escolhido");
    CHECK(!overlaps(bi->kernel_image_base, bi->kernel_image_base + bi->kernel_image_size), "heap nao sobrepoe imagem");
    CHECK(!overlaps(bi->boot_stack_ptr - 0x40000, bi->boot_stack_ptr + 0x40000), "heap nao sobrepoe pilha");
    CHECK(!overlaps(bi->fb.base_addr, bi->fb.base_addr + bi->fb.size_bytes), "heap nao sobrepoe VRAM");
    CHECK(mm.heap_cap() >= (20ULL << 20), "maior pedaco livre escolhido");
    void* p = mm.alloc(100, 3);
    CHECK(p && (reinterpret_cast<uint64_t>(p) & 63) == 0, "alinhamento invalido cai para 64");
    CHECK(mm.alloc(SZ * 2) == nullptr, "alocacao gigante falha sem overflow");
    // Regressao v1.2: o indicador de RAM contava a arena inteira do KHeap como "em uso".
    {
        uint64_t before = mm.heap_used();
        CHECK(mm.alloc(8 << 20, 64, false) != nullptr, "arena de 8 MiB reservada para o KHeap");
        uint64_t reserved = mm.heap_used();
        CHECK(reserved >= before + (8 << 20), "heap_used() conta a arena reservada");
        CHECK(mm.in_use(8 << 20, 0) <= before + 64, "in_use(): arena vazia nao conta como memoria em uso");
        CHECK(mm.in_use(8 << 20, 1 << 20) == reserved - (7 << 20), "in_use(): so o que o KHeap realmente alocou");
        CHECK(mm.in_use(8 << 20, 9 << 20) == reserved && mm.in_use(~0ULL, 0) == 0, "in_use(): entradas incoerentes nao estouram");
    }
    MemoryManager::StressResult r = mm.run_stress_test();
    CHECK(r.ok, "stress de memoria");
    free(bi);
    free(arena);
}

void test_compositor_primitives() {
    MemoryManager mm;
    void* ram = malloc(16 << 20);
    mm.init_raw(ram, 16 << 20, 16 << 20, 16 << 20);
    FramebufferInfo fb{};
    auto* vram = static_cast<uint32_t*>(malloc(203 * 101 * 4));
    fb.base_addr = reinterpret_cast<uint64_t>(vram);
    fb.width = 199; fb.height = 101; fb.pixels_per_scanline = 203; fb.pixel_order = PixelOrder::BGRX;
    Compositor g;
    g.init(fb, mm);
    g.fill_rect(0, 0, 199, 101, Palette::OLED_BLACK);
    g.fill_round({10, 10, 50, 30}, 8, Palette::TEXT_PRIMARY);
    CHECK(g.pixel(10, 10) == g.pack(Palette::OLED_BLACK), "canto arredondado fica transparente");
    CHECK(g.pixel(35, 25) == g.pack(Palette::TEXT_PRIMARY), "centro preenchido");
    g.set_clip({0, 0, 20, 20});
    g.fill_rect(0, 0, 199, 101, Palette::ACCENT_RED);
    CHECK(g.pixel(25, 25) != g.pack(Palette::ACCENT_RED) && g.pixel(5, 5) == g.pack(Palette::ACCENT_RED), "clip respeitado");
    g.reset_clip();
    // Fundo preto puro (0,0,0): isola a formula do blend — OLED_BLACK
    // (13,17,23) deslocaria o resultado para 134/136.
    g.fill_rect(0, 0, 199, 101, Color{0, 0, 0, 255});
    g.fill_rect(0, 0, 199, 101, Color{255, 255, 255, 128});
    Color c = g.unpack(g.pixel(150, 90));
    CHECK(c.r == 128 && c.g == 128, "blend 50% exato");
    g.present();
    bool same = true;
    for (int y = 0; y < 101 && same; ++y)
        for (int x = 0; x < 199; ++x) if (vram[y * 203 + x] != g.pixel(x, y)) { same = false; break; }
    CHECK(same, "present com pitch != largura");
    g.fill_rect(190, 50, 9, 1, Palette::ACCENT_GREEN);
    g.present();
    CHECK(g.last_present_rows() == 1 && vram[50 * 203 + 198] == g.pixel(198, 50), "present copia so a linha alterada");
    g.present();
    CHECK(g.last_present_rows() == 0, "quadro identico nao toca a VRAM");
    int32_t w = g.text_width("ação", 1);
    CHECK(w == 4 * g.char_w(1), "largura de texto (legado, mono) conta codepoints");
    CHECK(g.text_width("WWW", Type::body) > g.text_width("iii", Type::body), "GiraSans e proporcional");
    free(vram);
    free(ram);
}

// Video so por Blt (virtio-gpu): sem framebuffer linear, present() envia
// faixas de linhas alteradas por hal::fb_blt (no simulador, para um buffer).
void test_compositor_blt() {
    MemoryManager mm;
    void* ram = malloc(16 << 20);
    mm.init_raw(ram, 16 << 20, 16 << 20, 16 << 20);
    const uint32_t W = 320, H = 300;
    FramebufferInfo fb{};
    fb.base_addr = 0; fb.size_bytes = 0;
    fb.width = W; fb.height = H; fb.pixels_per_scanline = W; fb.pixel_order = PixelOrder::BGRX;
    fb.blt_gop = 1;
    auto* tela = static_cast<uint32_t*>(malloc(W * H * 4));
    memset(tela, 0, W * H * 4);
    host_set_blt_target(tela, W, W, H);
    Compositor g;
    g.init(fb, mm);
    g.present();
    CHECK(host_blt_calls() == 0, "sem funcao de Blt, present() nao copia nada");
    g.set_blt(&hal::fb_blt);
    CHECK(g.uses_blt(), "Blt ativo sem framebuffer linear");
    g.fill_rect(0, 0, W, H, Palette::OLED_BLACK);
    g.fill_round({20, 20, 120, 80}, 10, Palette::ACCENT_CYAN);
    g.present();
    auto igual = [&] {
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) if (tela[y * W + x] != g.pixel(static_cast<int32_t>(x), static_cast<int32_t>(y))) return false;
        return true;
    };
    CHECK(igual(), "Blt: tela igual ao backbuffer apos o 1o quadro");
    CHECK(g.last_present_blits() == (H + 127) / 128, "Blt: quadro inteiro em faixas de ate 128 linhas");
    // Duas alteracoes pequenas e distantes: duas faixas estreitas.
    g.fill_rect(300, 10, 5, 3, Palette::ACCENT_GREEN);
    g.fill_rect(7, 250, 4, 2, Palette::ACCENT_RED);
    uint64_t px0 = host_blt_pixels();
    g.present();
    CHECK(g.last_present_blits() == 2 && host_blt_pixels() - px0 == 5 * 3 + 4 * 2, "Blt: so os retangulos alterados vao para a tela");
    CHECK(igual(), "Blt: tela igual ao backbuffer apos alteracoes parciais");
    // Linhas proximas (vao de ate 8 linhas) ficam na mesma faixa.
    g.fill_rect(50, 100, 10, 1, Palette::TEXT_PRIMARY);
    g.fill_rect(60, 106, 10, 1, Palette::TEXT_PRIMARY);
    g.present();
    CHECK(g.last_present_blits() == 1 && g.last_present_rows() == 2, "Blt: linhas proximas numa faixa so");
    CHECK(igual(), "Blt: faixa com vao copia certo");
    g.present();
    CHECK(g.last_present_blits() == 0 && g.last_present_rows() == 0, "Blt: quadro identico nao chama o firmware");
    host_set_blt_target(nullptr, 0, 0, 0);
    free(tela);
    free(ram);
}

// v1.3: rotacao da tela. Desenha em coordenadas logicas e confere cada pixel
// fisico (framebuffer linear com pitch != largura, e por GOP.Blt) nas 4 rotacoes.
void test_rotation() {
    MemoryManager mm;
    void* ram = malloc(32 << 20);
    mm.init_raw(ram, 32 << 20, 32 << 20, 32 << 20);
    const uint32_t W = 160, H = 96, PITCH = 168;
    for (int blt = 0; blt < 2; ++blt) {
        FramebufferInfo fb{};
        auto* tela = static_cast<uint32_t*>(malloc(PITCH * H * 4));
        memset(tela, 0, PITCH * H * 4);
        fb.width = W; fb.height = H; fb.pixel_order = PixelOrder::BGRX;
        if (blt) { fb.base_addr = 0; fb.pixels_per_scanline = W; fb.blt_gop = 1; host_set_blt_target(tela, PITCH, W, H); }
        else { fb.base_addr = reinterpret_cast<uint64_t>(tela); fb.pixels_per_scanline = PITCH; }
        Compositor g;
        g.init(fb, mm);
        if (blt) g.set_blt(&hal::fb_blt);
        for (int q = 0; q < 4; ++q) {
            bool ok = g.set_rotation(q);
            const int32_t lw = static_cast<int32_t>(g.width()), lh = static_cast<int32_t>(g.height());
            bool dims = ok && (q & 1 ? (lw == static_cast<int32_t>(H) && lh == static_cast<int32_t>(W)) : (lw == static_cast<int32_t>(W) && lh == static_cast<int32_t>(H)));
            g.fill_rect(0, 0, lw, lh, Palette::OLED_BLACK);
            g.fill_rect(3, 5, 20, 7, Palette::ACCENT_RED);              // marca perto do canto superior esquerdo logico
            g.fill_rect(lw - 9, lh - 4, 9, 4, Palette::ACCENT_GREEN);   // e no canto inferior direito
            g.present();
            bool same = true;
            for (int32_t y = 0; y < lh && same; ++y)
                for (int32_t x = 0; x < lw; ++x) {
                    int32_t px, py;
                    switch (q) {
                        case 1: px = static_cast<int32_t>(W) - 1 - y; py = x; break;
                        case 2: px = static_cast<int32_t>(W) - 1 - x; py = static_cast<int32_t>(H) - 1 - y; break;
                        case 3: px = y; py = static_cast<int32_t>(H) - 1 - x; break;
                        default: px = x; py = y; break;
                    }
                    if (tela[static_cast<size_t>(py) * PITCH + static_cast<size_t>(px)] != g.pixel(x, y)) { same = false; break; }
                }
            char m[96] = "rotacao ";
            kstd::cat_u64(m, static_cast<uint64_t>(q * 90), sizeof(m));
            kstd::strcat_safe(m, blt ? " (GOP.Blt)" : " (framebuffer linear)", sizeof(m));
            kstd::strcat_safe(m, ": dimensoes e cada pixel fisico", sizeof(m));
            CHECK(dims && same, m);
            g.fill_rect(1, 1, 2, 1, Palette::TEXT_PRIMARY);
            g.present();
            CHECK(g.last_present_rows() == 1, "rotacao: so a linha logica alterada e enviada");
        }
        if (blt) host_set_blt_target(nullptr, 0, 0, 0);
        free(tela);
    }
    CHECK(devc::classify(1280, 800, false) == devc::Kind::COMPUTER && devc::classify(800, 1280, false) == devc::Kind::PORTRAIT_MONITOR,
          "categoria: sem toque = computador / monitor em retrato");
    CHECK(devc::classify(412, 915, true) == devc::Kind::PHONE && devc::classify(1280, 800, true) == devc::Kind::TABLET,
          "categoria: com toque = celular (lado menor < 700 pt) / tablet");
    free(ram);
}

// ------------------------------------------------------------------ cenario

// ------------------------------------------------------------------ disco de fixtures -> OmniFS
// Le build/fixtures/disk.lst e cria cada arquivo em /disco (mesma arvore que o
// carregador UEFI ingere via EFI_SIMPLE_FILE_SYSTEM_PROTOCOL).
static int load_disk(OmniFS& fs) {
    kbuf lst;
    if (!host_read("disk.lst", lst)) return 0;
    int disco = fs.resolve("/disco", 0);
    int files = 0;
    const char* p = lst.c_str();
    while (*p) {
        char line[256]; size_t k = 0;
        while (*p && *p != '\n' && k < 255) line[k++] = *p++;
        line[k] = 0;
        if (*p) ++p;
        if (!k) continue;
        if (line[k - 1] == '/') { line[k - 1] = 0; fs.mkdirs(disco, line); continue; }
        char rel[300] = "disk/";
        kstd::strcat_safe(rel, line, sizeof(rel));
        kbuf b;
        if (!host_read(rel, b)) continue;
        char leaf[64];
        int parent = fs.resolve_parent(line, disco, leaf, sizeof(leaf));
        if (parent >= 0 && fs.create_bin(parent, leaf, false, b.c_str(), b.size) >= 0) ++files;
        b.release();
    }
    lst.release();
    return files;
}

static bool same_text(const kbuf& a, const kbuf& b) { return a.size == b.size && !memcmp(a.c_str(), b.c_str(), a.size); }
static void show_diff(const char* what, const kbuf& want, const kbuf& got) {
    printf("  --- %s: esperado (%zu B)\n%s\n  --- obtido (%zu B)\n%s\n", what, want.size, want.c_str(), got.size, got.c_str());
}
static bool write_host(const char* path, const void* d, size_t n) {
    int fd = open(path, 0x241, 0755);
    if (fd < 0) return false;
    write(fd, d, n);
    close(fd);
    return true;
}

static OmniFS g_ufs;          // OmniFS dos testes de aplicativos (disco de fixtures)
static bool g_ufs_ready = false;
static OmniFS& ufs() {
    if (!g_ufs_ready) { BootInfo bi{}; g_ufs.init(bi, "x86_64", "host"); load_disk(g_ufs); g_ufs_ready = true; }
    return g_ufs;
}

void test_forge() {
    OmniFS& fs = ufs();
    CHECK(fs.resolve("/disco/repos/py_calc/main.py", 0) >= 0, "disco de fixtures carregado no OmniFS");
    struct Case { const char* repo; forge::Kind kind; const char* manifest; const char* ref; const char* elf; };
    const Case cases[] = {
        {"py_calc", forge::Kind::PYTHON, "requirements.txt", "repo_py_calc", nullptr},
        {"py_torture", forge::Kind::PYTHON, "(inferido)", "repo_py_torture", nullptr},
        {"js_app", forge::Kind::JS, "package.json", "repo_js_app", nullptr},
        {"js_torture", forge::Kind::JS, "(inferido)", "repo_js_torture", nullptr},
        {"sh_tools", forge::Kind::SHELL, "build.sh", "repo_sh_tools", nullptr},
        {"c_app", forge::Kind::C, "CMakeLists.txt", "repo_c_app", "c_app"},
        {"c_torture", forge::Kind::C, "Makefile", "repo_c_torture", "c_torture"},
    };
    int apps = fs.mkdirs(0, "/apps");
    for (const Case& c : cases) {
        char path[128] = "/disco/repos/";
        kstd::strcat_safe(path, c.repo, sizeof(path));
        int dir = fs.resolve(path, 0);
        forge::Project p;
        forge::Analyzer an(fs);
        bool ok = an.analyze(dir, p);
        char m[160];
        kstd::strcpy_safe(m, "GiraForge analisa ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
        CHECK(ok && p.kind == c.kind && kstd::streq(p.manifest, c.manifest), m);
        kbuf want, rc;
        char rel[96] = "ref/"; kstd::strcat_safe(rel, c.ref, sizeof(rel)); kstd::strcat_safe(rel, ".out", sizeof(rel));
        host_read(rel, want);
        rel[0] = 0; kstd::strcat_safe(rel, "ref/", sizeof(rel)); kstd::strcat_safe(rel, c.ref, sizeof(rel)); kstd::strcat_safe(rel, ".rc", sizeof(rel));
        host_read(rel, rc);
        int64_t want_rc = 0;
        kstd::parse_i64(rc.c_str(), want_rc);
        if (c.kind == forge::Kind::SHELL) { int old = fs.resolve("/tmp/saida_sh", 0); if (old >= 0) fs.remove_tree(old); }
        forge::RunResult R = forge::run_project(fs, p);
        kstd::strcpy_safe(m, "saida identica a referencia real: ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
        bool same = same_text(want, R.out) && R.exit_code == want_rc;
        if (!same) { show_diff(c.repo, want, R.out); printf("  err=%s rc=%d/%lld\n", R.err.c_str(), R.exit_code, (long long)want_rc); }
        CHECK(same, m);
        R.release();
        // empacota .gapp e executa o app instalado
        if (c.kind == forge::Kind::SHELL) { int old = fs.resolve("/tmp/saida_sh", 0); if (old >= 0) fs.remove_tree(old); }
        kbuf x64, a64;
        forge::BuildResult B = forge::build_app(fs, p, apps, &x64, &a64);
        kstd::strcpy_safe(m, ".gapp construido: ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
        CHECK(B.ok && B.app_node >= 0, m);
        if (B.ok) {
            const OmniNode& an2 = fs.node(B.app_node);
            forge::RunResult G = forge::run_gapp(fs, reinterpret_cast<const uint8_t*>(an2.content), an2.size_bytes);
            kstd::strcpy_safe(m, ".gapp executa igual: ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
            CHECK(same_text(want, G.out) && G.exit_code == want_rc, m);
            G.release();
        }
        if (c.elf) {
            // binario AArch64 gerado roda no tradutor ARM64 com a mesma saida
            compat::Result A = compat::run_bytes("a64.elf", reinterpret_cast<const uint8_t*>(a64.c_str()), a64.size, fs, dir);
            kstd::strcpy_safe(m, "ELF AArch64 do GiraForge CC (tradutor): ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
            CHECK(A.ok && same_text(want, A.output) && A.exit_code == want_rc, m);
            if (!same_text(want, A.output)) show_diff("arm64", want, A.output);
            A.release();
            compat::Result X = compat::run_bytes("x64.elf", reinterpret_cast<const uint8_t*>(x64.c_str()), x64.size, fs, dir);
            kstd::strcpy_safe(m, "ELF x86_64 do GiraForge CC (tradutor): ", sizeof(m)); kstd::strcat_safe(m, c.repo, sizeof(m));
            CHECK(X.ok && same_text(want, X.output) && X.exit_code == want_rc, m);
            X.release();
            char out[160] = "build/forge/"; kstd::strcat_safe(out, c.elf, sizeof(out)); kstd::strcat_safe(out, ".x64.elf", sizeof(out));
            CHECK(write_host(out, x64.c_str(), x64.size), "ELF x86_64 gravado para execucao nativa no hospedeiro");
            char out2[160] = "build/forge/"; kstd::strcat_safe(out2, c.elf, sizeof(out2)); kstd::strcat_safe(out2, ".a64.elf", sizeof(out2));
            write_host(out2, a64.c_str(), a64.size);
        }
        x64.release(); a64.release(); B.release(); p.release(); want.release(); rc.release();
    }
    // C++ (iostream, struct como tipo, auto, bool) — arquivo unico
    {
        int n = fs.resolve("/disco/repos/c_torture/conta.cpp", 0);
        forge::Project p;
        p.kind = forge::Kind::C; p.dir = fs.node(n).parent_idx; p.sources.push(n);
        kstd::strcpy_safe(p.name, "conta", sizeof(p.name));
        forge::RunResult R = forge::run_project(fs, p);
        kbuf want; host_read("ref/repo_conta_cpp.out", want);
        CHECK(same_text(want, R.out), "C++ (std::cout/struct/auto) identico ao g++");
        if (!same_text(want, R.out)) show_diff("conta.cpp", want, R.out);
        forge::cc::CompileResult C = forge::cc::compile_project(fs, p.dir, p.sources, true, false);
        if (C.ok) write_host("build/forge/conta_cpp.x64.elf", C.x64.bytes.c_str(), C.x64.bytes.size);
        C.release(); R.release(); want.release(); p.release();
    }
    // diagnosticos com arquivo:linha
    {
        int tmp = fs.mkdirs(0, "/tmp/forge_err");
        int a = fs.create(tmp, "erro.py", false, "x = 1\nif x > 0:\nprint('sem indentacao')\n");
        forge::RunResult R = forge::run_script_node(fs, a, forge::Lang::PYTHON);
        CHECK(!R.ok && has(R.err, "erro.py:3") && has(R.err, "SyntaxError"), "Python: SyntaxError com arquivo:linha");
        R.release();
        int b = fs.create(tmp, "div.py", false, "def f(a):\n    return a // 0\n\nprint(f(3))\n");
        R = forge::run_script_node(fs, b, forge::Lang::PYTHON);
        CHECK(!R.ok && has(R.err, "ZeroDivisionError") && has(R.err, "linha 2"), "Python: excecao em tempo de execucao com linha");
        R.release();
        int c = fs.create(tmp, "ref.js", false, "const a = 1;\nconsole.log(a + naoExiste);\n");
        R = forge::run_script_node(fs, c, forge::Lang::JS);
        CHECK(!R.ok && has(R.err, "ReferenceError") && has(R.err, "naoExiste"), "JS: ReferenceError");
        R.release();
        int d = fs.create(tmp, "ruim.c", false, "#include <stdio.h>\nint main(void) {\n    int x = 1;\n    return y + x;\n}\n");
        kvec<int> one; one.push(d);
        forge::cc::CompileResult C = forge::cc::compile_project(fs, tmp, one, true, true);
        CHECK(!C.ok && kstd::starts_with(C.error, "ruim.c:4: erro: identificador nao declarado"), "CC: erro de compilacao com arquivo:linha");
        C.release();
        int e = fs.create(tmp, "fp.c", false, "int main(void) { double d = 1.5; return 0; }\n");
        one.clear(); one.push(e);
        C = forge::cc::compile_project(fs, tmp, one, true, false);
        CHECK(!C.ok && has_c(C.error, "ponto flutuante"), "CC: ponto flutuante recusado explicitamente (sem gerar codigo errado)");
        C.release();
        one.release();
        int g = fs.create(tmp, "loop.py", false, "while True:\n    pass\n");
        R = forge::run_script_node(fs, g, forge::Lang::PYTHON, 200000);
        CHECK(!R.ok && has(R.err, "limite de instrucoes"), "VM: limite de instrucoes contem lacos infinitos");
        R.release();
    }
    // JSON (RFC 8259) e dtoa mais curto
    {
        forge::Vm vm; vm.lang = forge::Lang::JS;
        forge::Value v;
        const char* js = "{\"a\":[1,2.5,-3e2,{\"b\":null}],\"s\":\"\\u00e7\\n\",\"t\":true}";
        CHECK(forge::lib::parse_json(vm, js, kstd::strlen(js), v) && v.t == forge::VT::DICT, "parser JSON");
        kbuf o; forge::lib::json_dump(vm, v, o);
        CHECK(kstd::streq(o.c_str(), "{\"a\":[1,2.5,-300,{\"b\":null}],\"s\":\"\xC3\xA7\\n\",\"t\":true}"), "JSON ida e volta");
        o.clear(); forge::dtoa::format(0.1 + 0.2, o, true);
        CHECK(kstd::streq(o.c_str(), "0.30000000000000004"), "repr(0.1+0.2) como CPython");
        o.clear(); forge::dtoa::format(1e22, o, false);
        CHECK(kstd::streq(o.c_str(), "1e+22"), "Number(1e22) como JS");
        o.clear(); forge::dtoa::format(5e-324, o, true);
        CHECK(kstd::streq(o.c_str(), "5e-324"), "menor subnormal");
        o.clear(); forge::dtoa::format(123456.789, o, true);
        CHECK(kstd::streq(o.c_str(), "123456.789"), "decimal curto");
        o.release(); vm.release();
    }
    CHECK(kheap().check(), "heap integro apos GiraForge");
}

void test_markdown() {
    OmniFS& fs = ufs();
    int n = fs.resolve("/disco/docs/GUIA.md", 0);
    CHECK(n >= 0, "GUIA.md presente");
    if (n < 0) return;
    Compositor g;
    md::Renderer r;
    md::Theme th{Palette::TEXT_PRIMARY, Palette::ACCENT_CYAN, Palette::TEXT_DIM, Palette::OLED_BLACK, Palette::ACCENT_GREEN, Palette::ACCENT_CYAN};
    int32_t h = r.render(g, {0, 0, 600, 400}, fs.node(n).content, fs.node(n).size_bytes, 0, th, 1, false);
    CHECK(r.headings == 3, "Markdown: 3 titulos");
    CHECK(r.bullets == 6, "Markdown: 6 itens de lista (inclui aninhado e numerados)");
    if (r.code_lines != 4) printf("  code_lines=%u headings=%u bullets=%u\n", r.code_lines, r.headings, r.bullets);
    CHECK(r.code_lines == 4, "Markdown: bloco de codigo com 4 linhas");
    CHECK(r.links == 1 && r.bold_runs >= 2, "Markdown: link e negrito");
    int32_t h2 = r.render(g, {0, 0, 200, 400}, fs.node(n).content, fs.node(n).size_bytes, 0, th, 1, false);
    CHECK(h > 100 && h2 > h, "Markdown: quebra de linha aumenta a altura em largura menor");
}

void test_ide() {
    OmniFS& fs = ufs();
    static ide::Studio st;
    ShellContext ctx;
    ctx.fs = &fs;
    st.init(ctx);
    int dir = fs.resolve("/disco/repos/c_app", 0);
    // [INTEGRACAO v2.2 / P-01] Sem fixtures o diretorio nao existe, o
    // workspace nao abre nenhuma aba e active_tab() e nullptr: o CHECK
    // abaixo dereferenciava o nulo e o UBSan abortava o simulador
    // (host_sim.cpp:1169, "member access within null pointer of type
    // 'const struct Tab'"). Falhar limpo aqui, sem dereferenciar.
    CHECK(dir >= 0, "IDE: /disco/repos/c_app presente (fixtures carregadas)");
    if (dir < 0) return;
    bool opened = st.open_workspace(dir);
    CHECK(opened && st.active_tab(), "IDE abre o workspace (ao menos uma aba)");
    if (!st.active_tab()) return;
    const ide::Tab* at0 = st.active_tab();
    CHECK(st.tab_count() == 1 && kstd::streq(fs.node(at0->node).name, "main.c"), "IDE abre o ponto de entrada do projeto");
    auto sym = [&](const char* nm, const char* kind) { for (size_t i = 0; i < st.symbols().size; ++i) if (kstd::streq(st.symbols()[i].name, nm) && kstd::streq(st.symbols()[i].kind, kind)) return true; return false; };
    CHECK(sym("fib", "funcao") && sym("main", "funcao") && sym("mdc", "funcao") && sym("soma_primos", "funcao") && sym("LIMITE", "macro"), "indice de simbolos do projeto");
    auto k = [&](Key key, uint8_t mods = 0, uint32_t cp = 0) { InputEvent e = make_key(key, mods, cp); st.handle_key(e); };
    auto ty = [&](const char* s) { while (*s) { uint32_t cp = kstd::utf8_next(s); k(Key::CHAR, 0, cp); } };
    // vai ao fim, cria funcao: chave auto-fechada + indentacao inteligente
    k(Key::END, Mod::CTRL);
    k(Key::ENTER);
    ty("int dobro(int x) {");
    k(Key::ENTER);
    ty("return x * 2;");
    const kbuf& t = st.active_tab()->text;
    const char* tail = "int dobro(int x) {\n    return x * 2;\n}";
    CHECK(t.size >= kstd::strlen(tail) && !memcmp(t.c_str() + t.size - kstd::strlen(tail), tail, kstd::strlen(tail)), "fecha chaves e indenta automaticamente");
    CHECK(st.active_tab()->dirty, "aba marcada como modificada");
    // autocompletar com simbolos do projeto
    k(Key::ENTER);
    ty("so");
    k(Key::CHAR, Mod::CTRL, ' ');
    k(Key::ENTER);
    CHECK(has(st.active_tab()->text, "soma_primos"), "Ctrl+Espaco completa com simbolo do projeto");
    // desfazer remove o ultimo grupo
    size_t before = st.active_tab()->text.size;
    k(Key::CHAR, Mod::CTRL, 'z');
    CHECK(st.active_tab()->text.size < before, "Ctrl+Z desfaz");
    for (int i = 0; i < 8; ++i) k(Key::CHAR, Mod::CTRL, 'z');
    CHECK(!has(st.active_tab()->text, "dobro"), "desfazer volta ao conteudo original");
    // buscar
    k(Key::CHAR, Mod::CTRL, 'f');
    ty("mdc(84");
    k(Key::ENTER);
    k(Key::ESC);
    // F2 renomear 'mdc' -> 'maior_div' em todo o projeto (fora de strings)
    k(Key::LEFT); k(Key::LEFT); k(Key::LEFT); k(Key::LEFT);   // cursor dentro de "mdc" na chamada? (string)
    // posiciona no identificador real: busca "mdc(a" em mathx.c via definicao
    int mx = fs.resolve("/disco/repos/c_app/mathx.c", 0);
    st.open_file(mx);
    k(Key::HOME, Mod::CTRL);
    for (int i = 0; i < 2; ++i) k(Key::DOWN);       // linha 3: int mdc(int a, int b) {
    k(Key::HOME);
    for (int i = 0; i < 5; ++i) k(Key::RIGHT);      // sobre "mdc"
    k(Key::F2);
    for (int i = 0; i < 3; ++i) k(Key::BACKSPACE);
    ty("maior_div");
    k(Key::ENTER);
    int hdr = fs.resolve("/disco/repos/c_app/mathx.h", 0);
    int mainc = fs.resolve("/disco/repos/c_app/main.c", 0);
    CHECK(has_c(fs.node(hdr).content, "int maior_div(int a, int b);") && has_c(fs.node(mx).content, "int maior_div(int a, int b) {"), "F2 renomeia em todos os arquivos");
    CHECK(has_c(fs.node(mainc).content, "printf(\"mdc(84, 36) = %d\\n\", maior_div(84, 36));"), "renomear preserva strings e troca chamadas");
    // F12 ir para a definicao
    st.open_file(mainc);
    k(Key::CHAR, Mod::CTRL, 'f');
    ty("soma_primos(LIMITE");
    k(Key::ENTER); k(Key::ESC);
    for (int i = 0; i < 10; ++i) k(Key::LEFT);
    k(Key::F12);
    CHECK(st.active_tab() && st.active_tab()->node == mx, "F12 abre a definicao em outro arquivo");
    // F5: compilar e executar (perfil Visual Studio) com saida no painel
    st.handle_key(make_key(Key::F5));
    Console& out = st.output();
    bool saw = false, saw_app = false;
    for (int32_t i = 0; i < out.line_count(); ++i) { Tone tn; const char* l = out.text_at(i, tn); if (has_c(l, "mdc(84, 36) = 12")) saw = true; if (has_c(l, "/apps/calc.gapp")) saw_app = true; }
    CHECK(saw && saw_app && st.last_run_ok(), "Compilar e Executar: .gapp instalado e saida correta apos refatoracao");
    // verificacao: Python com erro de sintaxe e C com identificador nao declarado
    int tmp = fs.mkdirs(0, "/tmp/idews");
    int bad = fs.create(tmp, "ruim.py", false, "def f(:\n    pass\n");
    st.open_workspace(tmp);
    st.open_file(bad);
    st.handle_key(make_key(Key::F7, Mod::CTRL));
    if (!(st.problems().size >= 1 && st.problems()[0].line == 1)) for (size_t i = 0; i < st.problems().size; ++i) printf("  prob %d %s\n", st.problems()[i].line, st.problems()[i].msg);
    CHECK(st.problems().size >= 1 && st.problems()[0].line == 1 && st.problems()[0].error, "Verificar: erro de sintaxe Python na linha 1");
    int badc = fs.create(tmp, "ruim.c", false, "int main(void) {\n    return nada;\n}\n");
    st.open_file(badc);
    st.handle_key(make_key(Key::F7, Mod::CTRL));
    CHECK(st.problems().size >= 1 && st.problems()[0].line == 2, "Verificar: erro do GiraForge CC na linha 2");
    int unb = fs.create(tmp, "chaves.js", false, "function f() {\n  if (x) {\n    return 1;\n}\n");
    st.open_file(unb);
    st.handle_key(make_key(Key::F7, Mod::CTRL));
    bool brace = false;
    for (size_t i = 0; i < st.problems().size; ++i) if (has_c(st.problems()[i].msg, "chaves sem fechamento") || has_c(st.problems()[i].msg, "esperado")) brace = true;
    CHECK(brace, "analise estatica: chaves desbalanceadas");
    // perfis
    for (int i = 0; i < 6; ++i) { st.cycle_profile(); }
    CHECK(st.profile() == ide::Profile::VISUAL_STUDIO, "6 perfis em ciclo");
    // Android Studio executa APK do workspace via Dalvik
    int apkdir = fs.resolve("/disco/apps", 0);
    st.set_profile(ide::Profile::ANDROID_STUDIO);
    st.open_workspace(apkdir);
    st.handle_key(make_key(Key::F5));
    bool dalvik = false;
    for (int32_t i = 0; i < out.line_count(); ++i) { Tone tn; const char* l = out.text_at(i, tn); if (has_c(l, "Dalvik")) dalvik = true; }
    CHECK(dalvik && st.last_run_ok(), "perfil Android Studio executa APK/DEX pelo GiraCompat");
    // syntax highlight: tokens por linguagem
    int kws = 0, strs = 0, coms = 0;
    const char* line = "int x = 42; // comentario \"a\"";
    ide::Highlighter::line(ide::Lang::C, line, kstd::strlen(line), 0, [&](size_t, size_t, ide::Tk tk) { if (tk == ide::Tk::TYPE) ++kws; if (tk == ide::Tk::COMMENT) ++coms; });
    const char* pyl = "def f(s='x'):  # c";
    ide::Highlighter::line(ide::Lang::PYTHON, pyl, kstd::strlen(pyl), 0, [&](size_t, size_t, ide::Tk tk) { if (tk == ide::Tk::STRING) ++strs; if (tk == ide::Tk::KEYWORD) ++kws; });
    int st2 = ide::Highlighter::line(ide::Lang::C, "/* abre", 7, 0, [](size_t, size_t, ide::Tk) {});
    CHECK(kws == 2 && strs == 1 && coms == 1 && st2 == 1, "realce: tipos, palavras-chave, strings, comentarios e estado multi-linha");
    int jk = 0;
    const char* jl = "{\"nome\": \"gira\", \"n\": 3}";
    ide::Highlighter::line(ide::Lang::JSON, jl, kstd::strlen(jl), 0, [&](size_t, size_t, ide::Tk tk) { if (tk == ide::Tk::KEY) ++jk; });
    CHECK(jk == 2, "realce JSON distingue chaves");
}

void test_shell_apps() {
    OmniFS& fs = ufs();
    static Console con;
    static Shell sh;
    static audio::Player pl;
    pl.init(&fs, hal::audio_sink());
    ShellContext ctx;
    ctx.fs = &fs;
    ctx.player = &pl;
    sh.init(ctx, &con);
    auto run = [&](const char* c) { con.clear(); sh.execute(c); };
    auto said = [&](const char* needle) { for (int32_t i = 0; i < con.line_count(); ++i) { Tone tn; if (has_c(con.text_at(i, tn), needle)) return true; } return false; };
    // Regressao v1.2: "ls -la" aceitava as opcoes mas as ignorava.
    {
        int t = fs.mkdirs(0, "/tmp/lsreg");
        fs.create(t, "visivel.txt", false, "12345");
        fs.create(t, ".oculto", false, "x");
        fs.mkdirs(t, "sub");
        auto count = [&]() { return con.line_count(); };
        run("ls /tmp/lsreg");
        CHECK(said("visivel.txt") && said("sub/") && !said(".oculto") && count() == 2, "ls: oculta nomes iniciados por ponto");
        run("ls -a /tmp/lsreg");
        CHECK(said(".oculto") && said("../") && count() == 5, "ls -a: mostra ocultos, . e ..");
        run("ls -l /tmp/lsreg");
        CHECK(said("-rw") && said("drw") && said("5  +") && !said(".oculto"), "ls -l: tipo, protecao, tamanho e hora");
        run("ls -la /tmp/lsreg");
        CHECK(said("-rw") && said(".oculto") && said("../") && count() == 5, "ls -la: opcoes combinadas");
        run("ls -l -a /tmp/lsreg");
        CHECK(said(".oculto") && said("drw"), "ls -l -a: opcoes separadas");
        run("ls -lh /sistema");
        CHECK(said("r-"), "ls -lh: itens de sistema aparecem como somente leitura");
        run("ls -z /tmp/lsreg");
        CHECK(said("opcao invalida") && !said("visivel.txt"), "ls: opcao desconhecida e recusada com erro claro");
        run("ls /tmp/lsreg /tmp/lsreg/sub");
        CHECK(said("/tmp/lsreg:") && said("/tmp/lsreg/sub:") && said("(vazio)"), "ls: varios caminhos");
        run("ls -la /nao/existe");
        CHECK(said("nao encontrado") || said("não encontrado"), "ls -la em caminho inexistente: erro, sem travar");
        fs.remove_tree(t);
    }
    run("tipo /disco/compactados/pacote.zip");
    CHECK(said("Arquivo ZIP"), "tipo: ZIP por bytes magicos");
    run("tipo /disco/musicas/flac_16_estereo.flac");
    CHECK(said("FLAC") || said("audio"), "tipo: FLAC");
    run("extrair /disco/compactados/fonte.tar.gz /tmp/ext_tgz");
    CHECK(said("[extrair]") && fs.resolve("/tmp/ext_tgz", 0) >= 0 && fs.child_count(fs.resolve("/tmp/ext_tgz", 0)) > 0, "extrair tar.gz");
    run("inspecionar /disco/compactados/armazenado5.rar");
    CHECK(said("entrada(s)"), "inspecionar RAR5");
    run("inspecionar /disco/binarios/windows_x64.exe");
    CHECK(said("PE") || said("kernel32"), "inspecionar PE32+");
    run("executar /disco/binarios/linux_arm64.elf");
    CHECK(said("fib(20)=6765") && said("codigo de saida 42"), "executar ELF ARM64 pelo tradutor");
    run("executar /disco/binarios/macos_x86_64.macho");
    CHECK(said("fib(20)=6765"), "executar Mach-O");
    run("montar /disco/imagens/volume_fat32.img");
    CHECK(said("[montar] FAT32") && fs.resolve("/montado/volume_fat32_img", 0) >= 0, "montar imagem FAT32");
    run("gira analisar /disco/repos/js_app");
    CHECK(said("package.json") && said("left-pad"), "gira analisar lista manifesto e dependencias");
    run("gira build /disco/repos/py_calc");
    CHECK(said("app instalado: /apps/py_calc.gapp"), "gira build instala .gapp");
    run("executar /apps/py_calc.gapp");
    CHECK(said("fatorial(10) = 3628800"), "executar .gapp de script");
    run("python /disco/repos/py_calc/util.py");
    CHECK(said("[ok]"), "python <arquivo>");
    run("node /disco/repos/js_app/index.js");
    CHECK(said("fib14 = 377"), "node <arquivo>");
    run("apps");
    CHECK(said("py_calc.gapp"), "apps lista /apps");
    run("tocar /disco/musicas");
    CHECK(said("tocando:") && pl.state() == audio::PlayState::PLAYING && pl.queue().size >= 4, "tocar pasta enfileira e toca");
    for (int i = 0; i < 40; ++i) { host_advance_us(10000); pl.pump(); }
    CHECK(pl.total_output_frames() > 0, "player entrega PCM ao dispositivo");
    run("volume 35");
    CHECK(pl.volume() == 35 && said("volume 35"), "volume");
    run("proxima");
    CHECK(pl.current() == 1, "proxima faixa");
    run("fila");
    CHECK(said(" > "), "fila marca a faixa atual");
    run("parar");
    CHECK(pl.state() == audio::PlayState::STOPPED, "parar");
    run("executar /disco/docs/GUIA.md");
    CHECK(said("nao executavel"), "arquivo nao executavel recusado com mensagem");
    pl.clear_queue();
}

struct Sim {
    BootInfo* bi = nullptr;
    uint8_t*  ram = nullptr;
    uint32_t* vram = nullptr;
    uint32_t  w = 0, h = 0, pitch = 0;
    bool      bgrx = true;
    const char* out = ".";
};

void run_ms(uint64_t ms) {
    uint64_t target = host_now_us() + ms * 1000;
    while (host_now_us() < target) kernel_step();
}

void key(Key k, uint8_t mods = 0) { host_push(make_key(k, mods)); run_ms(30); }
void type(const char* s) {
    while (*s) {
        uint32_t cp = kstd::utf8_next(s);
        host_push(make_key(Key::CHAR, 0, cp));
        kernel_step(); // consome a fila (capacidade 32) a cada tecla
    }
    run_ms(40);
}
void cmd(const char* s) { type(s); key(Key::ENTER); }
void mouse(int32_t dx, int32_t dy, uint8_t buttons) {
    InputEvent e; e.type = InputEvent::Type::MOUSE; e.dx = dx; e.dy = dy; e.buttons = buttons;
    host_push(e); run_ms(30);
}

void shot(const Sim& s, const char* name) {
    char path[256];
    kstd::strcpy_safe(path, s.out, sizeof(path));
    kstd::strcat_safe(path, "/", sizeof(path));
    kstd::cat_u64(path, s.w, sizeof(path)); kstd::strcat_safe(path, "x", sizeof(path));
    kstd::cat_u64(path, s.h, sizeof(path)); kstd::strcat_safe(path, "_", sizeof(path));
    kstd::strcat_safe(path, name, sizeof(path));
    kstd::strcat_safe(path, ".ppm", sizeof(path));
    int fd = open(path, 0x241, 0644);
    if (fd < 0) { printf("  nao abriu %s\n", path); return; }
    char hdr[64] = "P6\n";
    kstd::cat_u64(hdr, s.w, sizeof(hdr)); kstd::strcat_safe(hdr, " ", sizeof(hdr));
    kstd::cat_u64(hdr, s.h, sizeof(hdr)); kstd::strcat_safe(hdr, "\n255\n", sizeof(hdr));
    write(fd, hdr, kstd::strlen(hdr));
    auto* row = static_cast<uint8_t*>(malloc(s.w * 3));
    for (uint32_t y = 0; y < s.h; ++y) {
        for (uint32_t x = 0; x < s.w; ++x) {
            uint32_t p = s.vram[y * s.pitch + x];
            uint8_t lo = p & 0xFF, mid = (p >> 8) & 0xFF, hi = (p >> 16) & 0xFF;
            row[x * 3 + 0] = s.bgrx ? hi : lo;
            row[x * 3 + 1] = mid;
            row[x * 3 + 2] = s.bgrx ? lo : hi;
        }
        write(fd, row, s.w * 3);
    }
    free(row);
    close(fd);
}

// VRAM deve ser identica ao backbuffer, exceto sob o cursor.
bool vram_matches(const Sim& s) {
    Compositor& g = kernel_compositor();
    for (uint32_t y = 0; y < s.h; ++y)
        for (uint32_t x = 0; x < s.w; ++x) {
            if (s.vram[y * s.pitch + x] != g.pixel(static_cast<int32_t>(x), static_cast<int32_t>(y))) return false;
        }
    return true;
}

bool console_has(const char* needle) {
    Console& c = kernel_console();
    for (int32_t i = 0; i < c.line_count(); ++i) {
        Tone t;
        const char* l = c.text_at(i, t);
        size_t n = kstd::strlen(needle);
        for (const char* p = l; *p; ++p) if (memcmp(p, needle, n) == 0) return true;
    }
    return false;
}

void boot_sim(Sim& s) {
    const size_t RAM = 384ULL << 20;
    s.ram = static_cast<uint8_t*>(malloc(RAM));
    s.vram = static_cast<uint32_t*>(malloc(static_cast<size_t>(s.pitch) * s.h * 4));
    memset(s.vram, 0, static_cast<size_t>(s.pitch) * s.h * 4);
    s.bi = static_cast<BootInfo*>(malloc(sizeof(BootInfo)));
    BootInfo& bi = *s.bi;
    memset(&bi, 0, sizeof(bi));
    bi.magic = 0x474952414F53454CULL;
    bi.arch = CpuArch::UNKNOWN;
    kstd::strcpy_safe(bi.cpu_vendor, "CPU Virtual do Simulador", sizeof(bi.cpu_vendor));
    kstd::strcpy_safe(bi.firmware_vendor, "SimUEFI", sizeof(bi.firmware_vendor));
    uint64_t base = (reinterpret_cast<uint64_t>(s.ram) + 0xFFFFF) & ~0xFFFFFULL;
    bi.region_count = 1;
    bi.regions[0] = {base, (RAM - (2 << 20)) / 4096, EfiMem::CONVENTIONAL, 1};
    bi.total_ram_bytes = 512ULL << 20;
    bi.usable_ram_bytes = RAM;
    bi.boot_stack_ptr = base + (300ULL << 20);
    bi.fb = {reinterpret_cast<uint64_t>(s.vram), static_cast<uint64_t>(s.pitch) * s.h * 4, s.w, s.h, s.pitch,
             s.bgrx ? PixelOrder::BGRX : PixelOrder::RGBX, 0};
    bi.boot_time = {2026, 11, 29, 10, 18, 0, 1, 2047};
    bi.gop_mode_count = 30;

    // Volume de boot simulado: mesma tabela DiskEntry que o carregador UEFI
    // monta lendo /giraos_disk via EFI_SIMPLE_FILE_SYSTEM_PROTOCOL.
    {
        // heap provisorio so para ler os fixtures (o kernel_init cria o heap definitivo)
        static void* boot_arena = malloc(64ULL << 20);
        kheap().init(boot_arena, 64ULL << 20);
        kbuf lst;
        if (host_read("disk.lst", lst)) {
            uint32_t n = 0;
            for (size_t i = 0; i < lst.size; ++i) if (lst.data[i] == '\n') ++n;
            auto* ents = static_cast<DiskEntry*>(malloc(sizeof(DiskEntry) * (n + 1)));
            memset(ents, 0, sizeof(DiskEntry) * (n + 1));
            uint32_t c = 0;
            const char* p = lst.c_str();
            while (*p && c < n) {
                char line[240]; size_t k = 0;
                while (*p && *p != '\n' && k < 239) line[k++] = *p++;
                line[k] = 0;
                if (*p) ++p;
                if (!k) continue;
                DiskEntry& e = ents[c];
                if (line[k - 1] == '/') { line[k - 1] = 0; e.is_dir = 1; }
                kstd::strcpy_safe(e.path, line, sizeof(e.path));
                if (!e.is_dir) {
                    char rel[300] = "disk/";
                    kstd::strcat_safe(rel, line, sizeof(rel));
                    kbuf b;
                    host_read(rel, b);
                    void* mem = malloc(b.size ? b.size : 1);
                    memcpy(mem, b.c_str(), b.size);
                    e.data = reinterpret_cast<uint64_t>(mem);
                    e.size = b.size;
                    bi.disk_total_bytes += b.size;
                    b.release();
                }
                ++c;
            }
            bi.disk_entries = reinterpret_cast<uint64_t>(ents);
            bi.disk_entry_count = c;
            bi.disk_from_subdir = 1;
            lst.release();
        }
    }

    host_vnet().dev.router.backend = &g_bridge;              // porta 443 -> servidor TLS de teste (Python/OpenSSL)
    host_vnet().dev.router.tls_port = tls_port("ec");
    kernel_init(&bi);
}

bool click_hit(const Sim& s, Hit k, int32_t arg, uint8_t button);
int scenario(Sim& s) {
    boot_sim(s);
    DesktopEnvironment& d = kernel_desktop();
    Compositor& g = kernel_compositor();
    CHECK(g.double_buffered() && g.has_shadow(), "buffer duplo + shadow alocados");

    run_ms(1300);
    shot(s, "01_boot");
    run_ms(1200);
    CHECK(d.screen() == SystemScreen::LOCK_SCREEN, "boot termina na tela de bloqueio");
    shot(s, "02_bloqueio");
    CHECK(vram_matches(s), "VRAM == backbuffer (sem cursor)");

    key(Key::ENTER);
    CHECK(d.screen() == SystemScreen::DESKTOP, "Enter desbloqueia");
    run_ms(100);
    shot(s, "03_desktop");

    // Explorador: navegacao por teclado e criacao.
    key(Key::F2);
    key(Key::DOWN); key(Key::DOWN);
    type("n");   // novo arquivo
    type("m");   // nova pasta
    run_ms(80);
    int adm = kernel_fs().resolve("/usuarios/admin", 0);
    CHECK(kernel_fs().find_child(adm, "nota_1.txt") >= 0, "N cria nota_1.txt");
    CHECK(kernel_fs().find_child(adm, "pasta_1") >= 0, "M cria pasta_1");
    int nota = kernel_fs().find_child(adm, "nota_1.txt");
    // Del exige confirmacao
    key(Key::UP);
    shot(s, "04_explorador");

    // Terminal
    key(Key::F4);
    CHECK(d.focused_window() == WIN_TERMINAL, "F4 foca o terminal");
    cmd("ajuda");
    cmd("mkdir docs");
    cmd("echo olá, mundo! > docs/a.txt");
    cmd("echo segunda linha >> docs/a.txt");
    cmd("cat docs/a.txt");
    int a = kernel_fs().resolve("/usuarios/admin/docs/a.txt", 0);
    CHECK(a > 0 && kstd::streq(kernel_fs().node(a).content, "olá, mundo!\nsegunda linha"), "echo > e >> no OmniFS");
    cmd("spawn primos");
    cmd("spawn hash");
    cmd("spawn collatz");
    cmd("fuso -3");
    cmd("data");
    CHECK(console_has("07:"), "fuso -3 aplicado ao relogio (10:18 UTC -> 07:xx)");
    CHECK(console_has("domingo, 29 de novembro de 2026"), "data por extenso");
    cmd("comando_inexistente");
    CHECK(console_has("comando desconhecido"), "erro amigavel");
    type("cat docs/");
    key(Key::TAB);
    run_ms(50);
    CHECK(kstd::streq(d.shell().input(), "cat docs/a.txt "), "Tab completa caminho");
    key(Key::ENTER);
    run_ms(3200); // 3 s virtuais para medir CPU
    cmd("ps");
    cmd("sys");
    CHECK(kernel_stats().cpu_pct_x10 > 0, "CPU% medido (nao simulado)");
    const SovereignTask* t = kernel_scheduler().tasks();
    bool worker_cpu = false;
    for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) if (t[i].kind == TaskKind::WORKER && t[i].cpu_pct_x10 > 0) worker_cpu = true;
    CHECK(worker_cpu, "workers consomem CPU real");
    CHECK(kernel_stats().fps > 0, "FPS medido");
    // Regressao v1.2: com a area de trabalho parada o contador mostrava 0 FPS.
    key(Key::F4);            // fecha o terminal: nada mais muda na tela
    run_ms(2500);
    CHECK(kernel_stats().fps >= 50 && kernel_stats().fps <= 61, "FPS efetivo ~60 com a tela parada (era 0)");
    CHECK(kernel_stats().redraw_fps <= kernel_stats().fps, "redesenhos por segundo nunca passam da taxa efetiva");
    key(Key::F4);
    run_ms(50);
    shot(s, "05_terminal");
    // v1.2: rede pelo laco principal do kernel (virtio-net simulada + roteador virtual)
    CHECK(net::stack().up() && net::stack().ip() == net::ipv4(10, 0, 2, 15) && net::stack().gateway() == net::ipv4(10, 0, 2, 2),
          "kernel: DHCP concluido pelo laco principal (virtio-net simulada)");
    cmd("ping 10.0.2.2 -c 1");
    run_ms(1500);
    CHECK(console_has("1 enviados, 1 recebidos, 0% de perda"), "terminal: ping no gateway pelo kernel");

    // Monitor de tarefas
    key(Key::F3);
    run_ms(1100);
    shot(s, "06_tarefas");
    type("p"); // pausa a selecionada (servico do nucleo: aviso)
    key(Key::END);

    // Suite de estresse
    key(Key::F2);
    type("s");
    run_ms(60);
    const StressReport& r = d.stress_report();
    CHECK(r.executed && r.mm.ok && r.sched.ok && r.fs.ok, "suite de estresse aprovada");
    CHECK(r.fill_mpix > 0, "benchmark de composicao medido (relogio virtual: tempo ~0)");
    CHECK(d.overlay() == Overlay::STRESS, "modal de estresse aberto");
    shot(s, "07_estresse");
    key(Key::ESC);
    CHECK(d.overlay() == Overlay::NONE, "Esc fecha o modal");

    // Ajuda
    key(Key::F1);
    shot(s, "08_ajuda");
    key(Key::ESC);

    // Visualizador
    key(Key::F2);
    key(Key::HOME);
    for (int i = 0; i < 6; ++i) key(Key::DOWN);
    key(Key::ENTER);
    if (d.overlay() == Overlay::VIEWER) shot(s, "09_visualizador");
    key(Key::ESC);

    // Exclusao com confirmacao: 1a tecla Del so avisa, 2a exclui.
    key(Key::F2);
    key(Key::END);  // nota_1.txt e o ultimo item (pastas primeiro, ordem alfabetica)
    int nota_idx = kernel_fs().find_child(adm, "nota_1.txt");
    key(Key::DEL);
    CHECK(kernel_fs().is_valid(nota_idx), "1o Del pede confirmacao");
    key(Key::DEL);
    CHECK(!kernel_fs().is_valid(nota_idx) || kernel_fs().node(nota_idx).parent_idx != adm ||
          !kstd::streq(kernel_fs().node(nota_idx).name, "nota_1.txt"), "2o Del exclui");
    (void)nota;

    // Mouse: move, hover e arrasto de janela pela barra de titulo.
    Rect before = d.window_rect(WIN_EXPLORER);
    mouse(-4000, -4000, 0);
    mouse(before.x / g.scale() + 200, before.y / g.scale() + 10, 0); // HAL entrega deltas fisicos; o kernel aplica o ganho HiDPI
    run_ms(40);
    CHECK(!vram_matches(s), "cursor desenhado so na VRAM (save-under preserva a cena)");
    mouse(0, 0, 1);    // pressiona no titulo
    mouse(60, 40, 1);  // arrasta
    mouse(0, 0, 0);    // solta
    run_ms(60);
    Rect after = d.window_rect(WIN_EXPLORER);
    if (s.w / static_cast<uint32_t>(g.scale()) >= 900 && s.h / static_cast<uint32_t>(g.scale()) >= 600)
        CHECK(after.x == before.x + 60 * g.scale() && after.y == before.y + 40 * g.scale(), "janela arrastada pelo titulo");
    else
        CHECK(after.x == before.x, "modo compacto: janelas fixas maximizadas");
    shot(s, "10_mouse");

    // ---------------- v0.4.1: disco de boot, Markdown, GiraAudio, compactados, GiraStudio, apps
    if (kernel_disk_import().files < 40) printf("  disco: %u arquivos %u pastas %u ignorados, count=%u\n", kernel_disk_import().files, kernel_disk_import().dirs, kernel_disk_import().skipped, s.bi->disk_entry_count);
    CHECK(kernel_disk_import().files >= 40 && kernel_fs().resolve("/disco/musicas", 0) >= 0, "volume de boot ingerido em /disco");
    key(Key::F4);
    cmd("md /disco/docs/GUIA.md");
    run_ms(60);
    CHECK(d.overlay() == Overlay::VIEWER && d.viewer_markdown(), "md abre o visualizador Markdown rico");
    shot(s, "12_markdown");
    key(Key::ESC);
    cmd("tocar /disco/musicas");
    run_ms(1500);
    CHECK(kernel_player().state() == audio::PlayState::PLAYING && host_audio_frames() > 48000, "musica tocando no mixer PCM (1,5 s virtuais)");
    CHECK(host_audio_peak() > 1000, "amostras nao silenciosas chegam ao dispositivo");
    key(Key::F7);
    run_ms(200);
    CHECK(d.focused_window() == WIN_PLAYER, "F7 abre o player");
    shot(s, "13_player");
    InputEvent nx = make_key(Key::CHAR, 0, 'n');
    host_push(nx); run_ms(400);
    CHECK(kernel_player().current() == 1, "player: N avanca a faixa");
    shot(s, "14_player_faixa2");
    // Explorador abre compactado (inspetor) e extrai
    int zipn = kernel_fs().resolve("/disco/compactados/pacote.zip", 0);
    d.open_node(zipn);
    run_ms(40);
    CHECK(d.overlay() == Overlay::ARCHIVE, "explorador abre ZIP no inspetor");
    shot(s, "15_compactado");
    type("x");
    run_ms(40);
    CHECK(kernel_fs().resolve("/disco/compactados/pacote_extraido", 0) >= 0, "X extrai ao lado do arquivo");
    // executavel estrangeiro pelo explorador
    int exe = kernel_fs().resolve("/disco/binarios/windows_x64.exe", 0);
    d.open_node(exe);
    run_ms(40);
    CHECK(d.overlay() == Overlay::ARCHIVE, "explorador abre PE no inspetor");
    type("e");
    run_ms(60);
    CHECK(console_has("fib(20)=6765") && d.focused_window() == WIN_TERMINAL, "PE executado pelo GiraCompat a partir do explorador");
    // audio pelo explorador
    int ogg = kernel_fs().resolve("/disco/musicas/ogg_vorbis_estereo.ogg", 0);
    d.open_node(ogg);
    run_ms(100);
    CHECK(d.focused_window() == WIN_PLAYER && kernel_fs().node(kernel_player().current_node()).name[0] == 'o', "explorador toca OGG no player");
    // GiraStudio
    key(Key::F4);
    cmd("ide /disco/repos/c_app");
    run_ms(80);
    CHECK(d.focused_window() == WIN_IDE && d.studio().tab_count() >= 1, "ide abre o GiraStudio no projeto");
    shot(s, "16_ide_visualstudio");
    run_ms(400);                                             // fim da animacao de abertura (antes ela mostra um instantaneo)
    // Regressao v1.2: a grade do editor era fixa (9 px) e a fonte avancava menos,
    // abrindo vaos entre os tokens realcados. A grade tem de ser o avanco real.
    CHECK(d.studio().cell_width() == kernel_compositor().mono_advance(Font{static_cast<uint16_t>(13 * d.studio().ui_scale()), Weight::REGULAR, true}) &&
          d.studio().cell_width() != 9 * d.studio().ui_scale(), "IDE: grade do editor igual ao avanco da fonte monoespacada");
    key(Key::F5);
    run_ms(80);
    CHECK(d.studio().last_run_ok(), "F5 no GiraStudio compila e executa");
    shot(s, "17_ide_build");
    InputEvent pc = make_key(Key::CHAR, Mod::CTRL, 'p');
    for (int i = 0; i < 4; ++i) { host_push(pc); run_ms(30); }   // Visual Studio -> Cursor
    CHECK(d.studio().profile() == ide::Profile::CURSOR, "perfil Cursor (assistente) selecionavel");
    shot(s, "18_ide_cursor");
    d.studio().open_workspace(kernel_fs().resolve("/disco/repos/py_calc", 0));
    for (int i = 0; i < 4; ++i) { host_push(pc); run_ms(30); }   // Cursor -> Android -> VS -> Xcode -> IntelliJ
    CHECK(d.studio().profile() == ide::Profile::INTELLIJ, "perfil IntelliJ");
    host_push(pc); run_ms(30);
    CHECK(d.studio().profile() == ide::Profile::PYCHARM, "perfil PyCharm");
    run_ms(40);
    shot(s, "19_ide_pycharm");
    // apps instalados aparecem na area de trabalho
    key(Key::F4);
    cmd("gira build /disco/repos/js_app");
    cmd("gira build /disco/repos/c_app");
    InputEvent cw = make_key(Key::CHAR, Mod::CTRL, 'w');
    for (int i = 0; i < 16; ++i) { host_push(cw); run_ms(20); }   // fecha abas da IDE e depois as janelas
    run_ms(60);
    CHECK(kernel_fs().resolve("/apps/calc.gapp", 0) >= 0 && kernel_fs().resolve("/apps/js-app.gapp", 0) >= 0, "apps instalados em /apps");
    CHECK(d.focused_window() < 0, "Ctrl+W fecha abas e janelas: area de trabalho livre com os icones dos apps");
    shot(s, "20_apps_desktop");
    key(Key::F4);
    cmd("executar /apps/calc.gapp");
    CHECK(console_has("calc nativo no GiraOS Elite"), "app nativo executado pelo terminal");
    CHECK(kheap().check(), "heap do kernel integro apos todos os apps");

    // Ajustes: as 9 paginas (incluindo Conta) cabem na barra lateral em qualquer resolucao
    d.focus_for_test(WIN_SETTINGS);
    run_ms(400);
    {
        Rect body = d.hit_rect(Hit::WIN_BODY, WIN_SETTINGS);
        Rect last = d.hit_rect(Hit::APP, app_ctrl(WIN_SETTINGS, SettingsApp::PAGE_ACCOUNT));
        CHECK(!body.empty() && !last.empty() && last.y >= body.y && last.bottom() <= body.bottom(), "Ajustes: pagina Conta visivel na barra lateral");
    }
    host_push(cw); run_ms(60);

    // Visao de tarefas (F8): cada janela aberta aparece uma vez. A ordem antiga tinha tres
    // entradas do Explorador (dois zeros sobrando) e ele aparecia em tres cartoes.
    d.focus_for_test(WIN_EXPLORER);
    d.focus_for_test(WIN_TERMINAL);
    run_ms(400);
    key(Key::F8);
    run_ms(400);
    CHECK(d.hit_count(Hit::TASKVIEW_WIN, WIN_EXPLORER) == 1 && d.hit_count(Hit::TASKVIEW_WIN, WIN_TERMINAL) == 1, "visao de tarefas: cada janela em um cartao so");
    key(Key::ESC);
    run_ms(300);
    host_push(cw); run_ms(60);
    host_push(cw); run_ms(60);

    // v1.9: Conectividade (bateria, Wi-Fi, Bluetooth, radio, TV) pelo terminal e pela janela
    key(Key::F4);
    cmd("wifi");
    CHECK(console_has("=== Wi-Fi ==="), "terminal: wifi lista adaptadores Wi-Fi detectados");
    cmd("bt");
    CHECK(console_has("=== Bluetooth ==="), "terminal: bt lista adaptadores Bluetooth detectados");
    cmd("radio status");
    CHECK(console_has("Internet ==="), "terminal: radio status");
    cmd("conectividade");
    run_ms(300);
    CHECK(d.focused_window() == WIN_CONNECT, "conectividade abre a janela Conectividade");
    {
        static const char* const tabs[] = {"12_conect_bateria", "12_conect_wifi", "12_conect_bt", "12_conect_radio", "12_conect_tv"};
        bool all = true;
        for (int t = 0; t < 5; ++t) {
            all = click_hit(s, Hit::APP, app_ctrl(WIN_CONNECT, ConnectApp::C_TAB + t), 1) && all;
            run_ms(200);
            shot(s, tabs[t]);
        }
        CHECK(all, "Conectividade: as 5 abas respondem ao clique");
    }
    host_push(cw); run_ms(60);

    // Tema
    key(Key::F4);
    cmd("tema violeta");
    run_ms(60);
    shot(s, "11_tema");
    cmd("reiniciar");
    run_ms(40);
    CHECK(host_reboot_requests() == 1, "reiniciar chama a HAL");

    // Quadro estatico: segundo present nao deve copiar nada.
    run_ms(50);
    d.force_redraw();
    run_ms(20);
    d.force_redraw();
    run_ms(20);
    CHECK(kernel_stats().present_rows < s.h, "present parcial em quadro quase identico");

    CHECK(host_serial_bytes() > 0, "console espelhado na serial");
    return 0;
}

// ------------------------------------------------------------------ vitrine (GiraOS 1.0)
// Percorre cada parte do desktop novo e dos apps, verifica o comportamento e
// grava uma captura de cada tela.
void move_to(const Sim& s, int32_t x, int32_t y, uint8_t buttons = 0) {
    InputEvent e; e.type = InputEvent::Type::MOUSE; e.absolute = 1; e.buttons = buttons;
    e.dx = static_cast<int32_t>((static_cast<int64_t>(x) * 65535 + (s.w - 2)) / (s.w - 1));
    e.dy = static_cast<int32_t>((static_cast<int64_t>(y) * 65535 + (s.h - 2)) / (s.h - 1));
    host_push(e); run_ms(30);
}
void click_at(const Sim& s, int32_t x, int32_t y, uint8_t button = 1) { move_to(s, x, y, 0); move_to(s, x, y, button); move_to(s, x, y, 0); }
bool click_hit(const Sim& s, Hit k, int32_t arg, uint8_t button = 1) {
    Rect r = kernel_desktop().hit_rect(k, arg);
    if (r.empty()) return false;
    click_at(s, r.x + r.w / 2, r.y + r.h / 2, button);
    return true;
}
void chord(uint32_t cp, uint8_t mods) { host_push(make_key(Key::CHAR, mods, cp)); run_ms(40); }
void settle() { run_ms(260); }
// Fecha todas as janelas (Ctrl+W repetido) para cada foto mostrar um app limpo.
void close_all() {
    for (int i = 0; i < 24 && kernel_desktop().focused_window() >= 0; ++i) { host_push(make_key(Key::CHAR, Mod::CTRL, 'w')); run_ms(30); }
    run_ms(220);
}

// Foto de perfil (Ajustes > Conta): escolher, recortar arrastando, salvar,
// remover, recarregar do arquivo e conferir os pixels do avatar.
bool is_red(uint32_t p) { return ((p >> 16) & 255) > 200 && ((p >> 8) & 255) < 40 && (p & 255) < 40; }
bool is_blue(uint32_t p) { return ((p >> 16) & 255) < 40 && ((p >> 8) & 255) < 40 && (p & 255) > 200; }
int find_picture(SettingsApp& st, OmniFS& fs, const char* name) {
    for (int i = 0; i < st.picture_count(); ++i) if (kstd::streq(fs.node(st.picture_node(i)).name, name)) return i;
    return -1;
}
void test_profile_photo(Sim& s) {
    DesktopEnvironment& d = kernel_desktop();
    OmniFS& fs = kernel_fs();
    SettingsApp& st = d.settings_app();
    UserProfile& up = user_profile();
    CHECK(!up.has_photo(), "perfil comeca sem foto (iniciais)");
    // imagem sintetica 200 x 100: metade esquerda vermelha, direita azul
    static uint32_t synth[200 * 100];
    for (int y = 0; y < 100; ++y) for (int x = 0; x < 200; ++x) synth[y * 200 + x] = x < 100 ? 0xFFFF0000u : 0xFF0000FFu;
    kbuf bmp;
    CHECK(img::encode_bmp(synth, 200, 100, bmp), "BMP sintetico do perfil");
    int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
    int f = fs.create(dir, "perfil_teste.bmp", false, "");
    CHECK(f >= 0 && fs.write_bin(f, bmp.data, bmp.size, false) == FsError::OK, "grava imagem de teste do perfil");
    bmp.release();

    // Iniciar > usuario abre Ajustes direto na pagina Conta
    key(Key::SUPER);
    settle();
    CHECK(click_hit(s, Hit::START_USER, 0), "Iniciar mostra o botao do usuario");
    settle();
    CHECK(d.focused_window() == WIN_SETTINGS && st.page() == SettingsApp::PAGE_ACCOUNT, "usuario no Iniciar abre Ajustes > Conta");
    shot(s, "v23a_conta");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 300)), "botao Escolher foto");
    settle();
    CHECK(st.account_mode() == SettingsApp::AcctMode::PICK && st.picture_count() >= 2, "lista as imagens de /usuarios/admin e /disco");
    int ti = find_picture(st, fs, "perfil_teste.bmp");
    CHECK(ti >= 0 && find_picture(st, fs, "entardecer.png") >= 0, "lista inclui Imagens e /disco/fotos");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + ti)), "escolhe a imagem de teste");
    settle();
    int32_t cx = 0, cy = 0;
    st.crop_center(cx, cy);
    CHECK(st.account_mode() == SettingsApp::AcctMode::CROP && cx == 100 && cy == 50 && st.crop_zoom() == 100, "recorte comeca centralizado em 100%");
    // arrastar a imagem 1/4 da largura para a direita leva o recorte para a esquerda (encosta na borda)
    Rect area = d.hit_rect(Hit::APP, app_ctrl(WIN_SETTINGS, 330));
    CHECK(!area.empty(), "area de recorte arrastavel");
    int32_t mx = area.x + area.w / 2, my = area.y + area.h / 2;
    move_to(s, mx, my, 0); move_to(s, mx, my, 1);
    move_to(s, mx + area.w / 8, my, 1);
    st.crop_center(cx, cy);
    CHECK(cx >= 70 && cx <= 80, "arrastar move o recorte durante o gesto");
    move_to(s, mx + area.w / 3, my, 1); move_to(s, mx + area.w / 3, my, 0);   // passa da borda
    st.crop_center(cx, cy);
    CHECK(cx == 50 && cy == 50, "arrastar ate a borda prende o recorte dentro da imagem");
    move_to(s, mx - area.w / 4, my, 0);                       // mover sem botao nao arrasta
    st.crop_center(cx, cy);
    CHECK(cx == 50, "mover sem botao nao altera o recorte");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 320)), "botao Salvar foto");
    settle();
    CHECK(up.has_photo() && st.account_mode() == SettingsApp::AcctMode::VIEW, "foto salva e editor fechado");
    const uint32_t* ph = up.photo();
    CHECK(ph && is_red(ph[0]) && is_red(ph[128 * 256 + 128]) && is_red(ph[255 * 256 + 255]), "recorte da metade vermelha");
    int fp = fs.resolve("/disco/usuario/foto.bmp", 0);
    img::Image back;
    bool same = fp >= 0 && img::decode(reinterpret_cast<const uint8_t*>(fs.node(fp).content), static_cast<size_t>(fs.node(fp).size_bytes), back, nullptr) &&
                back.w == 256 && back.h == 256;
    for (int i = 0; same && i < 256 * 256; ++i) same = (back.px[i] & 0xFFFFFF) == (ph[i] & 0xFFFFFF);
    back.release();
    CHECK(same, "foto.bmp 256x256 identica a foto em memoria");
    // remover volta para as iniciais e apaga o arquivo
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 301)), "botao Remover");
    settle();
    CHECK(!up.has_photo() && fs.resolve("/disco/usuario/foto.bmp", 0) < 0, "remover apaga foto e arquivo");
    // setas: a seta direita leva o recorte ate a borda direita (metade azul) e para ali
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 300)), "Escolher foto (setas)");
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + find_picture(st, fs, "perfil_teste.bmp"))), "escolhe a imagem de teste de novo");
    settle();
    for (int i = 0; i < 8; ++i) click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 312));
    st.crop_center(cx, cy);
    CHECK(cx == 150 && cy == 50, "seta direita para na borda da imagem");
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 320));
    settle();
    ph = up.photo();
    CHECK(ph && is_blue(ph[0]) && is_blue(ph[128 * 256 + 128]) && is_blue(ph[255 * 256 + 255]), "recorte da metade azul");
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 301));
    settle();
    CHECK(!up.has_photo(), "foto removida de novo");
    // setas e zoom: foto real (entardecer.png), zoom 150% e um passo para a direita
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 300)), "Escolher foto de novo");
    settle();
    int ei = find_picture(st, fs, "entardecer.png");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + ei)), "escolhe entardecer.png");
    settle();
    int32_t c0x = 0, c0y = 0;
    st.crop_center(c0x, c0y);
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 316));
    settle();
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 316));
    settle();
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 312));
    settle();
    st.crop_center(cx, cy);
    CHECK(st.crop_zoom() == 150 && cx > c0x && cy == c0y, "zoom + e seta direita ajustam o recorte");
    shot(s, "v23b_conta_recorte");
    uint32_t ver = up.version;
    click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 320));
    settle();
    CHECK(up.has_photo() && up.version != ver, "foto real salva (versao nova invalida caches)");
    shot(s, "v23c_conta_com_foto");
    // "reinicio": descarta a foto da memoria e le de /disco/usuario/foto.bmp
    static uint32_t keep[256 * 256];
    for (int i = 0; up.has_photo() && i < 256 * 256; ++i) keep[i] = up.photo()[i];
    up.clear_photo();
    CHECK(up.load(fs), "foto recarregada do arquivo");
    bool eq = up.has_photo();
    for (int i = 0; eq && i < 256 * 256; ++i) eq = (up.photo()[i] & 0xFFFFFF) == (keep[i] & 0xFFFFFF);
    CHECK(eq, "foto recarregada igual a salva (BMP sem perdas)");
    // o avatar do Iniciar mostra a foto (pixel central = centro do circulo)
    close_all();
    key(Key::SUPER);
    settle();
    Rect sa = d.start_avatar_rect();
    const uint32_t* c = up.circle(sa.w);
    uint32_t on_screen = kernel_compositor().pixel(sa.x + sa.w / 2, sa.y + sa.w / 2) & 0xFFFFFF;
    CHECK(!sa.empty() && c && on_screen == (c[(sa.w / 2) * sa.w + sa.w / 2] & 0xFFFFFF), "Iniciar desenha a foto de perfil");
    CHECK(c && (c[0] >> 24) < 40 && (c[(sa.w / 2) * sa.w + sa.w / 2] >> 24) == 255, "avatar redondo: canto transparente, centro opaco");
    key(Key::ESC);
    settle();
}

#include "lume_tests.hpp"
#include "jpeg_tests.hpp"
#include "gif_tests.hpp"
#include "apps_tests.hpp"
#include "media_tests.hpp"
#include "fuzz_tests.hpp"
#include "kthread_tests.hpp"
#include "xhci_tests.hpp"
#include "simd_tests.hpp"
#include "v111_tests.hpp"
#include "v112_tests.hpp"
#include "v113_tests.hpp"
#include "a11y_tests.hpp"   // v4.5: 100% teclado, arvore a11y, escala, preferencias, toast, Wi-Fi/BT
#include "telephony_tests.hpp"
#include "contacts_tests.hpp"
#include "clima_tests.hpp"
#include "apps26_tests.hpp"
#include "imaging26_tests.hpp"
#include "installer26_tests.hpp"

// Leitor por caminho absoluto/relativo ao repositorio (fixtures versionadas em tests/fixtures).
static bool ler_repo(const char* p, kbuf& out) {
    int fd = open(p, 0);
    if (fd < 0) return false;
    out.clear(); char t[65536]; long n;
    while ((n = read(fd, t, sizeof(t))) > 0) out.append(t, static_cast<size_t>(n));
    close(fd); return true;
}

int showcase(Sim& s) {
    boot_sim(s);
    DesktopEnvironment& d = kernel_desktop();
    OmniFS& fs = kernel_fs();
    run_ms(1700);
    shot(s, "v01_inicializacao");
    run_ms(900);
    CHECK(d.screen() == SystemScreen::LOCK_SCREEN, "vitrine: tela de bloqueio");
    shot(s, "v02_bloqueio");
    key(Key::ENTER);
    settle();
    CHECK(d.screen() == SystemScreen::DESKTOP, "vitrine: desbloqueio");
    shot(s, "v03_area_de_trabalho");

    // Menu Iniciar (tecla Windows) e busca dentro dele
    key(Key::SUPER);
    settle();
    CHECK(d.popup() == Popup::START, "tecla Win abre o Iniciar");
    shot(s, "v04_menu_iniciar");
    type("calc");
    settle();
    shot(s, "v05_iniciar_busca");
    key(Key::ESC);

    // Busca universal com calculo instantaneo
    chord(' ', Mod::CTRL);
    CHECK(d.popup() == Popup::SPOTLIGHT, "Ctrl+Espaco abre a busca");
    type("2+3*4");
    settle();
    shot(s, "v06_busca_universal");
    key(Key::ENTER);
    settle();
    CHECK(d.focused_window() == WIN_CALC && kstd::streq(d.calc().display(), "14"), "busca: 2+3*4 = 14 abre a Calculadora");

    // Central de Controle e calendario/notificacoes
    key(Key::F9);
    settle();
    CHECK(d.popup() == Popup::CONTROL, "F9 abre a Central de Controle");
    shot(s, "v07_central_de_controle");
    key(Key::ESC);
    d.open_popup_for_test(Popup::CALENDAR);
    settle();
    shot(s, "v08_calendario_e_notificacoes");
    key(Key::ESC);
    settle();

    // Menus da barra superior
    CHECK(click_hit(s, Hit::MENUBAR_LOGO, 0) && d.popup() == Popup::LOGO_MENU, "menu do sistema (logo)");
    settle();
    shot(s, "v09_menu_do_sistema");
    key(Key::ESC);
    settle();
    CHECK(click_hit(s, Hit::MENUBAR_MENU, 0) && d.popup() == Popup::APP_MENU, "menu Arquivo da barra global");
    settle();
    shot(s, "v10_menu_arquivo");
    key(Key::ESC);

    // Calculadora com historico
    d.focus_for_test(WIN_CALC);
    type("1234,5*2");
    key(Key::ENTER);
    type("/3");
    settle();
    CHECK(kstd::streq(d.calc().display(), "823"), "calculadora: 1234,5*2/3 = 823");
    shot(s, "v11_calculadora");
    chord('w', Mod::CTRL);

    // Arquivos: lista, grade e menu de contexto
    key(Key::F2);
    settle();
    shot(s, "v12_arquivos_lista");
    int fotos = fs.resolve("/disco/fotos", 0);
    CHECK(fotos >= 0, "fixtures de imagens presentes");
    d.open_node(fotos);
    key(Key::F2);
    type("v");
    settle();
    shot(s, "v13_arquivos_grade");
    type("v");
    key(Key::HOME);
    settle();
    {
        int first = -1;
        kvec<int> kids; fs.children_of(fotos, kids);
        if (kids.size) first = kids[0];
        kids.release();
        Rect rr = d.hit_rect(Hit::EXP_ROW, first);
        if (!rr.empty()) click_at(s, rr.x + rr.w / 3, rr.y + rr.h / 2, 2);
        settle();
        CHECK(d.popup() == Popup::CONTEXT, "clique direito abre o menu de contexto");
        shot(s, "v14_menu_de_contexto");
        key(Key::ESC);
    }
    close_all();

    // Imagens: PNG RGB, Adam7 identico ao nao entrelacado, alfa
    int png = fs.resolve("/disco/fotos/entardecer.png", 0);
    int a7 = fs.resolve("/disco/fotos/entardecer_adam7.png", 0);
    d.open_node(png);
    settle();
    CHECK(d.focused_window() == WIN_IMAGES && d.images().image().w == 640 && d.images().image().h == 400, "Imagens abre PNG 640x400");
    shot(s, "v15_imagens");
    {
        img::Image i1, i2;
        const char* e1 = nullptr; const char* e2 = nullptr;
        bool ok1 = img::decode(reinterpret_cast<const uint8_t*>(fs.node(png).content), fs.node(png).size_bytes, i1, &e1);
        bool ok2 = img::decode(reinterpret_cast<const uint8_t*>(fs.node(a7).content), fs.node(a7).size_bytes, i2, &e2);
        CHECK(ok1 && ok2 && i1.w == i2.w && i1.h == i2.h && !memcmp(i1.px, i2.px, static_cast<size_t>(i1.w) * i1.h * 4), "PNG Adam7 decodifica igual ao nao entrelacado");
        i1.release(); i2.release();
        static constexpr const char* OTHERS[] = {"/disco/fotos/paleta_4bits.png", "/disco/fotos/cinza_16bits.png", "/disco/fotos/degrade.bmp", "/disco/fotos/xadrez.ppm", "/disco/fotos/teste.qoi"};
        int okn = 0;
        for (const char* path : OTHERS) {
            int n = fs.resolve(path, 0);
            img::Image im;
            if (n >= 0 && img::decode(reinterpret_cast<const uint8_t*>(fs.node(n).content), fs.node(n).size_bytes, im, nullptr) && im.w > 0) ++okn;
            im.release();
        }
        CHECK(okn == 5, "PNG paleta 4 bits, cinza 16 bits, BMP, PPM e QOI decodificados");
    }
    d.open_node(fs.resolve("/disco/fotos/circulos_transparentes.png", 0));
    settle();
    CHECK(d.images().image().has_alpha && (d.images().image().px[0] >> 24) == 0, "PNG RGBA: canto transparente");
    shot(s, "v16_imagens_transparencia");
    // GIF animado (gravado pelo ffmpeg): troca de quadro no tempo de cada um, pausa e retoma
    d.open_node(fs.resolve("/disco/fotos/fractal_animado.gif", 0));
    settle();
    CHECK(d.focused_window() == WIN_IMAGES && d.images().animated() && d.images().frame_count() == 16 && d.images().playing() && d.images().image().w == 200,
          "Imagens toca GIF animado (16 quadros, 200x150)");
    {
        int f0 = d.images().frame_index();
        for (int i = 0; i < 100 && d.images().frame_index() == f0; ++i) run_ms(20);
        int f1 = d.images().frame_index();
        CHECK(f1 != f0, "GIF animado avanca de quadro com o tempo (80 ms por quadro)");
        shot(s, "v16b_imagens_gif_animado");
        type("p");
        int f2 = d.images().frame_index();
        run_ms(300);
        CHECK(!d.images().playing() && d.images().frame_index() == f2, "P pausa a animacao no quadro atual");
        type("p");
        for (int i = 0; i < 100 && d.images().frame_index() == f2; ++i) run_ms(20);
        CHECK(d.images().playing() && d.images().frame_index() != f2, "P retoma a animacao");
    }
    d.open_node(fs.resolve("/disco/fotos/circulos.gif", 0));
    settle();
    CHECK(!d.images().animated() && d.images().image().w == 96 && d.images().image().has_alpha && (d.images().image().px[0] >> 24) == 0 && kstd::streq(d.images().image().format, "GIF"),
          "GIF estatico com transparencia (fundo xadrez)");
    close_all();

    // Navegador: site local, link relativo e voltar
    d.open_node(fs.resolve("/disco/site/index.html", 0));
    settle();
    CHECK(d.focused_window() == WIN_BROWSER && kstd::streq(d.browser().title(), "Site de exemplo do GiraOS"), "Navegador abre HTML local com titulo");
    shot(s, "v17_navegador_site_local");
    key(Key::END);
    settle();
    int sobre = -1;
    for (int i = 0; i < d.browser().link_count(); ++i) if (kstd::streq(d.browser().link(i), "sobre.html")) sobre = i;
    CHECK(sobre >= 0 && click_hit(s, Hit::APP, app_ctrl(WIN_BROWSER, 1000 + sobre)) && kstd::streq(d.browser().title(), "Sobre"), "clique em link relativo navega");
    key(Key::BACKSPACE);
    settle();
    CHECK(kstd::streq(d.browser().title(), "Site de exemplo do GiraOS"), "Backspace volta no historico");
    d.browser().navigate("gira://inicio", true);
    // v1.2: paginas http:// pela pilha de rede do kernel (roteador virtual do simulador)
    d.browser().navigate("http://servidor.giraos.test/", true);
    for (int i = 0; i < 100 && d.browser().loading(); ++i) run_ms(10);
    CHECK(!d.browser().loading() && kstd::streq(d.browser().title(), "Servidor de teste do GiraOS") && d.browser().http_status() == 200,
          "Navegador abre pagina http:// (DNS + TCP + HTTP pelo kernel)");
    run_ms(60);
    shot(s, "v18b_navegador_http");
    int lsobre = -1, lp2 = -1;
    for (int i = 0; i < d.browser().link_count(); ++i) { if (kstd::streq(d.browser().link(i), "/sobre")) lsobre = i; if (kstd::streq(d.browser().link(i), "pagina2.html")) lp2 = i; }
    CHECK(lsobre >= 0 && lp2 >= 0, "links da pagina http:// extraidos");
    d.browser().click(1000 + lp2, 0, 0);
    for (int i = 0; i < 100 && d.browser().loading(); ++i) run_ms(10);
    CHECK(kstd::streq(d.browser().url(), "http://servidor.giraos.test/pagina2.html") && has_c(d.browser().title(), "gina 2"), "link relativo em pagina http:// resolvido no mesmo servidor");
    d.browser().navigate("http://servidor.giraos.test/redir", true);
    for (int i = 0; i < 100 && d.browser().loading(); ++i) run_ms(10);
    CHECK(kstd::streq(d.browser().url(), "http://servidor.giraos.test/sobre") && kstd::streq(d.browser().title(), "Sobre o servidor"), "redirecionamento atualiza a barra de enderecos");
    // https:// de verdade: TLS 1.3 com o servidor Python/OpenSSL; a raiz de teste vem de /disco/certificados
    d.browser().navigate("https://servidor.giraos.test/", true);
    for (int i = 0; i < 500 && d.browser().loading(); ++i) run_ms(10);
    CHECK(!d.browser().loading() && kstd::streq(d.browser().title(), "Servidor seguro de teste") && d.browser().secure(),
          "Navegador abre https:// (TLS 1.3, cadeia validada ate raiz importada)");
    run_ms(60);
    shot(s, "v18c_navegador_https");
    host_vnet().dev.router.tls_port = tls_port("expirado");
    d.browser().navigate("https://servidor.giraos.test/", true);
    for (int i = 0; i < 500 && d.browser().loading(); ++i) run_ms(10);
    CHECK(has_c(d.browser().title(), "Conex") && has_c(d.browser().title(), "segura falhou") && !d.browser().secure(), "certificado expirado: pagina de erro, nada carregado");
    host_vnet().dev.router.tls_port = tls_port("ec");
    d.browser().type_address("giraos sistema operacional");
    CHECK(kstd::starts_with(d.browser().url(), "https://www.google.com/search?q=giraos+sistema+operacional"), "texto na barra de enderecos busca no Google (padrao)");
    for (int i = 0; i < 300 && d.browser().loading(); ++i) run_ms(10);
    d.browser().navigate("gira://buscador/duckduckgo", true);
    d.browser().type_address("c++ 20");
    CHECK(d.browser().search_engine() == 1 && kstd::starts_with(d.browser().url(), "https://html.duckduckgo.com/html/?q=c%2B%2B+20"), "mecanismo de busca trocado para DuckDuckGo (consulta codificada)");
    for (int i = 0; i < 300 && d.browser().loading(); ++i) run_ms(10);
    d.browser().navigate("gira://buscador/google", true);
    CHECK(d.browser().search_engine() == 0, "volta ao Google");
    // Regressao v1.2 (achada abrindo https://example.com no QEMU): depois de uma
    // quebra de linha, as palavras seguintes voltavam para a margem e eram
    // desenhadas por cima da palavra que quebrou. Mesmo HTML do site real.
    {
        int tmpd = kernel_fs().mkdirs(0, "/tmp");
        kernel_fs().create(tmpd, "exemplo.html", false,
            "<!doctype html><html lang=en><head><meta charset=utf-8><title>Example Domain</title><style>body{font:16px/1.6 system-ui}</style></head>"
            "<body><p>This domain is for use in documentation examples without needing permission. This is not a service; avoid relying on it "
            "for testing and monitoring purposes. Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore "
            "et dolore magna aliqua; ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat.</p>"
            "<pre>  recuo   preservado</pre><script src=/s.js></script></body></html>");
        d.browser().navigate("file:///tmp/exemplo.html", true);   // file:// = arquivo local mesmo vindo de uma pagina da web
        run_ms(80);
        const BrowserApp::WordBox* bx = nullptr;
        int nb = d.browser().word_boxes(bx);
        int lines = 0, overlaps = 0;
        for (int i = 1; i < nb; ++i) {
            if (bx[i].y != bx[i - 1].y) { ++lines; continue; }
            if (bx[i].x < bx[i - 1].x + bx[i - 1].w) ++overlaps;
        }
        CHECK(nb > 40 && lines >= 2 && overlaps == 0, "Navegador: texto com quebra de linha sem palavras sobrepostas (HTML do example.com)");
        bool wrapped_left = true;                                   // a primeira palavra de cada linha comeca na margem
        for (int i = 1; i < nb; ++i) if (bx[i].y != bx[i - 1].y && bx[i].x != bx[0].x && bx[i].y < bx[nb - 1].y) wrapped_left = false;
        CHECK(wrapped_left, "Navegador: linha quebrada comeca na margem (sem espaco inicial)");
    }
    // abas
    BrowserApp& br = d.browser();
    auto wait_tabs = [&]() { for (int i = 0; i < 500; ++i) { bool any = false; for (int k = 0; k < BrowserApp::MAX_TABS; ++k) any |= br.tab_loading(k); if (!any) break; run_ms(10); } };
    br.navigate("http://servidor.giraos.test/", true);
    wait_tabs();
    CHECK(br.new_tab("http://servidor.giraos.test/sobre") && br.tab_count() == 2 && br.active_tab() == 1, "nova aba aberta e ativa");
    wait_tabs();
    CHECK(kstd::streq(br.title(), "Sobre o servidor"), "nova aba carrega a propria pagina");
    uint64_t reqs = host_vnet().dev.router.c.http_requests;
    br.switch_tab(0);
    CHECK(br.active_tab() == 0 && kstd::streq(br.title(), "Servidor de teste do GiraOS") && kstd::streq(br.url(), "http://servidor.giraos.test/") &&
          host_vnet().dev.router.c.http_requests == reqs, "trocar de aba mostra a pagina guardada, sem baixar de novo");
    br.new_tab("http://servidor.giraos.test/pagina2.html");
    br.switch_tab(0);                                            // a aba 2 continua carregando em segundo plano
    wait_tabs();
    CHECK(br.active_tab() == 0 && kstd::streq(br.title(), "Servidor de teste do GiraOS") && has_c(br.tab_title(2), "gina 2"), "aba em segundo plano termina de carregar sozinha");
    br.switch_tab(2);
    CHECK(has_c(br.title(), "gina 2") && kstd::streq(br.url(), "http://servidor.giraos.test/pagina2.html"), "aba carregada em segundo plano exibida ao trocar");
    br.navigate("http://servidor.giraos.test/sobre", true);
    wait_tabs();
    br.go_back_public();
    wait_tabs();
    CHECK(kstd::streq(br.url(), "http://servidor.giraos.test/pagina2.html") && has_c(br.title(), "gina 2"), "voltar usa o historico da propria aba");
    br.switch_tab(1);
    br.toggle_favorite();
    CHECK(br.favorite_count() == 1 && br.is_favorite() && kstd::streq(br.favorite_url(0), "http://servidor.giraos.test/sobre"), "Ctrl+D/estrela adiciona favorito");
    int favf = kernel_fs().resolve("/disco/navegador/favoritos.txt", 0);
    CHECK(favf >= 0 && has_c(kernel_fs().node(favf).content, "Geral\tSobre o servidor\thttp://servidor.giraos.test/sobre"), "favorito gravado em /disco/navegador/favoritos.txt");
    run_ms(60);
    shot(s, "v18d_navegador_abas_favorito");
    br.switch_tab(0);
    br.toggle_favorite();
    br.navigate("gira://favoritos/pasta/1/2", true);
    CHECK(br.favorite_count() == 2 && kstd::streq(br.favorite_folder(1), "Estudos") && kstd::streq(br.title(), "Favoritos"), "favorito movido para a pasta Estudos");
    br.navigate("gira://favoritos/subir/1", true);
    CHECK(kstd::streq(br.favorite_url(0), "http://servidor.giraos.test/"), "favorito reordenado");
    bool link_ok = false;
    for (int i = 0; i < br.link_count(); ++i) if (kstd::streq(br.link(i), "http://servidor.giraos.test/sobre")) link_ok = true;
    CHECK(link_ok, "pagina de favoritos lista os enderecos como links");
    run_ms(60);
    shot(s, "v18e_navegador_favoritos");
    kernel_fs().write(favf, "Lazer\tUm\thttp://um.test/\nTrabalho\tDois\thttp://dois.test/\nlinha quebrada sem tabs\n", false);
    br.reload_user_data();
    CHECK(br.favorite_count() == 2 && kstd::streq(br.favorite_folder(0), "Lazer") && kstd::streq(br.favorite_url(1), "http://dois.test/"), "favoritos relidos do arquivo (linha invalida ignorada)");
    br.navigate("gira://favoritos/remover/0", true);
    CHECK(br.favorite_count() == 1, "favorito removido");
    CHECK(br.history_count() >= 3, "historico registra as paginas visitadas");
    br.navigate("gira://historico", true);
    bool hist_link = false;
    for (int i = 0; i < br.link_count(); ++i) if (kstd::streq(br.link(i), "http://servidor.giraos.test/pagina2.html")) hist_link = true;
    CHECK(kstd::streq(br.title(), "Hist\xc3\xb3rico") && hist_link && kernel_fs().resolve("/disco/navegador/historico.txt", 0) >= 0, "pagina de historico com links e arquivo gravado");
    run_ms(60);
    shot(s, "v18f_navegador_historico");
    br.navigate("gira://historico/limpar", true);
    CHECK(br.history_count() == 0, "limpar historico");
    host_push(make_key(Key::CHAR, Mod::CTRL, 'w'));
    run_ms(30);
    CHECK(br.tab_count() == 2 && d.focused_window() == WIN_BROWSER, "Ctrl+W fecha a aba (a janela continua)");
    while (br.tab_count() > 1) br.close_tab(br.active_tab());
    d.browser().navigate("http://naoexiste.giraos.test/", true);
    for (int i = 0; i < 100 && d.browser().loading(); ++i) run_ms(10);
    CHECK(has_c(d.browser().title(), "Servidor n"), "dominio inexistente: pagina de erro");
    d.browser().type_address("servidor.giraos.test/sobre");
    for (int i = 0; i < 100 && d.browser().loading(); ++i) run_ms(10);
    // O Navegador usa https:// por padrao desde a v2.6/HTTPS (ui/apps/app_browser.hpp:
    // submit_address poe "https://" salvo "localhost"); o teste fixava "http://",
    // que era o padrao da v2.2. A intencao do CHECK e "endereco sem esquema recebe
    // um esquema" — o esquema agora e https.
    CHECK(kstd::streq(d.browser().url(), "https://servidor.giraos.test/sobre"), "endereco digitado sem esquema recebe https:// (padrao do Navegador)");
    d.browser().navigate("gira://inicio", true);
    settle();
    shot(s, "v18_navegador_inicio");
    close_all();

    // Notas: digitar, salvar
    d.focus_for_test(WIN_NOTES);
    settle();
    type("Lista de tarefas do GiraOS 1.0");
    key(Key::ENTER); key(Key::ENTER);
    type("- Terminar a pilha de rede (virtio-net, TCP/IP).");
    key(Key::ENTER);
    type("- Testar no Raspberry Pi 4 com firmware UEFI.");
    key(Key::ENTER);
    type("- Acentuação: ação, coração, informação, você.");
    chord('s', Mod::CTRL);
    settle();
    int nota = fs.resolve("/usuarios/admin/Documentos/nota_1.txt", 0);
    CHECK(nota >= 0 && kstd::starts_with(fs.node(nota).content, "Lista de tarefas"), "Notas salva em Documentos/nota_1.txt");
    shot(s, "v19_notas");
    close_all();

    // Configuracoes
    d.focus_for_test(WIN_SETTINGS);
    d.settings_app().go_page(0);
    settle();
    shot(s, "v20_config_personalizacao");
    d.settings_app().go_page(1);
    settle();
    shot(s, "v21_config_sistema");
    d.settings_app().go_page(3);
    settle();
    shot(s, "v22_config_rede");
    d.settings_app().go_page(5);
    settle();
    shot(s, "v23_config_data_hora");
    d.settings_app().click(203, 0, 0);   // destaque violeta
    settle();
    CHECK(d.theme().accent.r == Accents::LIST[3].r && d.theme().accent.b == Accents::LIST[3].b, "Configuracoes troca a cor de destaque");
    close_all();
    test_profile_photo(s);

    // Calendario
    d.focus_for_test(WIN_CALENDAR);
    settle();
    shot(s, "v24_calendario");
    close_all();

    // Desenho
    d.focus_for_test(WIN_PAINT);
    settle();
    PaintApp& pa = d.paint();
    static constexpr uint32_t COLS[5] = {0xFF0A84FFu, 0xFFFF3B30u, 0xFF34C759u, 0xFFFF9500u, 0xFFAF52DEu};
    for (int k = 0; k < 5; ++k) {
        pa.set_color(COLS[k]);
        float py = 0;
        for (int x = 40; x < 1160; x += 8) {
            float s0, c0;
            gfont::sincos_deg(static_cast<float>(x) * 0.6f + k * 40.0f, s0, c0);
            float y = 140 + k * 110 + s0 * 60;
            if (x > 40) pa.stroke_canvas(x - 8, static_cast<int32_t>(py), x, static_cast<int32_t>(y));
            py = y;
        }
    }
    settle();
    CHECK(pa.ready() && pa.pixel(5, 5) == 0xFFFFFFFFu, "Desenho: tela branca inicial");
    shot(s, "v25_desenho");
    chord('s', Mod::CTRL);
    settle();
    CHECK(fs.resolve("/usuarios/admin/Imagens/desenho_1.bmp", 0) >= 0, "Desenho salva BMP em Imagens");
    close_all();

    // Jogos
    d.focus_for_test(WIN_GAME);
    run_ms(1200);
    key(Key::DOWN);
    run_ms(600);
    CHECK(!d.game().game_over() || d.game().length() >= 4, "Serpente em movimento");
    shot(s, "v26_jogo_serpente");
    key(Key::TAB);
    d.game().click(0, 0, 0);
    d.game().click(5, 0, 0);
    run_ms(100);
    shot(s, "v27_jogo_memoria");
    close_all();

    // Sobre
    d.focus_for_test(WIN_ABOUT);
    settle();
    shot(s, "v28_sobre");
    close_all();

    // Monitor do Sistema (abas)
    key(Key::F3);
    run_ms(1100);
    shot(s, "v29_monitor_processos");
    type("2");
    run_ms(60);
    shot(s, "v30_monitor_desempenho");
    type("3");
    run_ms(60);
    shot(s, "v31_monitor_sistema");
    close_all();

    // Terminal, IDE e Musica
    key(Key::F4);
    cmd("sys");
    settle();
    shot(s, "v32_terminal");
    cmd("ide /disco/repos/c_app");
    settle();
    shot(s, "v33_ide");
    close_all();
    key(Key::F4);
    cmd("tocar /disco/musicas");
    key(Key::F7);
    run_ms(700);
    shot(s, "v34_musica");
    // Musica: abas, equalizador e modos
    {
        MusicApp& m = d.music();
        CHECK(m.player() && m.player()->queue().size >= 5, "musica: fila carregada de /disco/musicas");
        m.set_tab(MusicApp::EQ);
        m.player()->set_eq(0, 6); m.player()->set_eq(2, 4);
        settle();
        shot(s, "v54_musica_equalizador");
        m.set_tab(MusicApp::VISUAL);
        run_ms(400);
        shot(s, "v55_musica_visualizador");
        m.player()->set_eq(0, 0); m.player()->set_eq(2, 0);
        m.set_tab(MusicApp::QUEUE);
    }
    // Forma 3D: cena padrao, modos de sombreamento, render final e exportacao OBJ
    close_all();
    d.focus_for_test(WIN_FORMA);
    settle();
    {
        FormaApp& f = d.forma();
        CHECK(f.object_count() == 4, "forma 3d: cena padrao com 4 objetos");
        CHECK(f.triangles() > 1000, "forma 3d: viewport rasterizou a cena");
        shot(s, "v50_forma3d_solido");
        f.set_shading(FormaApp::WIRE);
        settle();
        shot(s, "v51_forma3d_arame");
        f.set_shading(FormaApp::RENDER);
        settle();
        shot(s, "v52_forma3d_render");
        CHECK(f.render_final(), "forma 3d: render final 2x2 + BMP");
        settle();
        shot(s, "v53_forma3d_render_final");
        char path[96];
        CHECK(f.export_obj(path, sizeof(path)), "forma 3d: exporta OBJ");
        int on = fs.resolve(path, OmniFS::ROOT);
        CHECK(on >= 0 && fs.node(on).size_bytes > 1000 && kstd::starts_with(fs.node(on).content, "# Forma 3D"), "forma 3d: arquivo OBJ valido no VFS");
        // v1.4: textura procedural (marmore), escultura/deformacao (torcer) e animacao turntable
        f.set_shading(FormaApp::SOLID);
        f.select(0);
        f.set_texture(forma::TEX_MARBLE);
        f.set_deform(forma::DEF_TWIST);
        f.set_animate(true);
        run_ms(160);
        CHECK(f.animating(), "forma 3d v1.4: animacao turntable ativa");
        f.set_animate(false);
        settle();
        shot(s, "v80_forma3d_textura_escultura");
        f.set_texture(forma::TEX_SOLID);
        f.set_deform(forma::DEF_NONE);
    }
    // Revela: edicao multifaixa, transicoes, audio, cor, pelicula, escopos e exportacao MP4
    close_all();
    d.focus_for_test(WIN_REVELA);
    settle();
    {
        RevelaApp& r = d.revela();
        CHECK(r.clips_on(revela::V1) == 4 && r.clips_on(revela::A1) == 1, "revela: projeto padrao (V1: 2 MP4 H.264, GVQ, foto; A1: trilha FLAC)");
        CHECK(r.total_frames() == 72 + 72 + 48 + 72, "revela: duracao do projeto padrao (11 s a 24 qps)");
        const revela::Clip* c0 = r.clip(r.nth_on(revela::V1, 0));
        const media::Source* s0 = c0 ? r.source(c0->src) : nullptr;
        CHECK(s0 && s0->kind == media::Kind::MP4 && s0->w == 320 && s0->h == 180 && s0->has_audio, "revela: MP4 H.264 com audio MP3 aberto pela camada de midia");
        r.seek(20);
        r.set_page(RevelaApp::P_CLIP);
        settle();
        shot(s, "v56_revela_edicao");
        uint32_t lum_film = r.luma_mean();
        r.film().amount = 0;
        settle();
        uint32_t lum_plain = r.luma_mean();
        CHECK(lum_film != lum_plain, "revela: pelicula altera a imagem");
        r.film().amount = 1;
        // dissolver no corte 72 (entardecer claro -> cidade escura): o quadro do meio fica entre os dois
        const int32_t QW = 160, QH = 90;
        uint32_t* q = static_cast<uint32_t*>(kmalloc(QW * QH * 4));
        auto mean_luma = [&](int32_t t) {
            r.render_frame(t, QW, QH, q, true, false);
            uint64_t acc = 0;
            for (int i = 0; i < QW * QH; ++i) { uint32_t p = q[i]; acc += (54 * ((p >> 16) & 255) + 183 * ((p >> 8) & 255) + 19 * (p & 255)) >> 8; }
            return static_cast<int>(acc / (QW * QH));
        };
        int la = mean_luma(60), lm = mean_luma(72), lb = mean_luma(84);
        printf("  revela: luma media antes/no meio/depois do dissolver: %d / %d / %d\n", la, lm, lb);
        CHECK(lm < la && lm > lb, "revela: dissolver mistura os dois clipes no corte");
        // dividir no cursor: o quadro mostrado nao muda e a V1 ganha um clipe
        uint32_t* before = static_cast<uint32_t*>(kmalloc(QW * QH * 4));
        r.render_frame(40, QW, QH, before, true, false);
        r.select(r.nth_on(revela::V1, 0));
        r.seek(30);
        bool split = r.split_at_playhead();
        r.render_frame(40, QW, QH, q, true, false);
        CHECK(split && r.clips_on(revela::V1) == 5 && memcmp(before, q, QW * QH * 4) == 0, "revela: dividir no cursor (S) mantem a imagem e cria 2 clipes");
        // excluir a segunda metade: a V1 fecha o buraco
        int32_t tot = r.total_frames();
        bool del = r.delete_selected(true);
        CHECK(del && r.clips_on(revela::V1) == 4 && r.total_frames() == tot - 42, "revela: excluir fecha o buraco na V1 (edicao magnetica)");
        CHECK(r.undo() && r.clips_on(revela::V1) == 5 && r.total_frames() == tot, "revela: desfazer (Ctrl+Z) traz o clipe de volta");
        CHECK(r.redo() && r.clips_on(revela::V1) == 4, "revela: refazer (Ctrl+Y)");
        r.undo();
        r.undo();
        CHECK(r.clips_on(revela::V1) == 4 && r.total_frames() == 264, "revela: desfazer ate o estado inicial");
        // aparar o inicio do segundo clipe: entra mais tarde na fonte
        int c1 = r.nth_on(revela::V1, 1);
        r.select(c1);
        int32_t in0 = r.clip(c1)->in;
        bool trimmed = r.trim_selected(12, 0);
        CHECK(trimmed && r.clip(c1)->in == in0 + 12 && r.clip(c1)->len == 60, "revela: aparar o inicio avanca o ponto de entrada na fonte");
        // reorganizar: o clipe da foto troca de lugar com o anterior
        int photo = r.nth_on(revela::V1, 3);
        r.select(photo);
        CHECK(r.nudge_selected(-1) && r.nth_on(revela::V1, 2) == photo, "revela: reorganizar clipes (mover para a esquerda)");
        // imagem sobre imagem: a foto vai para a V2
        CHECK(r.set_track(revela::V2) && r.clips_on(revela::V2) == 1 && r.clips_on(revela::V1) == 3, "revela: mover clipe para a V2 (imagem sobre imagem)");
        int v2 = r.nth_on(revela::V2, 0);
        r.seek(r.clip(v2)->start + 30);
        r.set_page(RevelaApp::P_CLIP);
        settle();
        shot(s, "v57_revela_imagem_sobre_imagem");
        // audio: mistura com volume e silenciar
        int16_t* pcm = static_cast<int16_t*>(kmalloc(48000 * 4));
        auto rms = [&](int64_t from) {
            r.mix_audio(from, 48000, pcm);
            double a = 0;
            for (int i = 0; i < 96000; ++i) a += static_cast<double>(pcm[i]) * pcm[i];
            return kmath::sqrt(a / 96000);
        };
        double with = rms(48000);
        int a1 = r.nth_on(revela::A1, 0);
        r.select(a1);
        CHECK(r.set_track(revela::A2) && r.clips_on(revela::A2) == 1, "revela: clipe de audio troca de faixa (A1 -> A2)");
        double moved = rms(48000);
        printf("  revela: RMS da mistura (1 s a 2 s): %.0f, apos mover a trilha: %.0f\n", with, moved);
        CHECK(with > 300 && moved > 300, "revela: mistura audio dos videos + trilha (48 kHz estereo)");
        // transicao e cor no clipe 0, telas de cor e pelicula
        r.select(r.nth_on(revela::V1, 1));
        CHECK(r.set_transition(revela::TR_WIPE, 18), "revela: transicao cortina de 0,75 s");
        r.select(r.nth_on(revela::V1, 0));
        r.set_page(RevelaApp::P_COLOR);
        r.set_scope(RevelaApp::S_VECTOR);
        if (revela::Grade* gr = r.grade()) { gr->gain[0] = 0.06f; gr->sat = 1.2f; }
        r.seek(20);
        settle();
        shot(s, "v58_revela_cor");
        r.set_compare(true);
        r.film().stock = 2;
        r.set_page(RevelaApp::P_FILM);
        r.set_scope(RevelaApp::S_HIST);
        settle();
        shot(s, "v59_revela_pelicula_antes_depois");
        r.set_compare(false);
        r.film().stock = 1;
        // projeto em texto: salva e reabre igual
        char proj[128];
        int nclips = r.clips();
        int32_t tf = r.total_frames();
        bool saved = r.save_project(proj, sizeof(proj));
        int pn = fs.resolve(proj, OmniFS::ROOT);
        bool loaded = saved && pn >= 0 && r.load_project(pn);
        CHECK(loaded && r.clips() == nclips && r.total_frames() == tf, "revela: projeto .revela salvo e reaberto (mesmos clipes e duracao)");
        // exportacao MP4 (H.264 + FLAC) em 360p
        r.set_page(RevelaApp::P_EXPORT);
        r.set_export(RevelaApp::F_MP4, 0, 1);
        settle();
        shot(s, "v59b_revela_exportar");
        bool started = r.start_export();
        for (int i = 0; i < 4000 && r.exporting(); ++i) r.step_export(6);
        int en = fs.resolve(r.last_output(), OmniFS::ROOT);
        bool mp4_ok = false;
        int vframes = 0, aframes = 0;
        if (started && en >= 0) {
            const OmniNode& n = fs.node(en);
            write_host("build/vitrine/revela_exportado.mp4", n.content, static_cast<size_t>(n.size_bytes));
            mp4::Demuxer m;
            if (m.open(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes)) && m.video() >= 0 && m.audio() >= 0) {
                mp4::Track& vt = m.tracks[m.video()];
                mp4::Track& at = m.tracks[m.audio()];
                h264::Decoder* dec = static_cast<h264::Decoder*>(kmalloc(sizeof(h264::Decoder)));
                new (dec) h264::Decoder();
                // quadros decodificados pelo GiraOS: o verificador compara com o ffmpeg
                int yfd = open("build/vitrine/revela_exportado.yuv", 0x241, 0644);
                if (dec->set_avcc(vt.cfg, vt.cfg_len))
                    for (uint32_t k = 0; k < vt.n; ++k) {
                        uint32_t len;
                        const uint8_t* sm = m.sample(vt, k, len);
                        if (!sm || !dec->decode_sample(sm, len)) continue;
                        ++vframes;
                        const h264::Picture& pp = dec->output();
                        for (int pl = 0; pl < 3 && yfd >= 0; ++pl) {
                            int w = pl ? 320 : 640, h = pl ? 180 : 360, S = pl ? pp.w / 2 : pp.w;
                            const uint8_t* src = pl == 0 ? pp.y : pl == 1 ? pp.u : pp.v;
                            for (int y = 0; y < h; ++y) write(yfd, src + static_cast<size_t>(y) * static_cast<size_t>(S), static_cast<size_t>(w));
                        }
                    }
                if (yfd >= 0) close(yfd);
                dec->~Decoder();
                kfree(dec);
                aframes = static_cast<int>(at.n);
                mp4_ok = vt.width == 640 && vt.height == 360 && vframes == r.total_frames() && at.codec == mp4::Codec::FLAC && at.rate == 48000 && vt.fps_milli() == 24000;
            }
            m.release();
        }
        printf("  revela: MP4 360p com %d quadros H.264 e %d blocos FLAC (%s)\n", vframes, aframes, r.last_output());
        CHECK(mp4_ok, "revela: exporta MP4 (H.264 Baseline + FLAC 48 kHz) legivel pelo proprio leitor, todos os quadros");
        r.set_export(RevelaApp::F_WAV, 0, 1);
        bool wav = r.start_export();
        for (int i = 0; i < 400 && r.exporting(); ++i) r.step_export(8);
        int wn = fs.resolve(r.last_output(), OmniFS::ROOT);
        bool wav_ok = wav && wn >= 0 && kstd::starts_with(fs.node(wn).content, "RIFF") && fs.node(wn).size_bytes == 44 + static_cast<uint64_t>(r.total_frames()) * 2000 * 4;
        if (wav_ok) write_host("build/vitrine/revela_trilha.wav", fs.node(wn).content, static_cast<size_t>(fs.node(wn).size_bytes));
        CHECK(wav_ok, "revela: exporta a mistura de audio em WAV (48 kHz, duracao exata)");
        char lut[96];
        CHECK(r.export_lut(lut, sizeof(lut)), "revela: exporta LUT .cube");
        int ln = fs.resolve(lut, OmniFS::ROOT);
        CHECK(ln >= 0 && kstd::starts_with(fs.node(ln).content, "TITLE") && fs.node(ln).size_bytes > 33u * 33 * 33 * 27, "revela: LUT 33^3 completa");
        CHECK(r.export_frame(), "revela: exporta quadro PNG");
        // trecho curto (1 s): GVQ sem perdas e FLAC so de audio
        for (int tr = 0; tr < revela::NTRACKS; ++tr)
            while (r.clips_on(tr) > (tr == revela::V1 ? 1 : 0)) { r.select(r.nth_on(tr, tr == revela::V1 ? 1 : 0)); r.delete_selected(true); }
        r.select(r.nth_on(revela::V1, 0));
        r.trim_selected(0, 24 - r.clip(r.nth_on(revela::V1, 0))->len);
        CHECK(r.clips() == 1 && r.total_frames() == 24, "revela: linha do tempo reduzida a 1 s (excluir em todas as faixas, aparar o fim)");
        r.set_export(RevelaApp::F_GVQ, 0, 1);
        bool gv = r.start_export();
        for (int i = 0; i < 400 && r.exporting(); ++i) r.step_export(8);
        int gn = fs.resolve(r.last_output(), OmniFS::ROOT);
        media::Source gs;
        bool gvq_ok = gv && gn >= 0 && gs.open(fs, gn, 4242) && gs.kind == media::Kind::GVQ && gs.frames == 24 && gs.w == 640 && gs.h == 360 && gs.proxy(23) != nullptr;
        gs.release();
        CHECK(gvq_ok, "revela: exporta GVQ sem perdas (640x360, 24 quadros) que a camada de midia reabre");
        r.set_export(RevelaApp::F_FLAC, 0, 1);
        bool fl = r.start_export();
        for (int i = 0; i < 400 && r.exporting(); ++i) r.step_export(8);
        int fn = fs.resolve(r.last_output(), OmniFS::ROOT);
        bool flac_ok = false;
        if (fl && fn >= 0) {
            audio::FlacDecoder fd;
            flac_ok = fd.open(reinterpret_cast<const uint8_t*>(fs.node(fn).content), static_cast<size_t>(fs.node(fn).size_bytes)) && fd.total_frames() == 48000 && fd.rate() == 48000 && fd.channels() == 2;
            fd.release();
        }
        CHECK(flac_ok, "revela: exporta o audio em FLAC (48 kHz, 1 s exato) lido pelo decodificador FLAC");
        kfree(q); kfree(before); kfree(pcm);
        r.set_page(RevelaApp::P_CLIP);
    }
    close_all();
    test_lume_showcase(s);
    test_browser_fuzz(s);
    test_apps_showcase(s);
    test_v111_showcase(s);
    test_v112_showcase(s);
    test_v113_showcase(s);

    // Snap lado a lado e Layouts de Snap
    key(Key::F2);
    host_push(make_key(Key::LEFT, Mod::SUPER)); run_ms(40);
    key(Key::F4);
    host_push(make_key(Key::RIGHT, Mod::SUPER)); run_ms(40);
    settle();
    Rect ex = d.window_rect(WIN_EXPLORER), te = d.window_rect(WIN_TERMINAL);
    CHECK(ex.x < te.x && ex.right() <= te.x + 1 && ex.h == te.h, "Win+Esquerda/Direita: snap lado a lado");
    shot(s, "v35_snap_lado_a_lado");
    {
        Rect mx = d.hit_rect(Hit::WIN_MAX, WIN_TERMINAL);
        // O banner "Gravacao de tela" do teste v1.13 (logo acima) ainda esta na
        // tela quando este bloco comeca: ele vive 3,6 s e cobre o botao verde
        // (o hover cai em NOTIF, nao em WIN_MAX). Esperar ele expirar antes
        // de mirar o botao, senao o flyout nunca arma.
        run_ms(4000);
        if (!mx.empty()) { move_to(s, mx.x + mx.w / 2, mx.y + mx.h / 2); run_ms(800); }
        CHECK(d.popup() == Popup::SNAP, "segurar o mouse no botao verde mostra os Layouts de Snap");
        settle();
        shot(s, "v36_layouts_de_snap");
        key(Key::ESC);
        move_to(s, s.w / 2, s.h / 2);
    }

    // Visao de Tarefas e Alt+Tab (com mais apps abertos)
    d.focus_for_test(WIN_CALC);
    d.focus_for_test(WIN_NOTES);
    d.focus_for_test(WIN_SETTINGS);
    settle();
    key(Key::F8);
    settle();
    CHECK(d.popup() == Popup::TASKVIEW, "F8 abre a Visao de Tarefas");
    shot(s, "v37_visao_de_tarefas");
    key(Key::ESC);
    host_push(make_key(Key::TAB, Mod::ALT)); run_ms(60);
    CHECK(d.popup() == Popup::ALTTAB, "Alt+Tab mostra o alternador");
    settle();
    shot(s, "v38_alt_tab");
    run_ms(1300);

    // Area de trabalho limpa: menu de contexto e papeis de parede
    chord('d', Mod::SUPER);
    settle();
    click_at(s, s.w / 3, s.h / 2, 2);
    settle();
    CHECK(d.popup() == Popup::CONTEXT, "clique direito na area de trabalho");
    shot(s, "v39_contexto_area_de_trabalho");
    key(Key::ESC);
    static constexpr const char* WPN[6] = {"v40_papel_aurora", "v41_papel_bloom", "v42_papel_dunas", "v43_papel_oceano", "v44_papel_grafite", "v45_papel_alvorada"};
    for (int i = 0; i < 6; ++i) {
        d.settings_app().click(210 + i, 0, 0);
        settle();
        shot(s, WPN[i]);
    }

    // Tema claro
    d.settings_app().click(210, 0, 0);
    d.settings_app().click(101, 0, 0);
    d.focus_for_test(WIN_EXPLORER);
    d.focus_for_test(WIN_SETTINGS);
    d.settings_app().go_page(0);
    settle();
    CHECK(!d.theme().dark, "tema claro aplicado");
    shot(s, "v46_tema_claro");
    key(Key::SUPER);
    settle();
    shot(s, "v47_iniciar_tema_claro");
    key(Key::ESC);
    key(Key::F9);
    settle();
    shot(s, "v48_central_tema_claro");
    key(Key::ESC);
    chord('l', Mod::SUPER);
    settle();
    CHECK(d.screen() == SystemScreen::LOCK_SCREEN, "Win+L bloqueia");
    {
        Rect la = d.lock_avatar_rect();
        const uint32_t* c = user_profile().circle(la.w);
        uint32_t on_screen = kernel_compositor().pixel(la.x + la.w / 2, la.y + la.w / 2) & 0xFFFFFF;
        CHECK(!la.empty() && c && on_screen == (c[(la.w / 2) * la.w + la.w / 2] & 0xFFFFFF), "tela de bloqueio desenha a foto de perfil");
    }
    shot(s, "v49_bloqueio_tema_claro");

    // --- Vitrine v1.4: Pesquisa na pilula inferior, Dispositivos & Drivers, Video->GIF e GIF animado no bloqueio ---
    key(Key::ENTER);
    settle();
    CHECK(d.screen() == SystemScreen::DESKTOP, "v14: desbloqueia para vitrine v1.4");
    d.settings_app().click(100, 0, 0); // volta ao tema escuro
    close_all();
    settle();

    // 1. Aba de pesquisa integrada na pilula inferior (dock)
    {
        CHECK(click_hit(s, Hit::DOCK_SEARCH, 0), "v14: clique na aba de pesquisa da pilula inferior");
        settle();
        CHECK(d.popup() == Popup::DOCK_SEARCH, "v14: abre painel de pesquisa ancorado na pilula inferior");
        shot(s, "v81_pilula_pesquisa");
        type("calc");
        settle();
        CHECK(click_hit(s, Hit::DOCK_SEARCH_TAB, 1), "v14: filtro Apps na pesquisa da pilula");
        settle();
        shot(s, "v82_pilula_pesquisa_filtro");
        key(Key::ENTER);
        settle();
        CHECK(!d.window_rect(WIN_CALC).empty(), "v14: pesquisa da pilula abre Calculadora");
        close_all();
        // Pesquisa direta na Web pela pilula
        CHECK(click_hit(s, Hit::DOCK_SEARCH, 0), "v14: reabre pesquisa da pilula para busca Web");
        type("GiraOS");
        settle();
        CHECK(click_hit(s, Hit::DOCK_SEARCH_TAB, 4), "v14: aba Web na pesquisa da pilula");
        settle();
        key(Key::ENTER);
        settle();
        CHECK(!d.window_rect(WIN_BROWSER).empty(), "v14: pesquisa Web pela pilula abriu o Navegador");
        close_all();
    }

    // 2. Configuracoes -> Dispositivos e Drivers (deteccao automatica + otimizacao)
    {
        d.focus_for_test(WIN_SETTINGS);
        d.settings_app().go_page(SettingsApp::PAGE_DRIVERS);
        settle();
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 601)), "v14: otimizar local em Dispositivos e Drivers");
        settle();
        shot(s, "v83_config_drivers");
    }

    // 3. Configuracoes -> Conta -> Conversor nativo de Video -> GIF animado para perfil e tela de bloqueio
    {
        d.settings_app().go_page(SettingsApp::PAGE_ACCOUNT);
        settle();
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 303)), "v14: abre seletor de video em Configuracoes > Conta");
        settle();
        int vid_idx = -1;
        for (int i = 0; i < 48; ++i) {
            if (!d.hit_rect(Hit::APP, app_ctrl(WIN_SETTINGS, 400 + i)).empty()) { vid_idx = i; break; }
        }
        CHECK(vid_idx >= 0 && click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + vid_idx)), "v14: escolhe video MP4 real para converter em GIF");
        settle();
        shot(s, "v84_config_video_gif");
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 320)), "v14: converte video para GIF animado de perfil");
        settle();
        int fgif = fs.resolve("/disco/usuario/foto.gif", OmniFS::ROOT);
        int ugif = fs.resolve("/usuarios/admin/perfil_video.gif", OmniFS::ROOT);
        CHECK(user_profile().is_animated() && user_profile().frame_count() >= 6 && fgif >= 0 && ugif >= 0,
              "v14: GIF animado gerado a partir do video, aplicado ao perfil e salvo em /disco/usuario/foto.gif");
        if (fgif >= 0) {
            const OmniNode& gn = fs.node(fgif);
            write_host("build/vitrine/v14_perfil_video.gif", gn.content, static_cast<size_t>(gn.size_bytes));
        }
        // Tela de bloqueio exibindo o GIF animado de perfil (verifica animacao real de pixels entre quadros)
        chord('l', Mod::SUPER);
        settle();
        CHECK(d.screen() == SystemScreen::LOCK_SCREEN, "v14: tela de bloqueio com GIF animado");
        shot(s, "v85_bloqueio_gif_q0");
        uint32_t fr0 = user_profile().current_frame();
        Rect la = d.lock_avatar_rect();
        auto avatar_hash = [&]() -> uint64_t {
            uint64_t h = 1469598103934665603ULL;
            for (int32_t y = la.y + 8; y < la.bottom() - 8; y += 3)
                for (int32_t x = la.x + 8; x < la.right() - 8; x += 3)
                    h = (h ^ (kernel_compositor().pixel(x, y) & 0xFFFFFFu)) * 1099511628211ULL;
            return h;
        };
        uint64_t h0 = avatar_hash();
        run_ms(320);
        uint32_t fr1 = user_profile().current_frame();
        uint64_t h1 = avatar_hash();
        CHECK(fr1 != fr0 && h1 != h0, "v14: GIF animado da tela de bloqueio muda de quadro e pixels em tempo real");
        shot(s, "v86_bloqueio_gif_q1");
        key(Key::ENTER);
        settle();
    }

    // 4. Central de Controle (bloco Rede corrigido + UI v1.4)
    {
        close_all();
        key(Key::F9);
        settle();
        shot(s, "v87_central_v14");
        key(Key::ESC);
        settle();
    }

    // --- Vitrine v1.5: Energia & Bateria, Calc Cientifica/Prog, Notas Markdown, Navegador Inspetor, 2048, Revela Parade, Terminal Audit ---
    {
        // Volta ao tema escuro para destacar os novos paineis v1.5
        d.settings_app().click(100, 0, 0);
        settle();

        // v88: Configuracoes -> Energia e Bateria (testa bateria virtual e perfis reais, depois limpa)
        close_all();
        d.focus_for_test(WIN_SETTINGS);
        d.settings_app().go_page(SettingsApp::PAGE_POWER);
        power::manager().inject_virtual_battery_for_test(84, true, true, "Celula Li-Ion GiraBook", 58000, 15200);
        settle();
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_SETTINGS, 701)), "v15 vitrine: seleciona perfil Economia (30 Hz)");
        settle();
        CHECK(power::manager().saver_mode() && power::manager().target_frame_hz() == 30, "v15 vitrine: modo Economia ativo em 30 Hz");
        shot(s, "v88_config_energia_v15");

        // v89: Central de Controle com cartao de Energia & Bateria
        key(Key::F9);
        settle();
        shot(s, "v89_central_energia_v15");
        key(Key::ESC);
        d.settings_app().click(700, 0, 0);
        power::manager().clear_virtual_battery_for_test();
        settle();

        // v90: Calculadora modo Cientifico
        close_all();
        d.focus_for_test(WIN_CALC);
        settle();
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CALC, 201)), "v15 vitrine: Calculadora modo Cientifico");
        settle();
        shot(s, "v90_calc_cientifica_v15");
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CALC, 200)), "v15 vitrine: restaura Calculadora Padrao");
        settle();

        // v91: Notas com Previa Markdown
        close_all();
        d.focus_for_test(WIN_NOTES);
        settle();
        chord('m', Mod::CTRL);
        settle();
        shot(s, "v91_notas_markdown_v15");
        chord('m', Mod::CTRL);
        settle();

        // v92: Navegador com Inspetor de Codigo HTML (Ctrl+U)
        close_all();
        d.focus_for_test(WIN_BROWSER);
        settle();
        chord('u', Mod::CTRL);
        settle();
        shot(s, "v92_navegador_codigo_v15");
        chord('u', Mod::CTRL);
        settle();

        // v93: Jogos — 2048
        close_all();
        d.focus_for_test(WIN_GAME);
        settle();
        CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_GAME, 903)), "v15 vitrine: abre jogo 2048");
        settle();
        type("wdas");
        settle();
        shot(s, "v93_jogos_2048_v15");

        // v94: Revela com escopo RGB Parade
        close_all();
        d.focus_for_test(WIN_REVELA);
        d.revela().set_page(RevelaApp::P_COLOR);
        d.revela().click(23, 0, 0); // C_SCOPE + S_PARADE
        settle();
        shot(s, "v94_revela_parade_v15");

        // v95: Terminal com comandos 'bateria' e 'audit'
        close_all();
        d.focus_for_test(WIN_TERMINAL);
        settle();
        type("clear"); key(Key::ENTER);
        type("bateria"); key(Key::ENTER);
        type("audit"); key(Key::ENTER);
        settle();
        shot(s, "v95_terminal_audit_v15");
    }

    CHECK(kheap().check(), "heap integro apos a vitrine");
    return 0;
}

#include "net_tests.hpp"
#include "tls_tests.hpp"
#include "v14_tests.hpp"
#include "v15_tests.hpp"
#include "v16_tests.hpp"
#include "v17_tests.hpp"
#include "v18_tests.hpp"
#include "v19_tests.hpp"
#include "v20_tests.hpp"
#include "cache_tests.hpp"
#include "cpu_gpu_tests.hpp"
#include "gpu_hd5500_linked_tests.hpp"
#include "drivers_tests.hpp"
#include "goose_tests.hpp"
#include "video_tests.hpp"
#include "photo_tests.hpp"
// v2.1 (integracao M1/M2/M3): suites dos modulos fundidos.
#include "cache_cpu_tests.hpp"
#include "gpu_tests.hpp"
#include "drivers_extra_tests.hpp"
#include "editores_tests.hpp"
#include "goose_glue_tests.hpp"
#include "perf_stress_tests.hpp"
#include "../kernel/crypto/sha2.hpp"

// v2.1: SHA-256 real do kernel para os testes de drivers (verificacao de firmware).
static void host_sha256_fn(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}

void test_v18() {
    v18_tests::run_all([](bool ok, const char* msg) { CHECK(ok, msg); });
}
} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && kstd::streq(argv[1], "unit")) {
        static void* arena = malloc(768ULL << 20);
        kheap().init(arena, 768ULL << 20);
        if (argc >= 3) g_fixtures = argv[2];
    }
    if (argc >= 2 && kstd::streq(argv[1], "unit")) {
        // ./giraos_sim unit FIX [nome]: roda so um grupo (ex.: gif, audio, media, fuzz)
        const char* only = argc >= 4 ? argv[3] : nullptr;
        auto want = [&](const char* nm) { return !only || kstd::streq(only, nm); };
        printf("== Testes unitarios ==\n");
        if (want("heap")) test_heap();
        if (want("strings")) test_strings();
        if (want("clock")) test_clock();
        if (want("serial_decoder")) test_serial_decoder();
        if (want("keyboard")) test_keyboard();
        if (want("hid")) test_hid();
        if (want("xhci")) { test_xhci(); test_usb_msc(); }
        if (want("nvme")) test_nvme_unit();
        if (want("soc")) test_soc();
        if (want("vfs")) test_vfs();
        if (want("sched")) test_sched();
        if (want("kthread")) test_kthread();
        if (want("parallel")) test_parallel();
        if (want("entrada")) test_input_thread();
        if (want("mm_exclusions")) test_mm_exclusions();
        if (want("simd")) test_simd();
        if (want("compositor_primitives")) test_compositor_primitives();
        if (want("compositor_blt")) test_compositor_blt();
        if (want("rotation")) test_rotation();
        if (want("fat")) test_fat();
        if (want("archive")) test_archive();
        if (want("audio")) test_audio();
        if (want("compat")) test_compat();
        if (want("forge")) test_forge();
        if (want("markdown")) test_markdown();
        if (want("ide")) test_ide();
        if (want("shell_apps")) test_shell_apps();
        if (want("net")) test_net();
        if (want("tls")) test_tls();
        if (want("lume")) test_lume();
        if (want("jpeg_decode")) test_jpeg_decode();
        if (want("gif")) test_gif();
        if (want("apps_unit")) test_apps_unit();
        if (want("media")) test_media();
        if (want("fuzz")) test_fuzz();
        if (want("v14")) test_v14();
        if (want("v15")) test_v15();
        if (want("v16")) test_v16();
        if (want("v17")) test_v17();
        if (want("v18")) test_v18();
        if (want("v19")) test_v19();
        if (want("v20")) test_v20();
        if (want("v111")) test_v111_unit();
        if (want("v112")) test_v112_unit();
        if (want("v113")) test_v113_unit();
        if (want("cache")) test_cache();
        if (want("cpu_gpu")) test_cpu_gpu();
        if (want("gpu_hd5500")) test_gpu_hd5500_linked();
        if (want("drivers")) test_drivers(host_sha256_fn);
        if (want("goose")) test_goose();
        if (want("video")) test_video();
        if (want("photo")) test_photo_editor();
        // v2.1 (integracao M1/M2/M3): suites novas dos modulos fundidos.
        if (want("cache_cpu")) test_cache_cpu();
        if (want("gpu")) test_gpu();
        if (want("drivers_extra")) drv_extra::test_drivers_extra(host_sha256_fn);
        if (want("editores")) edtest::test_editores();
        if (want("goose_glue")) test_goose_glue();
        if (want("perf")) perf_test::test_perf();
        if (want("telefonia")) teltest::test_telephony();
        if (want("contatos")) contest::test_contacts();
        if (want("clima")) climatest::test_clima(ler_repo, "tests/fixtures");
        if (want("apps26")) apps26test::test_apps26();
        if (want("imagem26")) img26test::test_imaging26();
        if (want("instalador26")) inst26test::test_installer26();
    } else if (argc >= 7 && kstd::streq(argv[1], "scenario")) {
        if (argc >= 8) g_fixtures = argv[7];
        Sim s;
        s.out = argv[2];
        int64_t v;
        kstd::parse_i64(argv[3], v); s.w = static_cast<uint32_t>(v);
        kstd::parse_i64(argv[4], v); s.h = static_cast<uint32_t>(v);
        kstd::parse_i64(argv[5], v); s.pitch = static_cast<uint32_t>(v);
        kstd::parse_i64(argv[6], v); s.bgrx = v != 0;
        printf("== Cenario %ux%u (pitch %u, %s) ==\n", s.w, s.h, s.pitch, s.bgrx ? "BGRX" : "RGBX");
        scenario(s);
    } else if (argc >= 5 && kstd::streq(argv[1], "showcase")) {
        if (argc >= 6) g_fixtures = argv[5];
        Sim s;
        s.out = argv[2];
        int64_t v;
        kstd::parse_i64(argv[3], v); s.w = static_cast<uint32_t>(v);
        kstd::parse_i64(argv[4], v); s.h = static_cast<uint32_t>(v);
        s.pitch = s.w; s.bgrx = true;
        printf("== Vitrine %ux%u ==\n", s.w, s.h);
        showcase(s);
    } else if (argc >= 5 && kstd::streq(argv[1], "a11y")) {
        if (argc >= 6) g_fixtures = argv[5];
        Sim s;
        s.out = argv[2];
        int64_t v;
        kstd::parse_i64(argv[3], v); s.w = static_cast<uint32_t>(v);
        kstd::parse_i64(argv[4], v); s.h = static_cast<uint32_t>(v);
        s.pitch = s.w; s.bgrx = true;
        a11y_suite(s);
    } else {
        printf("uso: giraos_sim unit | scenario <dir> <w> <h> <pitch> <bgrx> | showcase <dir> <w> <h> [fixtures]\n");
        return 2;
    }
    printf("   %d verificacoes aprovadas, %d falhas\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

