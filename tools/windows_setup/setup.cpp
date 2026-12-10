// GiraOS Setup para Windows — instalador grafico (Win32 + GDI+), dual boot / substituir / remover.
// Compilar: ver build.sh (x86_64-w64-mingw32-g++, estatico, um unico .exe com o carregador embutido).
#define NOMINMAX
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <algorithm>
#include <cmath>
#include "acoes.hpp"
namespace Gdiplus { using std::min; using std::max; }
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

using namespace Gdiplus;
using gs::fmt;

namespace {

// ---------------------------------------------------------------- tema
const Color BG(255, 13, 16, 28), PANEL(255, 20, 24, 40), CARD(255, 26, 31, 52), CARD_HI(255, 34, 40, 66), LINE(255, 44, 51, 82);
const Color TXT(255, 236, 239, 250), DIM(255, 146, 153, 186), FAINT(255, 98, 106, 140);
const Color ACC1(255, 124, 92, 255), ACC2(255, 0, 194, 255), OKC(255, 46, 204, 113), WARNC(255, 245, 166, 35), ERRC(255, 255, 92, 92);
const int W = 1040, H = 680, SIDE = 280, TOP = 48, FOOT = 76;

ULONG_PTR g_gdip = 0;
HWND g_wnd = nullptr;
HINSTANCE g_inst = nullptr;
std::wstring g_family = L"Segoe UI";
float g_fade = 1.f;                       // alfa global (transicao de pagina)
double g_time = 0;                        // segundos (animacoes)

Color fa(const Color& c, float a = 1.f) { return Color((BYTE)std::clamp(c.GetA() * a * g_fade, 0.f, 255.f), c.GetR(), c.GetG(), c.GetB()); }
Color mix(const Color& a, const Color& b, float t) { return Color(255, (BYTE)(a.GetR() + (b.GetR() - a.GetR()) * t), (BYTE)(a.GetG() + (b.GetG() - a.GetG()) * t), (BYTE)(a.GetB() + (b.GetB() - a.GetB()) * t)); }
float ease(float t) { t = std::clamp(t, 0.f, 1.f); return 1 - (1 - t) * (1 - t) * (1 - t); }

void rr(GraphicsPath& p, RectF r, float rad) {
    float d = rad * 2;
    d = std::min(d, std::min(r.Height, r.Width));
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90); p.CloseFigure();
}
void fill_rr(Graphics& g, RectF r, float rad, const Color& c) { GraphicsPath p; rr(p, r, rad); SolidBrush b(fa(c)); g.FillPath(&b, &p); }
void grad_rr(Graphics& g, RectF r, float rad, const Color& a, const Color& b, float alpha = 1.f) {
    GraphicsPath p; rr(p, r, rad);
    LinearGradientBrush br(PointF(r.X, r.Y), PointF(r.X + r.Width, r.Y + r.Height), fa(a, alpha), fa(b, alpha)); g.FillPath(&br, &p);
}
void stroke_rr(Graphics& g, RectF r, float rad, const Color& c, float w = 1.f) { GraphicsPath p; rr(p, r, rad); Pen pen(fa(c), w); g.DrawPath(&pen, &p); }

Font* font(float px, int style = FontStyleRegular) {
    FontFamily fam(g_family.c_str());
    return new Font(&fam, px, style, UnitPixel);
}
void text(Graphics& g, const std::wstring& s, float px, const Color& c, RectF r, int style = FontStyleRegular, StringAlignment ha = StringAlignmentNear,
          StringAlignment va = StringAlignmentNear, bool ellipsis = false) {
    Font* f = font(px, style);
    StringFormat sf; sf.SetAlignment(ha); sf.SetLineAlignment(va);
    if (ellipsis) { sf.SetTrimming(StringTrimmingEllipsisCharacter); sf.SetFormatFlags(StringFormatFlagsNoWrap); }
    SolidBrush b(fa(c)); g.DrawString(s.c_str(), -1, f, r, &sf, &b);
    delete f;
}
// Largura do texto numa linha (para decidir quebra em duas linhas).
float text_width(Graphics& g, const std::wstring& s, float px, int style = FontStyleRegular) {
    Font* f = font(px, style);
    StringFormat sf(StringFormat::GenericTypographic()); sf.SetFormatFlags(StringFormatFlagsNoWrap);
    RectF out; g.MeasureString(s.c_str(), -1, f, PointF(0, 0), &sf, &out);
    delete f;
    return out.Width;
}

// ---------------------------------------------------------------- estado
enum Page { P_WELCOME, P_CHECKS, P_DISK, P_ACCOUNT, P_SUMMARY, P_INSTALL, P_DONE };
enum Id {
    Z_NONE = 0, Z_NEXT, Z_BACK, Z_CLOSE, Z_MIN, Z_CARD0, Z_CARD1, Z_CARD2, Z_CARD3, Z_SLIDER, Z_KB_ABNT, Z_KB_US, Z_TZ0, Z_TZ1, Z_TZ2, Z_TZ3,
    Z_OPT0, Z_OPT1, Z_OPT2, Z_OPT3, Z_OPT4, Z_CONFIRM, Z_REBOOT, Z_LOGS, Z_FINISH, Z_EXTEND, Z_EDIT0, Z_EDIT1, Z_EDIT2, Z_EDIT3, Z_EDIT4, Z_FREE
};
struct Zone { RectF r; int id; };
std::vector<Zone> g_zones;
int g_hover = 0, g_press = 0;
bool g_drag_slider = false;
Page g_page = P_WELCOME, g_prev_page = P_WELCOME;
double g_page_t0 = 0;
gs::Options g_opt;
gs::Machine g_m;
std::vector<gs::Check> g_checks;
CRITICAL_SECTION g_cs;
volatile bool g_checks_done = false, g_installing = false;
volatile int g_pct = 0;
float g_pct_smooth = 0;
std::wstring g_step_text;
gs::Outcome g_out;
bool g_done = false, g_confirm = false, g_extend_c = true;
bool g_sim_cli = false;
std::wstring g_quick_machine;
bool g_test_machine = false;              // --maquina-teste=inspiron5558
volatile bool g_freeing = false;          // "Liberar espaco" em andamento
bool g_pending_reboot = false;            // paginacao desligada: falta reiniciar
std::wstring g_free_msg;
HWND g_edit[5] = {};
HFONT g_edit_font = nullptr;
HBRUSH g_edit_brush = nullptr;
std::wstring g_form_err;
double g_done_t0 = 0;

const UINT WM_APP_CHECK = WM_APP + 1, WM_APP_PROG = WM_APP + 2, WM_APP_DONE = WM_APP + 3, WM_APP_FREED = WM_APP + 4;

std::vector<Page> flow() {
    if (g_opt.mode == gs::Mode::DUAL) return {P_WELCOME, P_CHECKS, P_DISK, P_ACCOUNT, P_SUMMARY, P_INSTALL, P_DONE};
    if (g_opt.mode == gs::Mode::REPLACE || g_opt.mode == gs::Mode::LIVE_USB) return {P_WELCOME, P_CHECKS, P_ACCOUNT, P_SUMMARY, P_INSTALL, P_DONE};
    return {P_WELCOME, P_CHECKS, P_SUMMARY, P_INSTALL, P_DONE};
}
const wchar_t* page_name(Page p) {
    switch (p) {
        case P_WELCOME: return L"Boas-vindas"; case P_CHECKS: return L"Verificação"; case P_DISK: return L"Espaço em disco";
        case P_ACCOUNT: return L"Conta"; case P_SUMMARY: return L"Resumo"; case P_INSTALL: return g_opt.mode == gs::Mode::REMOVE ? L"Remoção" : L"Instalação";
        default: return L"Concluído";
    }
}
void show_edits(bool on) { for (HWND e : g_edit) if (e) ShowWindow(e, on ? SW_SHOW : SW_HIDE); }
std::wstring edit_text(int i) { wchar_t b[256] = L""; GetWindowTextW(g_edit[i], b, 256); return b; }

void go(Page p) {
    g_prev_page = g_page; g_page = p; g_page_t0 = g_time; g_hover = 0;
    show_edits(p == P_ACCOUNT);
    if (p == P_ACCOUNT && g_edit[0]) SetFocus(g_edit[0]); else SetFocus(g_wnd);
    gs::log().info(fmt(L"pagina: %s", page_name(p)));
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- trabalho em segundo plano
DWORD WINAPI checks_thread(LPVOID) {
    { std::vector<uint8_t> efi; std::wstring from; if (gs::load_efi(efi, from)) g_m.efi_ref = std::move(efi); }
    auto list = gs::run_checks(g_m, [&](const gs::Check& c) {
        EnterCriticalSection(&g_cs); g_checks.push_back(c); LeaveCriticalSection(&g_cs);
        PostMessageW(g_wnd, WM_APP_CHECK, 0, 0);
    });
    g_checks_done = true;
    PostMessageW(g_wnd, WM_APP_CHECK, 1, 0);
    return 0;
}
struct UiProgress : gs::Progress {
    void step(int pct, const std::wstring& what) override {
        EnterCriticalSection(&g_cs); g_step_text = what; LeaveCriticalSection(&g_cs);
        g_pct = pct; gs::log().info(fmt(L"[%d%%] %s", pct, what.c_str()));
        PostMessageW(g_wnd, WM_APP_PROG, 0, 0);
        if (gs::g_simulacao) Sleep(450);   // simulacao: ritmo visivel (nenhum comando real demora)
    }
};
DWORD WINAPI install_thread(LPVOID) {
    UiProgress pg;
    const ULONGLONG t0 = GetTickCount64();
    gs::Outcome o = g_opt.mode == gs::Mode::DUAL ? gs::install_dual(g_opt, g_m, pg) : g_opt.mode == gs::Mode::REPLACE ? gs::install_replace(g_opt, g_m, pg) : g_opt.mode == gs::Mode::LIVE_USB ? gs::install_live_usb(g_opt, pg) : gs::uninstall(g_m, pg, g_extend_c);
    gs::log().section(L"Resultado");
    gs::log().raw(fmt(L"- Resultado: **%s**\n- Detalhe: %s\n- Tempo: %.1f s\n- Avisos: %d, erros: %d\n- Simulacao: %s\n",
                      o.ok ? L"SUCESSO" : L"FALHA", o.ok ? o.summary.c_str() : o.error.c_str(), (GetTickCount64() - t0) / 1000.0, gs::log().warns, gs::log().errs,
                      gs::g_simulacao ? L"sim (nada foi alterado)" : L"nao"));
    g_out = o;
    PostMessageW(g_wnd, WM_APP_DONE, 0, 0);
    return 0;
}
DWORD WINAPI free_thread(LPVOID) {
    gs::FreeResult r;
    if (g_test_machine) {   // maquina de teste: mostra o efeito esperado sem executar nada
        gs::log().info(L"[MAQUINA DE TESTE] acao nao executada");
        r.ran = true; r.needs_reboot = g_m.bkind == gs::BlockKind::PAGEFILE; r.what = L"(teste) paginação de C: seria desligada até a instalação terminar";
    } else r = gs::free_space_for(g_m);
    g_free_msg = r.ran ? r.what : L"Não deu certo: " + r.error;
    if (r.needs_reboot) { g_pending_reboot = true; g_free_msg += L". Reinicie: o Setup abre sozinho e continua."; }
    g_freeing = false;
    PostMessageW(g_wnd, WM_APP_FREED, r.needs_reboot ? 1 : 0, 0);
    return 0;
}

// ---------------------------------------------------------------- desenho de componentes
void zone(RectF r, int id) { g_zones.push_back({r, id}); }

void button(Graphics& g, RectF r, const std::wstring& label, int id, bool primary, bool enabled = true) {
    const bool hv = enabled && g_hover == id, pr = hv && g_press == id;
    if (primary) {
        if (!enabled) fill_rr(g, r, 10, Color(255, 52, 56, 80));
        else {
            if (hv) { RectF gl = r; gl.Inflate(4, 4); grad_rr(g, gl, 14, ACC1, ACC2, 0.18f); }
            grad_rr(g, r, 10, pr ? mix(ACC1, BG, .2f) : ACC1, pr ? mix(ACC2, BG, .2f) : ACC2);
        }
        text(g, label, 15, enabled ? Color(255, 255, 255, 255) : DIM, r, FontStyleBold, StringAlignmentCenter, StringAlignmentCenter);
    } else {
        fill_rr(g, r, 10, hv ? CARD_HI : CARD); stroke_rr(g, r, 10, hv ? mix(LINE, ACC2, .4f) : LINE);
        text(g, label, 15, enabled ? TXT : FAINT, r, FontStyleRegular, StringAlignmentCenter, StringAlignmentCenter);
    }
    if (enabled) zone(r, id);
}
void checkbox(Graphics& g, float x, float y, const std::wstring& label, const std::wstring& sub, bool on, int id, float w = 600) {
    RectF box(x, y + 2, 22, 22);
    if (on) { grad_rr(g, box, 6, ACC1, ACC2); Pen p(fa(Color(255, 255, 255, 255)), 2.4f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); PointF pts[3] = {{x + 5.5f, y + 13.5f}, {x + 9.5f, y + 17.5f}, {x + 17, y + 8.5f}}; g.DrawLines(&p, pts, 3); }
    else { fill_rr(g, box, 6, CARD); stroke_rr(g, box, 6, g_hover == id ? ACC2 : LINE, 1.5f); }
    text(g, label, 15, TXT, RectF(x + 34, y, w - 40, 22), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
    if (!sub.empty()) text(g, sub, 12.5f, DIM, RectF(x + 34, y + 21, w - 40, 18), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
    zone(RectF(x - 4, y - 2, w, sub.empty() ? 28.f : 44.f), id);
}
void segmented(Graphics& g, float x, float y, const std::vector<std::wstring>& items, int sel, int first_id, float iw) {
    RectF all(x, y, iw * items.size() + 8, 40);
    fill_rr(g, all, 12, CARD); stroke_rr(g, all, 12, LINE);
    for (size_t i = 0; i < items.size(); ++i) {
        RectF r(x + 4 + iw * i, y + 4, iw, 32);
        if ((int)i == sel) grad_rr(g, r, 9, ACC1, ACC2);
        else if (g_hover == first_id + (int)i) fill_rr(g, r, 9, CARD_HI);
        text(g, items[i], 13.5f, (int)i == sel ? Color(255, 255, 255, 255) : DIM, r, (int)i == sel ? FontStyleBold : FontStyleRegular, StringAlignmentCenter, StringAlignmentCenter);
        zone(r, first_id + (int)i);
    }
}
void spinner(Graphics& g, float cx, float cy, float rad, const Color& c) {
    Pen p(fa(c), 2.6f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    g.DrawArc(&p, cx - rad, cy - rad, rad * 2, rad * 2, (REAL)fmod(g_time * 360.0, 360.0), 270);
}
void status_icon(Graphics& g, float cx, float cy, int level) {
    const Color c = level == 0 ? OKC : level == 1 ? WARNC : ERRC;
    SolidBrush b(fa(Color(48, c.GetR(), c.GetG(), c.GetB()))); g.FillEllipse(&b, cx - 12, cy - 12, 24.f, 24.f);
    Pen p(fa(c), 2.4f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    if (level == 0) { PointF pts[3] = {{cx - 5, cy}, {cx - 1.5f, cy + 4}, {cx + 5.5f, cy - 4.5f}}; g.DrawLines(&p, pts, 3); }
    else if (level == 1) { g.DrawLine(&p, cx, cy - 5.5f, cx, cy + 1.5f); SolidBrush d(fa(c)); g.FillEllipse(&d, cx - 1.6f, cy + 3.8f, 3.2f, 3.2f); }
    else { g.DrawLine(&p, cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f); g.DrawLine(&p, cx + 4.5f, cy - 4.5f, cx - 4.5f, cy + 4.5f); }
}

void logo(Graphics& g, float x, float y, float s) {
    // anel em gradiente + "G" estilizado
    RectF r(x, y, s, s);
    LinearGradientBrush lb(PointF(x, y), PointF(x + s, y + s), fa(ACC1), fa(ACC2));
    Pen ring(&lb, s * 0.14f); ring.SetStartCap(LineCapRound); ring.SetEndCap(LineCapRound);
    g.DrawArc(&ring, x + s * .1f, y + s * .1f, s * .8f, s * .8f, 40, 290);
    g.DrawLine(&ring, x + s * .52f, y + s * .52f, x + s * .86f, y + s * .52f);
    SolidBrush dot(fa(Color(255, 255, 255, 255))); g.FillEllipse(&dot, x + s * .44f, y + s * .44f, s * .14f, s * .14f);
    (void)r;
}

// ---------------------------------------------------------------- paginas
float CX() { return SIDE + 48.f; }
float CW() { return W - SIDE - 96.f; }

void title(Graphics& g, const std::wstring& t, const std::wstring& sub) {
    const float dx = (1 - ease((float)((g_time - g_page_t0) / 0.35))) * 28.f;
    text(g, t, 28, TXT, RectF(CX() + dx, TOP + 22, CW(), 40), FontStyleBold);
    text(g, sub, 14.5f, DIM, RectF(CX() + dx, TOP + 64, CW(), 44));
}

void page_welcome(Graphics& g) {
    title(g, L"Instale o GiraOS Elite 4.8.3", L"Sistema operacional nativo otimizado para o Dell Inspiron 15 5558. Escolha como deseja continuar:");
    struct C { const wchar_t* t; const wchar_t* d; const wchar_t* tag; };
    const C cs[4] = {
        {L"Instalar ao lado do Windows", L"Dual boot seguro com backup automático do BCD e Inicialização Rápida desativada. Nenhum arquivo do Windows é apagado.", L"RECOMENDADO"},
        {L"Substituir o Windows", L"Prepara o GiraOS na ESP e, no próximo boot, o Instalador apaga o disco inteiro somente após confirmação final.", L""},
        {L"Criar Pendrive Live USB", L"Teste o GiraOS Elite 4.8.3 direto de um pendrive FAT32 sem instalar nem alterar o SSD ou o Windows.", L"SEM ALTERAR O SSD"},
        {L"Remover o GiraOS", L"Remove as entradas UEFI, \\EFI\\GiraOS e a partição GIRAOS_DATA, devolvendo o espaço ao Windows.", L""},
    };
    for (int i = 0; i < 4; ++i) {
        const float t = ease((float)((g_time - g_page_t0 - 0.05 * i) / 0.4));
        RectF r(CX() + (1 - t) * 40, TOP + 114 + i * 86.f, CW(), 78);
        const bool sel = (int)g_opt.mode == i, hv = g_hover == Z_CARD0 + i;
        if (sel) { RectF gl = r; gl.Inflate(3, 3); grad_rr(g, gl, 16, ACC1, ACC2, 0.9f); }
        fill_rr(g, r, 14, sel ? Color(255, 24, 28, 50) : hv ? CARD_HI : CARD);
        if (!sel) stroke_rr(g, r, 14, LINE);
        // icone
        RectF ic(r.X + 18, r.Y + 17, 44, 44);
        if (sel) grad_rr(g, ic, 12, ACC1, ACC2); else fill_rr(g, ic, 12, CARD_HI);
        Pen p(fa(Color(255, 255, 255, 255)), 2.2f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
        const float cx = ic.X + 22, cy = ic.Y + 22;
        if (i == 0) { g.DrawRectangle(&p, cx - 11, cy - 8, 9.f, 16.f); g.DrawRectangle(&p, cx + 2, cy - 8, 9.f, 16.f); }
        else if (i == 1) { g.DrawArc(&p, cx - 9, cy - 9, 18.f, 18.f, 300, 300); g.DrawLine(&p, cx + 8, cy - 8, cx + 8, cy - 2); g.DrawLine(&p, cx + 8, cy - 8, cx + 2, cy - 8); }
        else if (i == 2) { g.DrawRectangle(&p, cx - 7, cy - 10, 14.f, 14.f); g.DrawRectangle(&p, cx - 4, cy + 4, 8.f, 6.f); }
        else { g.DrawLine(&p, cx - 8, cy - 5, cx + 8, cy - 5); g.DrawRectangle(&p, cx - 6, cy - 5, 12.f, 14.f); g.DrawLine(&p, cx - 3, cy - 9, cx + 3, cy - 9); }
        text(g, cs[i].t, 16.5f, TXT, RectF(r.X + 78, r.Y + 12, r.Width - 236, 24), FontStyleBold);
        text(g, cs[i].d, 12.5f, DIM, RectF(r.X + 78, r.Y + 38, r.Width - 96, 36));
        if (cs[i].tag[0]) {
            RectF tg(r.X + r.Width - 154, r.Y + 13, 138, 22);
            fill_rr(g, tg, 11, Color(255, 30, 60, 70)); text(g, cs[i].tag, 10, Color(255, 120, 230, 200), tg, FontStyleBold, StringAlignmentCenter, StringAlignmentCenter);
        }
        zone(r, Z_CARD0 + i);
    }
    text(g, g_quick_machine, 13, FAINT, RectF(CX(), H - FOOT - 34, CW(), 22), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
}

void page_checks(Graphics& g) {
    title(g, L"Verificando o computador", L"Tudo é lido sem alterar nada. Os detalhes completos ficam no relatório em C:\\Program Files\\GiraOS\\Logs.");
    EnterCriticalSection(&g_cs); auto cs = g_checks; LeaveCriticalSection(&g_cs);
    float y = TOP + 120;
    const float dw = CW() - 276;
    std::vector<int> lines(cs.size(), 1);
    std::vector<bool> two(cs.size());
    size_t n2 = 0;
    for (size_t i = 0; i < cs.size(); ++i) {
        const float w1 = text_width(g, cs[i].detail, 13.f);
        if (w1 > dw - 4) lines[i] = std::min(3, (int)ceilf(text_width(g, cs[i].detail, 12.5f) * 1.06f / (dw - 4)));
        if (lines[i] < 2 && w1 > dw - 4) lines[i] = 2;
        two[i] = lines[i] > 1; n2 += lines[i] - 1;
    }
    // altura de linha se ajusta para caber tudo entre o titulo e o rodape (12+ verificacoes)
    const float avail = (H - FOOT - 44) - (y + 10) - 20;
    const size_t rows = cs.size() + (g_checks_done ? 0 : 1);
    float rowh = rows ? std::clamp((avail - 16.f * n2) / rows, 24.f, 34.f) : 34.f;
    const float rowh2 = rowh + 12;               // detalhe longo em duas linhas
    (void)rowh2;
    auto hrow = [&](size_t i) { return rowh + 16.f * (lines[i] - 1); };
    float total = 0;
    for (size_t i = 0; i < cs.size(); ++i) total += hrow(i);
    if (!g_checks_done) total += rowh;
    RectF panel(CX() - 12, y - 10, CW() + 24, std::max(total + 20, 60.f));
    fill_rr(g, panel, 16, PANEL); stroke_rr(g, panel, 16, LINE);
    for (size_t i = 0; i < cs.size(); ++i) {
        const float h = hrow(i);
        const Color dc = cs[i].level == 2 ? mix(ERRC, TXT, .3f) : cs[i].level == 1 ? mix(WARNC, TXT, .35f) : DIM;
        const float pad = (rowh - 20) / 2;
        status_icon(g, CX() + 14, y + (two[i] ? pad + 10 : rowh / 2), cs[i].level);
        text(g, cs[i].name, 14, TXT, RectF(CX() + 38, y + pad, 232, 22), FontStyleBold, StringAlignmentNear, StringAlignmentNear, true);
        if (two[i]) text(g, cs[i].detail, 12.5f, dc, RectF(CX() + 272, y + pad, dw, 17.f * lines[i] + 2));
        else text(g, cs[i].detail, 13.f, dc, RectF(CX() + 272, y + pad + 1, dw, 22), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
        y += h;
    }
    if (!g_checks_done) { spinner(g, CX() + 14, y + rowh / 2, 9, ACC2); text(g, L"Verificando...", 14, DIM, RectF(CX() + 38, y + 7, 300, 22)); }
    else {
        int w = 0, b = 0; for (auto& c : cs) { if (c.level >= 1) ++w; if (c.level == 2 && c.blocking) ++b; }
        text(g, b ? fmt(L"%d bloqueio(s): corrija e abra o instalador de novo%s.", b, gs::g_simulacao ? L" (simulação: pode continuar)" : L"") :
                    w ? fmt(L"%zu verificações, %d aviso(s) — pode continuar.", cs.size(), w) : fmt(L"%zu verificações, tudo certo.", cs.size()),
             13.5f, b ? ERRC : w ? WARNC : OKC, RectF(CX(), H - FOOT - 30, CW(), 22), FontStyleBold);
    }
}

// Quando o disco nao pode ser lido (Wine/VM) a pagina usa um exemplo; os numeros acompanham o exemplo.
bool disk_sample() { return g_m.disk.parts.empty(); }
uint64_t eff_cfree() { return disk_sample() ? 118000000000ull : g_m.c_free; }
// Limite verdadeiro quando conhecido; sem consulta, estimativa (80% do livre em C:) rotulada na tela.
bool cap_estimated() { return !g_m.shrink_max && g_m.disk.largest_gap < (gs::MIN_DATA_MB + 2) * 1048576ull; }
uint64_t cap_mb() {
    if (!cap_estimated()) return gs::data_capacity_mb(g_m);
    return std::min<uint64_t>(gs::MAX_DATA_MB, eff_cfree() / 1048576ull * 8 / 10);
}
uint64_t max_data_mb() { return std::max<uint64_t>(cap_mb(), gs::MIN_DATA_MB); }
bool disk_too_small() { return cap_mb() < gs::MIN_DATA_MB; }
// "Por que so X?": explica o limite do Windows, nomeia o arquivo que trava e oferece a correcao.
void disk_reason_panel(Graphics& g, float y) {
    const float h = (float)(H - FOOT - 14) - y;
    if (h < 60) return;
    if (g_m.disk.largest_gap >= (gs::MIN_DATA_MB + 2) * 1048576ull) return;   // espaco nao alocado: nada a explicar
    const uint64_t cap = cap_mb();
    const bool low = cap < gs::REC_DATA_MB;
    if (!low && g_free_msg.empty() && !cap_estimated()) return;
    RectF r(CX(), y, CW(), h);
    fill_rr(g, r, 14, PANEL); stroke_rr(g, r, 14, low ? mix(LINE, WARNC, .45f) : LINE);
    std::wstring t, d;
    if (cap_estimated()) {
        t = L"Limite de redução ainda não confirmado";
        d = L"O diskpart não respondeu agora; o valor máximo é uma estimativa e será consultado de novo antes de mexer no disco.";
    } else {
        t = fmt(L"Por que só %.1f GB? O Windows limita em %s", cap / 1024.0, gs::mb(g_m.shrink_max).c_str());
        if (g_freeing)   // a thread de liberacao reescreve g_m.blocker: nao ler a string enquanto ela roda
            d = L"Liberando espaço e medindo o limite de novo…";
        else if (g_m.blocker.ok)
            d = L"Trava no fim de C: " + g_m.blocker.file + L" — " + gs::blocker_name(g_m.bkind) + L". " +
                (*gs::blocker_fix(g_m.bkind) ? L"Solução: " + std::wstring(gs::blocker_fix(g_m.bkind)) + L"." : L"Sem solução automática: desfragmente C: e tente de novo.");
        else
            d = L"O Windows não registrou qual arquivo trava (evento 259). \"Liberar espaço\" tenta as causas comuns, uma a uma: hibernação, pontos de restauração, diário do NTFS e, por último, a paginação (reinicia uma vez).";
        if (low) d += fmt(L" Recomendado: %.0f GB.", gs::REC_DATA_MB / 1024.0);
    }
    status_icon(g, r.X + 22, r.Y + 22, disk_too_small() ? 2 : 1);
    text(g, t, 14, TXT, RectF(r.X + 44, r.Y + 12, r.Width - 230, 22), FontStyleBold, StringAlignmentNear, StringAlignmentNear, true);
    text(g, g_free_msg.empty() ? d : g_free_msg, 12.5f, g_free_msg.empty() ? DIM : mix(OKC, TXT, .3f), RectF(r.X + 44, r.Y + 36, r.Width - 230, h - 42));
    const bool can_fix = !g_freeing && ((g_m.blocker.ok && *gs::blocker_fix(g_m.bkind)) || gs::offers_sweep(g_m.blocker.ok, g_m.shrink_max != 0, cap, gs::REC_DATA_MB)) && !g_pending_reboot;
    if (g_freeing) { spinner(g, r.X + r.Width - 100, r.Y + h / 2, 10, ACC2); text(g, L"Liberando...", 13, DIM, RectF(r.X + r.Width - 180, r.Y + h / 2 + 14, 170, 20), FontStyleRegular, StringAlignmentCenter); }
    else if (g_pending_reboot) button(g, RectF(r.X + r.Width - 186, r.Y + (h - 40) / 2, 170, 40), L"Reiniciar agora", Z_REBOOT, true);
    else if (can_fix) button(g, RectF(r.X + r.Width - 186, r.Y + (h - 40) / 2, 170, 40), L"Liberar espaço", Z_FREE, false);
}
void page_disk(Graphics& g) {
    title(g, L"Espaço para o GiraOS", L"O GiraOS fica numa partição própria, FAT32 — visível no Windows como GIRAOS_DATA (relatórios e arquivos do /disco).");
    // Sem leitura do disco (ex.: Wine/maquina virtual) mostra um EXEMPLO rotulado (SSD 240 GB tipico do Inspiron 5558).
    static gs::Disk sample;
    if (sample.parts.empty()) {
        const uint64_t MB = 1048576ull;
        sample.ok = true; sample.number = 0; sample.gpt = true; sample.size = 240057409536ull; sample.model = L"EXEMPLO — SSD 240 GB";
        auto add = [&](uint64_t off, uint64_t len, GUID t, const wchar_t* k, wchar_t l) { gs::Part p; p.offset = off; p.length = len; p.gpt = true; p.type = t; p.kind = k; p.letter = l; sample.parts.push_back(p); };
        add(1 * MB, 260 * MB, gs::GUID_ESP, L"EFI", 0); add(261 * MB, 16 * MB, gs::GUID_MSR, L"MSR", 0);
        add(277 * MB, 227800 * MB, gs::GUID_BASIC, L"Windows", L'C'); add(228077 * MB, 900 * MB, gs::GUID_WINRE, L"Recuperação", 0);
    }
    const bool is_sample = g_m.disk.parts.empty();
    const gs::Disk& d = is_sample ? sample : g_m.disk;
    if (is_sample) text(g, L"Tabela de partições não lida (Wine ou VM): o desenho abaixo é um EXEMPLO.", 12.5f, WARNC, RectF(CX(), TOP + 112, CW(), 20), FontStyleBold);
    RectF bar(CX(), TOP + 140, CW(), 64);
    if (is_sample) bar.Y += 6;
    fill_rr(g, bar, 14, PANEL);
    const uint64_t need = g_opt.data_mb * 1048576ull;
    const bool use_gap = d.largest_gap >= need + (1ull << 20);
    double total = d.size ? (double)d.size : 1.0;
    float x = bar.X + 6;
    float inner = bar.Width - 12;
    struct Seg { float w; Color c; std::wstring l; bool giraos; };
    std::vector<Seg> segs;
    for (auto& p : d.parts) {
        uint64_t len = p.length;
        const bool isC = p.letter == L'C';
        if (isC && !use_gap) len = len > need ? len - need : 0;
        Color c = IsEqualGUID(p.type, gs::GUID_ESP) ? Color(255, 70, 130, 230) : isC ? Color(255, 0, 120, 212) : Color(255, 90, 96, 120);
        segs.push_back({(float)(len / total * inner), c, isC ? L"Windows (C:)" : p.kind, false});
        if (isC && !use_gap) segs.push_back({(float)(need / total * inner), ACC1, L"GiraOS", true});
    }
    if (use_gap) segs.push_back({(float)(need / total * inner), ACC1, L"GiraOS", true});
    if (segs.empty()) segs.push_back({inner * .8f, Color(255, 0, 120, 212), L"Windows (C:)", false}), segs.push_back({inner * .2f, ACC1, L"GiraOS", true});
    // larguras minimas e espacos de 3 px cabem dentro da barra
    { float fixed = 0, flex = 0; for (auto& s : segs) { if (s.w < 6) fixed += 6; else flex += s.w; } fixed += 3.f * (segs.size() - 1);
      const float k = flex > 0 ? (inner - fixed) / flex : 1; for (auto& s : segs) s.w = s.w < 6 ? 6 : s.w * k; }
    for (auto& s : segs) {
        float w = s.w;
        RectF r(x, bar.Y + 6, w, 52);
        if (s.giraos) { const float pulse = 0.75f + 0.25f * (float)sin(g_time * 3); grad_rr(g, r, 10, ACC1, ACC2, pulse); }
        else fill_rr(g, r, 10, s.c);
        if (r.Width > 70) text(g, s.l, 12.5f, Color(255, 255, 255, 255), RectF(r.X + 10, r.Y + 17, r.Width - 14, 20), FontStyleBold, StringAlignmentNear, StringAlignmentNear, true);
        x += w + 3;
    }
    text(g, fmt(L"Disco %d · %s · %s · %s · %zu partições", d.number < 0 ? 0 : d.number, d.model.empty() ? L"(sem nome)" : d.model.c_str(), gs::gb(d.size).c_str(), d.gpt ? L"GPT" : L"MBR", d.parts.size()), 13, DIM, RectF(CX(), bar.Y + 72, CW(), 20));

    // controle deslizante
    const uint64_t mx = max_data_mb(), mn = gs::MIN_DATA_MB;
    const float sy = TOP + 252;
    text(g, L"Tamanho da partição GiraOS", 15, TXT, RectF(CX(), sy, 400, 22), FontStyleBold);
    text(g, fmt(L"%.1f GB", g_opt.data_mb / 1024.0), 22, TXT, RectF(CX() + CW() - 200, sy - 6, 200, 30), FontStyleBold, StringAlignmentFar);
    RectF track(CX(), sy + 44, CW(), 8);
    fill_rr(g, track, 4, CARD_HI);
    const float t = mx > mn ? (float)(g_opt.data_mb - mn) / (float)(mx - mn) : 1.f;
    grad_rr(g, RectF(track.X, track.Y, std::max(track.Width * t, 8.f), 8), 4, ACC1, ACC2);
    const float kx = track.X + track.Width * t;
    SolidBrush kb(fa(Color(255, 255, 255, 255))); g.FillEllipse(&kb, kx - 11, track.Y - 7, 22.f, 22.f);
    if (g_hover == Z_SLIDER || g_drag_slider) { Pen ring(fa(ACC2, .5f), 6); g.DrawEllipse(&ring, kx - 14, track.Y - 10, 28.f, 28.f); }
    zone(RectF(track.X - 12, track.Y - 16, track.Width + 24, 40), Z_SLIDER);
    text(g, fmt(L"%.1f GB", mn / 1024.0), 12, FAINT, RectF(CX(), sy + 62, 100, 18));
    text(g, fmt(L"%s%.1f GB", cap_estimated() ? L"~" : L"", mx / 1024.0), 12, FAINT, RectF(CX() + CW() - 160, sy + 62, 160, 18), FontStyleRegular, StringAlignmentFar);

    // cartoes
    const float cy = sy + 92, cw = (CW() - 24) / 3;
    struct K { std::wstring t, v; };
    const uint64_t cfree_after = use_gap ? eff_cfree() : (eff_cfree() > need ? eff_cfree() - need : 0);
    K ks[3] = {{L"Método", use_gap ? L"Espaço não alocado" : L"Reduzir C:"}, {L"C: depois", gs::gb(cfree_after) + L" livres"}, {L"Windows", L"Arquivos intactos"}};
    for (int i = 0; i < 3; ++i) {
        RectF r(CX() + i * (cw + 12), cy, cw, 76);
        fill_rr(g, r, 14, CARD); stroke_rr(g, r, 14, LINE);
        text(g, ks[i].t, 12.5f, DIM, RectF(r.X + 16, r.Y + 14, r.Width - 24, 18));
        text(g, ks[i].v, 17, i == 1 && cfree_after < 10ull * 1000000000ull ? WARNC : TXT, RectF(r.X + 16, r.Y + 36, r.Width - 24, 26), FontStyleBold, StringAlignmentNear, StringAlignmentNear, true);
    }
    disk_reason_panel(g, cy + 88);
}

int pw_score(const std::wstring& p) {
    bool lo = false, up = false, di = false, sy = false;
    for (wchar_t c : p) { if (iswlower(c)) lo = true; else if (iswupper(c)) up = true; else if (iswdigit(c)) di = true; else sy = true; }
    const int cs = (lo ? 26 : 0) + (up ? 26 : 0) + (di ? 10 : 0) + (sy ? 33 : 0);
    const double bits = p.size() * (cs ? log2((double)cs) : 0);
    return bits < 28 ? 0 : bits < 45 ? 1 : bits < 64 ? 2 : 3;
}
void layout_edits() {
    const int cw = (int)CW(), half = (cw - 24) / 2;
    const int xs[5] = {(int)CX(), (int)CX() + half + 24, (int)CX(), (int)CX() + half + 24, (int)CX()};
    const int ys[5] = {TOP + 150, TOP + 150, TOP + 240, TOP + 240, TOP + 340};
    for (int i = 0; i < 5; ++i) if (g_edit[i]) MoveWindow(g_edit[i], xs[i] + 12, ys[i] + 9, half - 24, 24, TRUE);
}
void page_account(Graphics& g) {
    title(g, L"Sua conta no GiraOS", L"Usada na tela de bloqueio. A senha é guardada só como PBKDF2-SHA256 (20 000 iterações, sal aleatório).");
    const float half = (CW() - 24) / 2;
    const wchar_t* labels[5] = {L"Nome completo", L"Usuário", L"Senha", L"Confirmar senha", L"Nome do computador"};
    const float xs[5] = {CX(), CX() + half + 24, CX(), CX() + half + 24, CX()};
    const float ys[5] = {TOP + 150, TOP + 150, TOP + 240, TOP + 240, TOP + 340};
    HWND foc = GetFocus();
    for (int i = 0; i < 5; ++i) {
        text(g, labels[i], 12.5f, DIM, RectF(xs[i], ys[i] - 22, half, 18), FontStyleBold);
        RectF r(xs[i], ys[i], half, 42);
        fill_rr(g, r, 10, CARD);
        stroke_rr(g, r, 10, foc == g_edit[i] ? ACC2 : LINE, foc == g_edit[i] ? 2.f : 1.f);
        zone(r, Z_EDIT0 + i);
    }
    // forca da senha
    const std::wstring pw = edit_text(2);
    const int sc = pw.empty() ? -1 : pw_score(pw);
    const Color sc_c = sc <= 0 ? ERRC : sc == 1 ? WARNC : sc == 2 ? ACC2 : OKC;
    for (int k = 0; k < 4; ++k) fill_rr(g, RectF(CX() + k * (half / 4), TOP + 290, half / 4 - 6, 5), 2.5f, k <= sc ? sc_c : CARD_HI);
    text(g, pw.empty() ? L"Sem senha: o GiraOS entra direto" : sc == 0 ? L"Fraca" : sc == 1 ? L"Média" : sc == 2 ? L"Forte" : L"Excelente", 12, pw.empty() ? FAINT : sc_c,
         RectF(CX(), TOP + 299, half, 18));
    // teclado e fuso
    const float ky = TOP + 340;
    text(g, L"Teclado", 12.5f, DIM, RectF(CX() + half + 24, ky - 22, half, 18), FontStyleBold);
    segmented(g, CX() + half + 24, ky, {L"ABNT2", L"US"}, g_opt.abnt2 ? 0 : 1, Z_KB_ABNT, (half - 8) / 2);
    text(g, L"Fuso horário", 12.5f, DIM, RectF(CX(), TOP + 412, CW(), 18), FontStyleBold);
    const int tzs[4] = {-180, -240, -300, -120};
    int tsel = 0; for (int i = 0; i < 4; ++i) if (g_opt.tz_min == tzs[i]) tsel = i;
    segmented(g, CX(), TOP + 434, {L"Brasília (−3)", L"Manaus (−4)", L"Acre (−5)", L"Noronha (−2)"}, tsel, Z_TZ0, (CW() - 8) / 4);
    if (!g_form_err.empty()) text(g, g_form_err, 13.5f, ERRC, RectF(CX(), H - FOOT - 30, CW(), 22), FontStyleBold);
}

std::vector<std::wstring> planned() {
    std::vector<std::wstring> v;
    const uint64_t need = g_opt.data_mb * 1048576ull;
    if (g_opt.mode == gs::Mode::DUAL) {
        v.push_back(L"Verificar carregador AC, desativar Inicialização Rápida (HiberbootEnabled = 0) e exportar backup do BCD");
        v.push_back(g_m.disk.largest_gap >= need + (1ull << 20) ? fmt(L"Criar a partição GIRAOS_DATA (%.1f GB) no espaço não alocado", g_opt.data_mb / 1000.0)
                                                                 : fmt(L"Reduzir C: em %.1f GB e criar a partição GIRAOS_DATA (FAT32)", g_opt.data_mb / 1000.0));
        v.push_back(L"Gravar \\EFI\\GiraOS\\BOOTX64.EFI com verificação SHA-256 e registrar no menu UEFI (Windows intacto)");
        if (g_opt.logs_task) v.push_back(L"Copiar os relatórios do GiraOS para a Área de Trabalho (GiraOS-Logs) a cada logon");
    } else if (g_opt.mode == gs::Mode::REPLACE) {
        v.push_back(L"Verificar carregador AC, desativar Inicialização Rápida e exportar backup do BCD (bcdedit /export)");
        v.push_back(L"Gravar o GiraOS na partição EFI com o Instalador marcado para abrir no próximo boot");
        v.push_back(L"No GiraOS: escolher o disco e confirmar — só então o Windows é apagado");
    } else if (g_opt.mode == gs::Mode::LIVE_USB) {
        v.push_back(L"Localizar pendrive USB removível (FAT32) — o SSD interno e o Windows não serão alterados");
        v.push_back(L"Gravar \\EFI\\BOOT\\BOOTX64.EFI e giraos.cfg (modo=live) com verificação SHA-256");
        v.push_back(L"Criar pastas giraos_disk\\ e GiraOS-Logs\\ no pendrive; iniciar pela tecla F12 da Dell");
    } else {
        v.push_back(L"Remover as entradas \"GiraOS\" do menu de boot do firmware");
        v.push_back(L"Apagar \\EFI\\GiraOS da partição EFI");
        v.push_back(L"Apagar a partição GIRAOS_DATA (os relatórios em C:\\Program Files\\GiraOS\\Logs ficam)");
    }
    return v;
}
void page_summary(Graphics& g) {
    title(g, g_opt.mode == gs::Mode::REMOVE ? L"Remover o GiraOS" : L"Tudo pronto", L"Confira o que será feito. Cada passo, comando e resultado vai para o relatório detalhado.");
    auto v = planned();
    float y = TOP + 124;
    RectF panel(CX() - 12, y - 12, CW() + 24, 44.f * v.size() + 16);
    fill_rr(g, panel, 16, PANEL); stroke_rr(g, panel, 16, LINE);
    for (size_t i = 0; i < v.size(); ++i) {
        RectF n(CX() + 2, y + 6, 26, 26); grad_rr(g, n, 13, ACC1, ACC2);
        text(g, std::to_wstring(i + 1), 13, Color(255, 255, 255, 255), n, FontStyleBold, StringAlignmentCenter, StringAlignmentCenter);
        text(g, v[i], 14.5f, TXT, RectF(CX() + 42, y + 9, CW() - 48, 22), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
        y += 44;
    }
    y += 24;
    if (g_opt.mode == gs::Mode::DUAL) {
        checkbox(g, CX(), y, L"Criar ponto de restauração", L"Recomendado; pode levar alguns minutos", g_opt.restore_point, Z_OPT0, CW() / 2); 
        checkbox(g, CX() + CW() / 2, y, L"Desligar a Inicialização Rápida", L"Evita disco travado entre os sistemas", g_opt.disable_fast_startup, Z_OPT1, CW() / 2);
        y += 54;
        checkbox(g, CX(), y, L"GiraOS como primeira opção de boot", L"O menu permite escolher o Windows", g_opt.reboot_firmware_first, Z_OPT2, CW() / 2);
        checkbox(g, CX() + CW() / 2, y, L"Copiar relatórios a cada logon", L"Para a Área de Trabalho (tarefa agendada)", g_opt.logs_task, Z_OPT3, CW() / 2);
        y += 54;
    } else if (g_opt.mode == gs::Mode::REPLACE) {
        checkbox(g, CX(), y, L"Entendo que o disco inteiro será apagado quando eu confirmar no GiraOS", L"Faça backup antes. Até a confirmação final nada é apagado.", g_confirm, Z_CONFIRM, CW());
        y += 54;
    } else if (g_opt.mode == gs::Mode::LIVE_USB) {
        text(g, L"Conecte um pendrive FAT32 antes de clicar em Instalar. O SSD interno e o Windows permanecem intactos.", 13.5f, OKC, RectF(CX(), y, CW(), 38));
        y += 44;
    } else {
        checkbox(g, CX(), y, L"Devolver o espaço para C: (estender o volume)", L"Só funciona se a partição estiver logo depois de C:", g_extend_c, Z_EXTEND, CW());
        y += 54;
    }
    checkbox(g, CX(), y, L"Modo simulação", L"Roda tudo e gera o relatório, mas não altera nada no computador", gs::g_simulacao, Z_OPT4, CW());
}

void page_install(Graphics& g) {
    title(g, g_opt.mode == gs::Mode::REMOVE ? L"Removendo o GiraOS" : L"Instalando o GiraOS Elite", gs::g_simulacao ? L"Modo simulação: os comandos são registrados, nada é alterado." : L"Não desligue o computador. Isso leva poucos minutos.");
    g_pct_smooth += (g_pct - g_pct_smooth) * 0.12f;
    const float cx = CX() + 110, cy = TOP + 250, rad = 86;
    Pen bgp(fa(CARD_HI), 12); g.DrawEllipse(&bgp, cx - rad, cy - rad, rad * 2, rad * 2);
    LinearGradientBrush lb(PointF(cx - rad, cy - rad), PointF(cx + rad, cy + rad), fa(ACC1), fa(ACC2));
    Pen fp(&lb, 12); fp.SetStartCap(LineCapRound); fp.SetEndCap(LineCapRound);
    if (g_pct_smooth > 0.5f) g.DrawArc(&fp, cx - rad, cy - rad, rad * 2, rad * 2, -90, g_pct_smooth * 3.6f);
    // brilho girando
    { const float a = (float)(g_time * 2.2); SolidBrush gl(fa(Color(120, 255, 255, 255))); g.FillEllipse(&gl, cx + cosf(a) * (rad + 22) - 3, cy + sinf(a) * (rad + 22) - 3, 6.f, 6.f); }
    text(g, fmt(L"%d%%", (int)(g_pct_smooth + 0.5f)), 38, TXT, RectF(cx - rad, cy - 30, rad * 2, 50), FontStyleBold, StringAlignmentCenter, StringAlignmentCenter);
    EnterCriticalSection(&g_cs); std::wstring st = g_step_text; LeaveCriticalSection(&g_cs);
    text(g, st, 14, DIM, RectF(CX(), cy + rad + 30, 230, 60), FontStyleRegular, StringAlignmentCenter);
    // registro ao vivo
    RectF lp(CX() + 260, TOP + 124, CW() - 260, 330);
    fill_rr(g, lp, 14, PANEL); stroke_rr(g, lp, 14, LINE);
    text(g, L"Registro detalhado", 12.5f, DIM, RectF(lp.X + 16, lp.Y + 12, 200, 18), FontStyleBold);
    auto lines = gs::log().lines();
    const size_t show = 13, from = lines.size() > show ? lines.size() - show : 0;
    float ly = lp.Y + 38;
    for (size_t i = from; i < lines.size(); ++i) {
        const Color c = lines[i].first == 1 ? OKC : lines[i].first == 2 ? WARNC : lines[i].first == 3 ? ERRC : DIM;
        SolidBrush d(fa(c)); g.FillEllipse(&d, lp.X + 16, ly + 6, 6.f, 6.f);
        text(g, lines[i].second, 12, i + 1 == lines.size() ? TXT : DIM, RectF(lp.X + 30, ly, lp.Width - 44, 18), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
        ly += 21;
    }
    static const wchar_t* tips[] = {
        L"Dica: no GiraOS, o comando 'desempenho ligar' tira a limitação de CPU causada por carregador Dell não identificado.",
        L"Dica: o app Clima do GiraOS mostra avisos oficiais do INMET e atualiza a cada 30 minutos.",
        L"Dica: 'diagnostico' no Terminal gera um relatório completo em GIRAOS_DATA\\GiraOS-Logs.",
        L"Dica Dell: se a entrada UEFI não aparecer, abra F2 → Boot Sequence → Add Boot Option (\\EFI\\GiraOS\\BOOTX64.EFI).",
    };
    const int ti = (int)(g_time / 5) % 4;
    RectF tb(CX(), H - FOOT - 46, CW(), 34);
    fill_rr(g, tb, 10, Color(255, 24, 30, 54));
    text(g, tips[ti], 13, mix(ACC2, TXT, .5f), RectF(tb.X + 14, tb.Y + 8, tb.Width - 28, 20), FontStyleRegular, StringAlignmentNear, StringAlignmentNear, true);
}

void page_done(Graphics& g) {
    const bool ok = g_out.ok;
    const float t = ease((float)((g_time - g_done_t0) / 0.8));
    const float cx = CX() + CW() / 2, cy = TOP + 150, rad = 46;
    const Color c = ok ? OKC : ERRC;
    SolidBrush halo(fa(Color((BYTE)(40 + 30 * sin(g_time * 2)), c.GetR(), c.GetG(), c.GetB()))); g.FillEllipse(&halo, cx - rad - 14, cy - rad - 14, (rad + 14) * 2, (rad + 14) * 2);
    SolidBrush disc(fa(c)); g.FillEllipse(&disc, cx - rad, cy - rad, rad * 2, rad * 2);
    Pen p(fa(Color(255, 255, 255, 255)), 6); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
    if (ok) {
        PointF a(cx - 20, cy + 1), b(cx - 6, cy + 15), e(cx + 21, cy - 14);
        const float t1 = std::min(t * 2, 1.f), t2 = std::clamp(t * 2 - 1, 0.f, 1.f);
        g.DrawLine(&p, a, PointF(a.X + (b.X - a.X) * t1, a.Y + (b.Y - a.Y) * t1));
        if (t2 > 0) g.DrawLine(&p, b, PointF(b.X + (e.X - b.X) * t2, b.Y + (e.Y - b.Y) * t2));
    } else { g.DrawLine(&p, cx - 15, cy - 15, cx + 15, cy + 15); g.DrawLine(&p, cx + 15, cy - 15, cx - 15, cy + 15); }
    text(g, ok ? (gs::g_simulacao ? L"Simulação concluída" : g_opt.mode == gs::Mode::REMOVE ? L"GiraOS removido" : g_opt.mode == gs::Mode::LIVE_USB ? L"Pendrive Live USB pronto" : L"GiraOS Elite 4.8.3 instalado") : L"A operação não foi concluída",
         28, TXT, RectF(CX(), cy + rad + 26, CW(), 40), FontStyleBold, StringAlignmentCenter);
    text(g, ok ? (gs::g_simulacao ? L"Nada foi alterado. Numa instalação real: " + g_out.summary : g_out.summary) : g_out.error + L"\nNada mais foi alterado depois do erro. Envie o relatório para análise.", 14.5f, DIM, RectF(CX() + 30, cy + rad + 74, CW() - 60, 70),
         FontStyleRegular, StringAlignmentCenter);
    RectF lb(CX() + 60, cy + rad + 150, CW() - 120, 40);
    fill_rr(g, lb, 10, PANEL); stroke_rr(g, lb, 10, LINE);
    text(g, L"Relatório: " + gs::log().path(), 12.5f, DIM, RectF(lb.X + 14, lb.Y + 11, lb.Width - 28, 20), FontStyleRegular, StringAlignmentCenter, StringAlignmentNear, true);
    if (ok && (g_opt.mode == gs::Mode::DUAL || g_opt.mode == gs::Mode::REPLACE)) {
        text(g, L"Dica oficial Dell: se o GiraOS não aparecer no boot, entre em F2 → Boot Sequence → Add Boot Option e escolha \\EFI\\GiraOS\\BOOTX64.EFI.",
             12, mix(ACC2, TXT, .5f), RectF(CX() + 20, cy + rad + 196, CW() - 40, 32), FontStyleRegular, StringAlignmentCenter);
    }
}

// ---------------------------------------------------------------- moldura
void sidebar(Graphics& g) {
    LinearGradientBrush bg(PointF(0, 0), PointF((REAL)SIDE, (REAL)H), Color(255, 22, 18, 52), Color(255, 10, 24, 48));
    g.FillRectangle(&bg, 0, 0, SIDE, H);
    // aurora
    for (int i = 0; i < 3; ++i) {
        const float x = 60 + 90 * (float)sin(g_time * 0.25 + i * 2.1), y = 420 + 120 * (float)cos(g_time * 0.21 + i * 1.7), r = 170;
        GraphicsPath p; p.AddEllipse(x - r, y - r, r * 2, r * 2);
        PathGradientBrush pb(&p); Color cs[1] = {Color(0, 0, 0, 0)};
        pb.SetCenterColor(i == 1 ? Color(60, 0, 194, 255) : Color(60, 124, 92, 255)); int n = 1; pb.SetSurroundColors(cs, &n);
        g.FillPath(&pb, &p);
    }
    logo(g, 30, 34, 42);
    text(g, L"GiraOS", 24, TXT, RectF(84, 34, 180, 30), FontStyleBold);
    text(g, L"Elite 4.8.3 · Setup", 13, DIM, RectF(85, 63, 180, 20));
    auto f = flow();
    float y = 140;
    int cur = 0; for (size_t i = 0; i < f.size(); ++i) if (f[i] == g_page) cur = (int)i;
    for (size_t i = 0; i < f.size(); ++i) {
        const bool now = (int)i == cur, done = (int)i < cur;
        RectF r(18, y, SIDE - 36, 40);
        if (now) { fill_rr(g, r, 12, Color(40, 255, 255, 255)); grad_rr(g, RectF(18, y + 9, 4, 22), 2, ACC1, ACC2); }
        RectF dot(36, y + 10, 20, 20);
        if (done) { grad_rr(g, dot, 10, ACC1, ACC2); Pen p(Color(255, 255, 255, 255), 2); PointF pts[3] = {{41, y + 20}, {44.5f, y + 23.5f}, {51, y + 16}}; g.DrawLines(&p, pts, 3); }
        else { Pen p(now ? ACC2 : Color(255, 80, 88, 120), 2); g.DrawEllipse(&p, dot); }
        text(g, page_name(f[i]), 14.5f, now ? TXT : done ? DIM : FAINT, RectF(68, y + 10, 190, 22), now ? FontStyleBold : FontStyleRegular);
        y += 46;
    }
    if (gs::g_simulacao) { RectF s(22, H - 84, SIDE - 44, 30); fill_rr(g, s, 15, Color(255, 70, 52, 10)); text(g, L"MODO SIMULAÇÃO", 12, WARNC, s, FontStyleBold, StringAlignmentCenter, StringAlignmentCenter); }
    text(g, L"Relatórios: C:\\Program Files\\GiraOS\\Logs", 11.5f, FAINT, RectF(24, H - 44, SIDE - 40, 20));
}

void titlebar(Graphics& g) {
    RectF close(W - 50.f, 8, 36, 30), mn(W - 92.f, 8, 36, 30);
    if (g_hover == Z_CLOSE) fill_rr(g, close, 8, Color(255, 200, 60, 70));
    if (g_hover == Z_MIN) fill_rr(g, mn, 8, CARD_HI);
    Pen p(TXT, 1.6f);
    g.DrawLine(&p, close.X + 13, close.Y + 10, close.X + 23, close.Y + 20); g.DrawLine(&p, close.X + 23, close.Y + 10, close.X + 13, close.Y + 20);
    g.DrawLine(&p, mn.X + 12, mn.Y + 15, mn.X + 24, mn.Y + 15);
    zone(close, Z_CLOSE); zone(mn, Z_MIN);
}

bool can_next() {
    switch (g_page) {
        case P_WELCOME: return true;
        case P_CHECKS: {
            if (!g_checks_done) return false;
            if (gs::g_simulacao) return true;
            for (auto& c : g_checks) if (c.level == 2 && c.blocking) return false;
            return true;
        }
        case P_DISK: return !g_freeing && !g_pending_reboot && (gs::g_simulacao || !disk_too_small());
        case P_SUMMARY: return g_opt.mode != gs::Mode::REPLACE || g_confirm;
        default: return true;
    }
}

void footer(Graphics& g) {
    if (g_page == P_INSTALL) return;
    Pen sep(fa(LINE), 1); g.DrawLine(&sep, (REAL)SIDE, (REAL)(H - FOOT), (REAL)W, (REAL)(H - FOOT));
    const float by = H - FOOT + 18;
    if (g_page == P_DONE) {
        if (g_out.ok && g_opt.mode != gs::Mode::REMOVE && !gs::g_simulacao) button(g, RectF(W - 48 - 190.f, by, 190, 42), L"Reiniciar agora", Z_REBOOT, true);
        button(g, RectF(W - 48 - (g_out.ok && g_opt.mode != gs::Mode::REMOVE && !gs::g_simulacao ? 190 + 12 + 170.f : 170.f), by, 170, 42), L"Abrir relatórios", Z_LOGS, false);
        button(g, RectF(SIDE + 48.f, by, 130, 42), L"Concluir", Z_FINISH, false);
        return;
    }
    const bool first = g_page == P_WELCOME;
    if (!first) button(g, RectF(SIDE + 48.f, by, 130, 42), L"Voltar", Z_BACK, false);
    std::wstring lbl = g_page == P_SUMMARY ? (g_opt.mode == gs::Mode::REMOVE ? L"Remover" : gs::g_simulacao ? L"Simular" : L"Instalar") : L"Continuar";
    button(g, RectF(W - 48 - 170.f, by, 170, 42), lbl, Z_NEXT, true, can_next());
}

void paint(HDC hdc) {
    g_zones.clear();
    Bitmap bmp(W, H, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    SolidBrush bg(BG); g.FillRectangle(&bg, 0, 0, W, H);
    g_fade = 1;
    sidebar(g);
    titlebar(g);
    g_fade = ease((float)((g_time - g_page_t0) / 0.3));
    switch (g_page) {
        case P_WELCOME: page_welcome(g); break;
        case P_CHECKS: page_checks(g); break;
        case P_DISK: page_disk(g); break;
        case P_ACCOUNT: page_account(g); break;
        case P_SUMMARY: page_summary(g); break;
        case P_INSTALL: page_install(g); break;
        case P_DONE: page_done(g); break;
    }
    g_fade = 1;
    footer(g);
    Graphics out(hdc); out.DrawImage(&bmp, 0, 0);
}

// ---------------------------------------------------------------- acoes da interface
bool validate_account() {
    g_opt.fullname = edit_text(0); g_opt.user = edit_text(1); g_opt.host = edit_text(4);
    if (g_opt.user.empty()) g_opt.user = L"admin";
    if (g_opt.host.empty()) g_opt.host = L"giraos-pc";
    const std::wstring p1 = edit_text(2), p2 = edit_text(3);
    auto ok_name = [](const std::wstring& s, size_t mx) { if (s.empty() || s.size() > mx) return false; for (wchar_t c : s) if (!(iswalnum(c) && c < 128) && c != L'-' && c != L'_' && c != L'.') return false; return true; };
    if (!ok_name(g_opt.user, 31)) { g_form_err = L"Usuário: use só letras sem acento, números, '-', '_' ou '.' (até 31)."; return false; }
    if (!ok_name(g_opt.host, 31)) { g_form_err = L"Nome do computador: letras sem acento, números e '-' (até 31)."; return false; }
    if (p1 != p2) { g_form_err = L"As senhas não conferem."; return false; }
    g_opt.password = p1; g_form_err.clear();
    gs::log().info(fmt(L"conta: usuario=%s computador=%s nome=\"%s\" senha=%s teclado=%s fuso=%d min", g_opt.user.c_str(), g_opt.host.c_str(), g_opt.fullname.c_str(),
                       p1.empty() ? L"(sem senha)" : L"(definida; guardada so como PBKDF2)", g_opt.abnt2 ? L"ABNT2" : L"US", g_opt.tz_min));
    return true;
}
void next() {
    if (!can_next()) return;
    auto f = flow();
    size_t i = 0; while (i < f.size() && f[i] != g_page) ++i;
    if (g_page == P_ACCOUNT && !validate_account()) { InvalidateRect(g_wnd, nullptr, FALSE); return; }
    if (g_page == P_WELCOME) {
        gs::log().info(fmt(L"modo escolhido: %s", g_opt.mode == gs::Mode::DUAL ? L"ao lado do Windows" : g_opt.mode == gs::Mode::REPLACE ? L"substituir o Windows" : g_opt.mode == gs::Mode::LIVE_USB ? L"pendrive Live USB" : L"remover"));
        if (g_checks.empty() && !g_checks_done) CloseHandle(CreateThread(nullptr, 0, checks_thread, nullptr, 0, nullptr));
    }
    if (g_page == P_CHECKS) {
        const uint64_t mx = max_data_mb();
        g_opt.data_mb = std::min<uint64_t>(std::max<uint64_t>(gs::REC_DATA_MB, std::min<uint64_t>(g_opt.data_mb, 16000)), mx);
        if (g_opt.data_mb < gs::MIN_DATA_MB) g_opt.data_mb = gs::MIN_DATA_MB;
        gs::log().info(fmt(L"particao GiraOS: limite %llu MB%s, sugerido %llu MB", (unsigned long long)mx, cap_estimated() ? L" (estimado)" : L"", (unsigned long long)g_opt.data_mb));
    }
    if (g_page == P_SUMMARY) {
        g_installing = true;
        gs::log().info(fmt(L"iniciando: data=%llu MB restauracao=%d inicializacao_rapida_off=%d primeiro=%d tarefa=%d simulacao=%d", (unsigned long long)g_opt.data_mb,
                           g_opt.restore_point, g_opt.disable_fast_startup, g_opt.reboot_firmware_first, g_opt.logs_task, (int)gs::g_simulacao));
        go(P_INSTALL);
        CloseHandle(CreateThread(nullptr, 0, install_thread, nullptr, 0, nullptr));
        return;
    }
    if (i + 1 < f.size()) go(f[i + 1]);
}
void back() {
    auto f = flow();
    size_t i = 0; while (i < f.size() && f[i] != g_page) ++i;
    if (i > 0 && g_page != P_INSTALL && g_page != P_DONE) go(f[i - 1]);
}
void set_slider(int mx_px) {
    const float x0 = CX(), w = CW();
    float t = std::clamp((mx_px - x0) / w, 0.f, 1.f);
    const uint64_t mx = max_data_mb(), mn = gs::MIN_DATA_MB;
    const uint64_t step = mx - mn < 8000 ? 64 : 256;
    uint64_t v = mn + (uint64_t)((mx - mn) * t);
    v = (v / step) * step; if (v < mn) v = mn; if (v > mx) v = mx;
    g_opt.data_mb = v;
}
void click(int id, int mx) {
    switch (id) {
        case Z_CLOSE: if (!g_installing) PostMessageW(g_wnd, WM_CLOSE, 0, 0); break;
        case Z_MIN: ShowWindow(g_wnd, SW_MINIMIZE); break;
        case Z_NEXT: next(); break;
        case Z_BACK: back(); break;
        case Z_CARD0: case Z_CARD1: case Z_CARD2: case Z_CARD3: g_opt.mode = (gs::Mode)(id - Z_CARD0); break;
        case Z_SLIDER: g_drag_slider = true; set_slider(mx); SetCapture(g_wnd); break;
        case Z_KB_ABNT: g_opt.abnt2 = true; break;
        case Z_KB_US: g_opt.abnt2 = false; break;
        case Z_TZ0: g_opt.tz_min = -180; break; case Z_TZ1: g_opt.tz_min = -240; break; case Z_TZ2: g_opt.tz_min = -300; break; case Z_TZ3: g_opt.tz_min = -120; break;
        case Z_OPT0: g_opt.restore_point = !g_opt.restore_point; break;
        case Z_OPT1: g_opt.disable_fast_startup = !g_opt.disable_fast_startup; break;
        case Z_OPT2: g_opt.reboot_firmware_first = !g_opt.reboot_firmware_first; break;
        case Z_OPT3: g_opt.logs_task = !g_opt.logs_task; break;
        case Z_OPT4: if (!g_test_machine) gs::g_simulacao = !gs::g_simulacao; break;
        case Z_FREE:
            if (g_freeing) break;
            if (g_m.bkind == gs::BlockKind::SHADOW && !g_test_machine &&
                MessageBoxW(g_wnd, L"Apagar TODOS os pontos de restauração de C:?\n\nO instalador cria um novo ponto depois de reduzir C:.", L"GiraOS Setup", MB_YESNO | MB_ICONWARNING) != IDYES) break;
            if (g_m.bkind == gs::BlockKind::PAGEFILE && !g_test_machine &&
                MessageBoxW(g_wnd, L"O Windows vai reiniciar uma vez sem arquivo de paginação em C:.\n\nO valor original fica guardado e é devolvido ao terminar a instalação (ou ao fechar o Setup). Continuar?", L"GiraOS Setup", MB_YESNO | MB_ICONQUESTION) != IDYES) break;
            if (!g_m.blocker.ok && !g_test_machine &&
                MessageBoxW(g_wnd, L"O Windows não disse o que trava a redução de C:. O Setup vai tentar, nesta ordem, parando assim que couber:\n\n"
                                   L"1. desligar a hibernação (e com ela a Inicialização Rápida; religue depois com powercfg /h on);\n2. recriar o diário do NTFS;\n"
                                   L"3. apagar os pontos de restauração de C: (só se você autorizar na próxima pergunta);\n"
                                   L"4. desligar a paginação por um boot (o PC reinicia uma vez; o valor original volta ao terminar).\n\nContinuar?", L"GiraOS Setup", MB_YESNO | MB_ICONWARNING) != IDYES) break;
            if (!g_m.blocker.ok && !g_test_machine)
                gs::g_sweep_allow_shadows = MessageBoxW(g_wnd, L"Autoriza apagar TODOS os pontos de restauração de C:?\n\nIsso não tem volta. Responda Não para manter os pontos; o Setup tenta as outras causas.",
                                                        L"GiraOS Setup", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
            g_freeing = true; g_free_msg.clear();
            CloseHandle(CreateThread(nullptr, 0, free_thread, nullptr, 0, nullptr));
            break;
        case Z_CONFIRM: g_confirm = !g_confirm; break;
        case Z_EXTEND: g_extend_c = !g_extend_c; break;
        case Z_REBOOT:
            if (gs::g_simulacao || g_test_machine) { gs::log().info(L"[SIMULACAO] reinicio nao executado"); g_free_msg = L"Simulação: o computador não foi reiniciado. Na instalação real ele reinicia e o Setup reabre sozinho."; g_pending_reboot = false; break; }
            gs::log().info(L"reiniciando a pedido do usuario"); gs::run(gs::sys_exe(L"shutdown.exe") + L" /r /t 3 /c \"GiraOS Setup: reiniciando\"", true, 10000); break;
        case Z_LOGS: ShellExecuteW(nullptr, L"open", (gs::program_dir() + L"\\Logs").c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case Z_FINISH: PostMessageW(g_wnd, WM_CLOSE, 0, 0); break;
        case Z_EDIT0: case Z_EDIT1: case Z_EDIT2: case Z_EDIT3: case Z_EDIT4: SetFocus(g_edit[id - Z_EDIT0]); SendMessageW(g_edit[id - Z_EDIT0], EM_SETSEL, 0, -1); break;
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}
int hit(int x, int y) {
    for (auto it = g_zones.rbegin(); it != g_zones.rend(); ++it) if (it->r.Contains((REAL)x, (REAL)y)) return it->id;
    return 0;
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_CREATE: {
            g_edit_font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, g_family.c_str());
            g_edit_brush = CreateSolidBrush(RGB(26, 31, 52));
            for (int i = 0; i < 5; ++i) {
                g_edit[i] = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | (i == 2 || i == 3 ? ES_PASSWORD : 0) | WS_TABSTOP, 0, 0, 10, 10, h, (HMENU)(INT_PTR)(100 + i), g_inst, nullptr);
                SendMessageW(g_edit[i], WM_SETFONT, (WPARAM)g_edit_font, TRUE);
                SendMessageW(g_edit[i], EM_SETLIMITTEXT, i == 0 ? 47 : 63, 0);
            }
            const wchar_t* cue[5] = {L"Ex.: Rafael Gira", L"admin", L"opcional", L"repita a senha", L"giraos-pc"};
            for (int i = 0; i < 5; ++i) SendMessageW(g_edit[i], 0x1501 /*EM_SETCUEBANNER*/, TRUE, (LPARAM)cue[i]);
            layout_edits();
            SetTimer(h, 1, 16, nullptr);
            return 0;
        }
        case WM_CTLCOLOREDIT: SetTextColor((HDC)wp, RGB(236, 239, 250)); SetBkColor((HDC)wp, RGB(26, 31, 52)); return (LRESULT)g_edit_brush;
        case WM_COMMAND: if (HIWORD(wp) == EN_CHANGE || HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_TIMER: {
            static LARGE_INTEGER f0{}, fq{};
            if (!fq.QuadPart) { QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&f0); }
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            g_time = (double)(now.QuadPart - f0.QuadPart) / (double)fq.QuadPart;
            RECT r{0, 0, W, H};
            if (g_page != P_ACCOUNT) InvalidateRect(h, &r, FALSE);
            else if (g_time - g_page_t0 < 0.5) InvalidateRect(h, &r, FALSE);
            return 0;
        }
        case WM_APP_CHECK: case WM_APP_PROG: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_APP_DONE: g_installing = false; g_done = true; g_done_t0 = g_time; go(P_DONE); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
            paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_NCHITTEST: {
            LRESULT r = DefWindowProcW(h, m, wp, lp);
            if (r == HTCLIENT) {
                POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(h, &p);
                if (p.y < TOP && !hit(p.x, p.y)) return HTCAPTION;
            }
            return r;
        }
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            if (g_drag_slider) { set_slider(x); InvalidateRect(h, nullptr, FALSE); return 0; }
            const int nh = hit(x, y);
            if (nh != g_hover) { g_hover = nh; InvalidateRect(h, nullptr, FALSE); }
            SetCursor(LoadCursor(nullptr, nh ? IDC_HAND : IDC_ARROW));
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE: g_hover = 0; InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) return TRUE; break;
        case WM_LBUTTONDOWN: { SetFocus(h); g_press = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); if (g_press == Z_SLIDER) click(Z_SLIDER, GET_X_LPARAM(lp)); InvalidateRect(h, nullptr, FALSE); return 0; }
        case WM_LBUTTONUP: {
            if (g_drag_slider) { g_drag_slider = false; ReleaseCapture(); g_press = 0; return 0; }
            const int id = hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (id && id == g_press) click(id, GET_X_LPARAM(lp));
            g_press = 0; InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN: if (wp == VK_RETURN) next(); else if (wp == VK_ESCAPE) back(); InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_CLOSE: if (g_installing) { MessageBeep(MB_ICONWARNING); return 0; } DestroyWindow(h); return 0;
        case WM_APP_FREED: {
            if (!wp && g_opt.data_mb > max_data_mb()) g_opt.data_mb = max_data_mb();
            for (auto& c : gs::eval_disk(g_m)) gs::log().info(L"  " + c.name + L": " + c.detail);
            gs::log().info(L"apos liberar espaco: " + g_free_msg);
            InvalidateRect(h, nullptr, FALSE); return 0;
        }
        case WM_DESTROY:
            // paginacao desligada para a reducao: devolve ao fechar, a menos que o usuario va reiniciar para continuar
            if (!g_pending_reboot && !g_test_machine) gs::pagefile_restore();
            gs::log().info(L"Setup encerrado"); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

// Edits: Enter avanca, Tab circula
WNDPROC g_edit_proc = nullptr;
LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN && wp == VK_RETURN) { next(); return 0; }
    if (m == WM_KEYDOWN && wp == VK_TAB) { int i = 0; while (i < 5 && g_edit[i] != h) ++i; SetFocus(g_edit[(i + (GetKeyState(VK_SHIFT) < 0 ? 4 : 1)) % 5]); InvalidateRect(g_wnd, nullptr, FALSE); return 0; }
    if (m == WM_CHAR && (wp == VK_RETURN || wp == VK_TAB)) return 0;
    return CallWindowProcW(g_edit_proc, h, m, wp, lp);
}

void pick_font() {
    const wchar_t* cands[] = {L"Segoe UI Variable Text", L"Segoe UI", L"Noto Sans", L"DejaVu Sans", L"Tahoma"};
    for (auto c : cands) { FontFamily f(c); if (f.IsAvailable()) { g_family = c; return; } }
}

int autoteste() {
    // vetores conhecidos (RFC 6234 / RFC 7914) + compatibilidade com o formato do GiraOS
    std::wstring out; int fails = 0;
    auto ck = [&](bool c, const wchar_t* n) { out += fmt(L"%s %s\n", c ? L"OK   " : L"FALHA", n); if (!c) ++fails; };
    uint8_t h[32]; gs::Sha256::hash("abc", 3, h);
    ck(gs::hex(h, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", L"SHA-256(\"abc\")");
    uint8_t dk[64]; gs::pbkdf2("passwd", (const uint8_t*)"salt", 4, 1, dk, 64);
    ck(gs::hex(dk, 8) == "55ac046e56e3089f", L"PBKDF2-HMAC-SHA256 RFC 7914 (passwd/salt/1)");
    gs::pbkdf2("Password", (const uint8_t*)"NaCl", 4, 80000, dk, 64);
    ck(gs::hex(dk, 8) == "4ddcd8f60b98be21", L"PBKDF2-HMAC-SHA256 RFC 7914 (Password/NaCl/80000)");
    std::string rec = gs::password_record(L"flamengo-Ceu-Azul-77");
    // password_record() usa iter=310000 (minimo OWASP, com clamp em acoes.hpp:61-63):
    // "pbkdf2-sha256$" (14) + "310000" (6) + "$" (1) + sal hex (32) + "$" (1) + chave hex (64) = 118.
    ck(rec.rfind("pbkdf2-sha256$310000$", 0) == 0 && rec.size() == 21 + 32 + 1 + 64, L"registro de senha no formato do GiraOS");
    std::vector<uint8_t> efi; std::wstring from;
    const bool have = gs::load_efi(efi, from);
    ck(have && gs::efi_valid(efi), (L"carregador UEFI embutido valido (" + from + L")").c_str());
    std::vector<uint8_t> bad(efi.begin(), efi.end()); if (bad.size() > 0x40) bad[0] = 'X';
    ck(!gs::efi_valid(bad), L"carregador corrompido recusado");
    gs::Options o; o.user = L"ana"; o.host = L"pc-ana"; o.password = L"x"; o.tz_min = -180;
    std::string cfg = gs::cfg_text(o, L"0A1B2C3D-0000-1111-2222-333344445555", false);
    ck(cfg.find("dualboot=1\n") != std::string::npos && cfg.find("dados=0A1B2C3D-0000-1111-2222-333344445555\n") != std::string::npos && cfg.find("usuario=ana\n") != std::string::npos &&
           cfg.find("instalador=1") == std::string::npos, L"giraos.cfg (dual boot) com dados=GUID");
    ck(gs::cfg_text(o, L"", true).find("instalador=1\n") != std::string::npos, L"giraos.cfg (substituir) com instalador=1");
    ck(gs::bcd_guid(L"A entrada foi copiada com êxito para {1b2c3d4e-0000-1111-2222-333344445555}.") == L"{1b2c3d4e-0000-1111-2222-333344445555}", L"GUID do bcdedit (pt-BR)");
    ck(gs::bcd_guid(L"The entry was successfully copied to {abcdefab-0000-1111-2222-333344445555}.") == L"{abcdefab-0000-1111-2222-333344445555}", L"GUID do bcdedit (en-US)");
    GUID g{0x01234567, 0x89AB, 0xCDEF, {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF}};
    ck(gs::guid_text(g) == L"01234567-89AB-CDEF-0123-456789ABCDEF", L"GUID em texto igual ao formato do carregador");
    // relatorio real do Inspiron 5558 (diskpart em pt-BR) e outros idiomas
    ck(gs::parse_querymax(L"O número máximo de bytes recuperáveis é: 1538 MB") == 1538ull * 1048576ull, L"querymax pt-BR (relatório real: 1538 MB)");
    ck(gs::parse_querymax(L"The maximum number of reclaimable bytes is:  1538 MB") == 1538ull * 1048576ull, L"querymax en-US");
    ck(gs::parse_querymax(L"O número máximo de bytes recuperáveis é:   12 GB (12345 MB)") == 12345ull * 1048576ull, L"querymax com (N MB)");
    ck(gs::parse_querymax(L"El número máximo de bytes que se pueden reclamar es: 1538 MB") == 1538ull * 1048576ull, L"querymax es-ES");
    ck(gs::parse_querymax(L"O número máximo de bytes recuperáveis é: 1.538 MB") == 1538ull * 1048576ull, L"querymax com separador de milhar");
    ck(gs::parse_querymax(L"DiskPart encontrou um erro: Acesso negado.") == 0, L"querymax sem número = 0 (não inventa)");
    {
        const std::wstring xml = L"<Event><System><Provider Name='Microsoft-Windows-Defrag'/><EventID>259</EventID></System><EventData>"
            L"<Data>C:</Data><Data>\\pagefile.sys::$DATA</Data><Data>0x1b7f3ff</Data><Data>0xa9e3d1</Data><Data>P---D</Data><Data>1</Data></EventData></Event>";
        gs::Blocker b = gs::parse_defrag259(xml);
        ck(b.ok && b.file == L"\\pagefile.sys::$DATA" && gs::classify_blocker(b.file) == gs::BlockKind::PAGEFILE, L"evento 259 do Desfragmentador: arquivo que trava");
    }
    ck(gs::classify_blocker(L"\\hiberfil.sys::$DATA") == gs::BlockKind::HIBERFIL && gs::classify_blocker(L"\\$Extend\\$UsnJrnl:$J:$DATA") == gs::BlockKind::USN &&
       gs::classify_blocker(L"\\System Volume Information\\{3808876b-c176-4e48-b7ae-04046e6cc752}") == gs::BlockKind::SHADOW &&
       gs::classify_blocker(L"\\$MFT::$DATA") == gs::BlockKind::MFT, L"classificação de bloqueios (hiberfil/USN/sombra/MFT)");
    {
        gs::Battery b = gs::parse_battery_xml(L"<BatteryReport><Batteries><Battery><Id>DELL 1KFH3</Id><Manufacturer>SMP</Manufacturer><Chemistry>LION</Chemistry>"
                                              L"<DesignCapacity>43000</DesignCapacity><FullChargeCapacity>21500</FullChargeCapacity><CycleCount>312</CycleCount></Battery></Batteries></BatteryReport>");
        ck(b.ok && b.design == 43000 && b.full == 21500 && b.cycles == 312, L"relatório de bateria do powercfg (saúde 50%)");
    }
    {
        gs::Machine m; gs::fake_inspiron5558(m); m.efi_ref.assign(8358912, 0);
        const uint64_t cap = gs::data_capacity_mb(m);
        auto d = gs::eval_disk(m);
        bool warn = false, esp_ok = false; for (auto& c : d) { if (c.name == L"Redução de C: permitida" && c.level == 1 && gs::has(c.detail, L"paginação")) warn = true; if (c.name == L"Partição EFI (ESP)" && c.level == 0) esp_ok = true; }
        ck(cap == 1410 && warn && esp_ok, fmt(L"Inspiron 5558 real: GiraOS cabe com %llu MB, aviso nomeia a paginação, ESP com espaço", (unsigned long long)cap).c_str());
    }
    out += fmt(L"%s (%d falha(s))\n", fails ? L"FALHOU" : L"TUDO OK", fails);
    if (FILE* f = _wfopen((gs::exe_dir() + L"\\autoteste.txt").c_str(), L"wb")) { std::string u = gs::utf8(out); fwrite(u.data(), 1, u.size(), f); fclose(f); }
    return fails;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmd, int) {
    g_inst = inst;
    const std::wstring args = cmd ? cmd : L"";
    if (gs::has(args, L"--copiar-logs")) return gs::copy_logs() >= 0 ? 0 : 1;
    if (gs::has(args, L"--autoteste")) return autoteste();
    if (gs::has(args, L"--gerar-cfg=")) {   // teste de ponta a ponta: gera o giraos.cfg exatamente como a instalacao real
        const size_t p = args.find(L"--gerar-cfg=") + 12;
        std::wstring guid = args.substr(p, 36);
        gs::Options o; o.user = L"rafael"; o.host = L"inspiron-5558"; o.fullname = L"Rafael Gira"; o.password = L"GiraSetup-Windows-2026"; o.tz_min = -180;
        std::string cfg = gs::cfg_text(o, guid, false);
        FILE* f = _wfopen((gs::exe_dir() + L"\\teste-giraos.cfg").c_str(), L"wb"); if (!f) return 1;
        fwrite(cfg.data(), 1, cfg.size(), f); fclose(f); return 0;
    }
    gs::g_simulacao = gs::has(args, L"--simulacao");
    g_test_machine = gs::has(args, L"--maquina-teste=inspiron5558");
    if (g_test_machine) { gs::fake_inspiron5558(g_m); gs::g_simulacao = true; }
    g_sim_cli = gs::g_simulacao;
    const bool resume = gs::has(args, L"--retomar");
    SetProcessDPIAware();
    InitializeCriticalSection(&g_cs);
    GdiplusStartupInput gi; GdiplusStartup(&g_gdip, &gi, nullptr);
    pick_font();

    gs::log().open(gs::program_dir() + L"\\Logs", L"instalador-windows");
    {
        SYSTEMTIME t; GetLocalTime(&t);
        gs::log().raw(fmt(L"# GiraOS Setup para Windows — relatorio detalhado\n\n- Versao do Setup: 4.8.3\n- Inicio: %04d-%02d-%02d %02d:%02d:%02d\n- Executavel: %s\n- Argumentos: %s\n- Simulacao: %s\n- Windows: %s\n- Fonte da interface: %s\n\n## Linha do tempo\n\n",
                          t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, gs::exe_path().c_str(), args.empty() ? L"(nenhum)" : args.c_str(),
                          g_test_machine ? L"sim (maquina de teste Inspiron 5558; nada e consultado nem alterado)" : gs::g_simulacao ? L"sim (linha de comando)" : L"nao na abertura (a caixa 'Modo simulacao' do Resumo vale para a instalacao; o resultado final informa o modo usado)",
                          gs::windows_version().c_str(), g_family.c_str()));
    }
    if (resume) {
        gs::log().info(L"retomando apos reiniciar (paginacao de C: desligada para liberar a reducao)");
        gs::run(gs::sys_exe(L"schtasks.exe") + L" /Delete /F /TN \"GiraOS\\Retomar instalacao\"", true, 30000);
    }
    const wchar_t* BIOS = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    MEMORYSTATUSEX ms{sizeof ms}; GlobalMemoryStatusEx(&ms);
    {
        std::wstring mk = gs::reg_str(HKEY_LOCAL_MACHINE, BIOS, L"SystemManufacturer"), pr = gs::reg_str(HKEY_LOCAL_MACHINE, BIOS, L"SystemProductName");
        std::wstring cpu = gs::reg_str(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
        std::wstring pc = mk.empty() && pr.empty() ? L"computador não identificado" : mk + (mk.empty() ? L"" : L" ") + pr;
        if (g_test_machine) pc = L"MÁQUINA DE TESTE: Dell Inc. Inspiron 5558 (relatório real)", cpu = g_m.cpu;
        g_quick_machine = L"Detectado: " + pc + (cpu.empty() ? L"" : L" · " + cpu) + L" · " + gs::gb(ms.ullTotalPhys) + L" de RAM";
    }
    gs::log().info(g_quick_machine);

    WNDCLASSEXW wc{sizeof wc}; wc.style = CS_DROPSHADOW; wc.lpfnWndProc = wndproc; wc.hInstance = inst; wc.lpszClassName = L"GiraOSSetup";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION); wc.hIconSm = wc.hIcon; // "APP" era o icone do setup.rc (giraos.ico, inexistente na arvore); usa o icone padrao do Windows.
    RegisterClassExW(&wc);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - W) / 2, sy = (GetSystemMetrics(SM_CYSCREEN) - H) / 2;
    g_wnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"GiraOS Setup", WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN, sx, sy, W, H, nullptr, nullptr, inst, nullptr);
    DWORD corner = 2; DwmSetWindowAttribute(g_wnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner);
    BOOL dark = TRUE; DwmSetWindowAttribute(g_wnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
    for (HWND e : g_edit) g_edit_proc = (WNDPROC)SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    ShowWindow(g_wnd, SW_SHOW);
    UpdateWindow(g_wnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    GdiplusShutdown(g_gdip);
    return 0;
}
