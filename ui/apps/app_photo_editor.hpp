#pragma once
// Editor de Foto — interface sobria estilo Lightroom para o GiraOS.
//
// Layout (cores neutras, sem enfeite): barra superior com o nome do arquivo
// e as acoes principais; painel esquerdo com predefinicoes e historico;
// area central com a foto, histograma e comparacao antes/depois; painel
// direito com os ajustes da aba ativa. O mouse pinta mascaras de pincel e
// arrasta pontos da curva; o teclado cobre o resto.
//
// Atalhos: B antes/depois · Ctrl+Z desfazer · Ctrl+Y refazer · A tom
// automatico · 1..6 troca de aba · + / - zoom · 0 ajustar a janela ·
// E exportar PNG · U ampliar 2x (pipeline classico, ver upscale.hpp) ·
// R corrigir olhos vermelhos (automatico) · Esc fecha o painel de retoque.
//
// INTEGRACAO (o que falta ligar, ver INTEGRACAO.md):
//   * desktop.hpp: registrar o app (WIN_PHOTO_EDITOR = 24, WIN_COUNT = 25)
//     e abrir ".fotoedit" e imagens com ele; o Shell ganha o comando
//     `foto [arquivo]` / `photo [arquivo]`.
//   * O id da janela vem do enum WinId em ui/app_base.hpp (fonte unica);
//     o antigo id local (= 23) foi removido na integracao
//     v2.1 (ele colidia com WIN_VEDITOR = 23 — ver DECISOES.md).
//   * Exportacao: PNG via img::encode_png (existe); JPEG de saida depende
//     de um codificador JPEG — pendente (hoje so decodificacao).
#include "../app_base.hpp"
#include "../../kernel/media/studio_color.hpp"
#include "../../kernel/image.hpp"
#include "../../kernel/kmath.hpp"
#include "../../kernel/photo/editor2.hpp"
#include "../../kernel/photo/upscale.hpp"
#include "../../kernel/photo/heal.hpp"
#include "../../kernel/photo/ciencia26.hpp"
#include "../../kernel/photo/jpeg.hpp"

class PhotoEditorApp final : public App {
public:
    enum Panel : uint8_t { P_BASIC = 0, P_CURVE, P_HSL, P_LAYERS, P_HISTORY, P_DETAIL };
    enum Tool : uint8_t { T_NONE = 0, T_BRUSH, T_HEAL, T_REDEYE };

    enum : int32_t {
        C_TAB = 1, C_COMPARE = 20, C_UNDO, C_REDO, C_RESET, C_AUTO_TONE, C_EXPORT, C_ZOOM_IN, C_ZOOM_OUT, C_ZOOM_FIT,
        C_UPSCALE2, C_UPSCALE4, C_HEAL_APPLY, C_HEAL_CLEAR, C_REDEYE_AUTO, C_LAYER_ADD, C_LAYER_DEL, C_LAYER_UP, C_LAYER_DOWN,
        C_TOOL_NONE, C_TOOL_BRUSH, C_TOOL_HEAL, C_TOOL_REDEYE,
        C_CLAHE, C_AWB, C_HEAL_TEX, C_EXPORT_JPG, C_OPEN_FILES,
        C_SL = 100, C_SLR = 200, C_HSL = 300, C_PRESET = 500, C_HIST = 600, C_LAYER = 700, C_BLEND = 800,
        C_CURVE_DRAG = 900, C_CURVE_S = 901, C_CURVE_RESET = 902
    };

    ~PhotoEditorApp() { release_buffers(); ed_.release(); px_clear(); }

    bool open_node(int node) override {
        OmniFS& fs = *env_.fs;
        if (!fs.is_valid(node) || fs.node(node).is_dir) return false;
        const OmniNode& n = fs.node(node);
        if (!img::is_image_name(n.name)) return false;
        const char* err = nullptr;
        img::Image im;
        if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), im, &err)) {
            char msg[128] = "Não foi possível abrir ";
            kstd::strcat_safe(msg, n.name, sizeof(msg));
            kstd::strcat_safe(msg, ": ", sizeof(msg));
            kstd::strcat_safe(msg, err ? err : "arquivo inválido", sizeof(msg));
            kstd::strcpy_safe(error_, msg, sizeof(error_));
            set_status(src_.px ? "Falha ao abrir nova foto; foto anterior mantida." : msg);
            if (env_.desk) env_.desk->notify("Editor de Foto", msg, Tone::ERR);
            redraw();
            return true;
        }
        if (!open_image(im)) {
            im.release();
            return true;
        }
        node_ = node;
        kstd::strcpy_safe(title_, n.name, sizeof(title_));
        return true;
    }

    // Abre uma imagem ja decodificada (usado pelo visualizador e pelo upscale).
    // Se a nova imagem falhar, exibe aviso claro e preserva a foto anterior.
    bool open_image(img::Image& im) {
        if (!im.px || im.w <= 0 || im.h <= 0) {
            kstd::strcpy_safe(error_, "Não foi possível abrir a foto: imagem vazia ou inválida.", sizeof(error_));
            set_status(src_.px ? "Falha ao abrir nova foto; foto anterior mantida." : error_);
            if (env_.desk) env_.desk->notify("Editor de Foto", error_, Tone::ERR);
            redraw();
            return false;
        }
        int32_t pw = im.w, ph = im.h;
        int32_t longest = pw > ph ? pw : ph;
        if (longest > 1600) { pw = pw * 1600 / longest; ph = ph * 1600 / longest; }
        // Testa preparacao da previa antes de descartar a foto atual.
        size_t pn = static_cast<size_t>(pw) * static_cast<size_t>(ph);
        uint32_t* new_prev = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * pn));
        uint32_t* new_before = new_prev ? static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * pn)) : nullptr;
        uint8_t* new_mask = new_before ? static_cast<uint8_t*>(kmalloc(static_cast<size_t>(im.w) * static_cast<size_t>(im.h))) : nullptr;
        if (!new_prev || !new_before || !new_mask) {
            if (new_prev) kfree(new_prev);
            if (new_before) kfree(new_before);
            if (new_mask) kfree(new_mask);
            kstd::strcpy_safe(error_, "Memória insuficiente para abrir a prévia da foto.", sizeof(error_));
            set_status(src_.px ? "Memória insuficiente para nova foto; foto anterior mantida." : error_);
            if (env_.desk) env_.desk->notify("Editor de Foto", error_, Tone::ERR);
            redraw();
            return false;
        }
        for (size_t i = 0, m = static_cast<size_t>(im.w) * static_cast<size_t>(im.h); i < m; ++i) new_mask[i] = 0;
        if (!ed_.set_source(im, pw, ph)) {
            kfree(new_prev); kfree(new_before); kfree(new_mask);
            if (src_.px) ed_.set_source(src_, prev_w_, prev_h_);
            kstd::strcpy_safe(error_, "Memória insuficiente para a prévia.", sizeof(error_));
            set_status(src_.px ? "Memória insuficiente para nova foto; foto anterior mantida." : error_);
            if (env_.desk) env_.desk->notify("Editor de Foto", error_, Tone::ERR);
            redraw();
            return false;
        }
        src_.release();
        src_ = im;   // toma posse dos pixels
        px_clear();
        release_buffers();
        prev_ = new_prev; before_ = new_before; heal_mask_ = new_mask;
        prev_w_ = pw; prev_h_ = ph; prev_n_ = pn;
        ed_.push_history();
        zoom_ = 100; fit_ = true; pan_x_ = pan_y_ = 0;
        compare_ = false; panel_ = P_BASIC; tool_ = T_NONE; sel_layer_ = -1; sel_preset_ = -1;
        error_[0] = 0;
        dirty_ = true;
        redraw();
        return true;
    }

    const photoed::Editor& editor() const { return ed_; }
    const img::Image& source() const { return src_; }
    int32_t preview_w() const { return prev_w_; }
    int32_t preview_h() const { return prev_h_; }
    Panel panel() const { return panel_; }
    bool comparing() const { return compare_; }
    int zoom() const { return zoom_; }
    const char* status() const { return status_; }
    const char* error() const { return error_; }
    const lume::Histogram& histogram() const { return hist_; }

    // Tom automatico (heuristica; ver photoed::Editor::suggest_auto_tone).
    void auto_tone() {
        if (!src_.px) return;
        ed_.push_history();
        if (ed_.suggest_auto_tone()) { set_status("Tom automático aplicado."); dirty_ = true; }
        redraw();
    }
    studio_color::FotoEditDoc fotoedit_{};
    bool load_fotoedit(const char* txt, size_t len) {
        if (!studio_color::parse_fotoedit(txt, len, fotoedit_)) return false;
        set_status("Projeto .fotoedit carregado");
        redraw();
        return true;
    }
    size_t save_fotoedit(char* out, size_t cap) const {
        return studio_color::serialize_fotoedit(fotoedit_, out, cap);
    }
    const studio_color::FotoEditDoc& fotoedit() const { return fotoedit_; }
    studio_color::FotoEditDoc& fotoedit() { return fotoedit_; }

    void apply_preset(int i) {
        if (!src_.px || i < 0 || i >= photoed::BUILTIN_PRESETS) return;
        ed_.push_history();
        photoed::builtin_preset(i, ed_.base(), ed_.curves(), ed_.hsl(), clarity_tmp_, dehaze_tmp_);
        ed_.set_clarity(clarity_tmp_);
        ed_.set_dehaze(dehaze_tmp_);
        sel_preset_ = i;
        set_status(photoed::builtin_preset_desc(i));
        dirty_ = true;
        redraw();
    }
    // Desfazer/refazer: parametros (texto, no Editor) + pixels das operacoes
    // destrutivas (retoque, olhos vermelhos, CLAHE, branco), guardados como
    // instantaneos marcados com a profundidade do historico em que nasceram.
    void undo() {
        int d = ed_.history().undo_depth();
        bool px = np_ && past_[np_ - 1].depth == d;
        if (!ed_.undo()) return;
        if (px) { Snap s = past_[--np_]; swap_src(s.im); push_snap(fut_, nf_, s.im, d); ed_.set_source(src_, prev_w_, prev_h_); }
        dirty_ = true; set_status(px ? "Desfeito (pixels restaurados)." : "Desfeito."); redraw();
    }
    void redo() {
        if (!ed_.redo()) return;
        int d = ed_.history().undo_depth();
        bool px = nf_ && fut_[nf_ - 1].depth == d;
        if (px) { Snap s = fut_[--nf_]; swap_src(s.im); push_snap(past_, np_, s.im, d); ed_.set_source(src_, prev_w_, prev_h_); }
        dirty_ = true; set_status("Refeito."); redraw();
    }
    int pixel_undo_depth() const { return np_; }

    // ---- v2.6: ferramentas cientificas (kernel/photo/ciencia26.hpp)
    bool apply_clahe() {
        if (!src_.px) return false;
        begin_pixel_op();
        if (!ciencia::clahe(src_, 8, 2.5f, 0.85f)) { set_status("Contraste local: memória insuficiente."); return false; }
        end_pixel_op("Contraste local aplicado na luminância.");
        return true;
    }
    bool apply_awb() {
        if (!src_.px) return false;
        ciencia::Ganhos g = ciencia::estimar_branco(src_, 1);
        if (!g.ok) g = ciencia::estimar_branco(src_, 0);
        if (!g.ok) { set_status("Balanço de branco: imagem sem informação suficiente."); redraw(); return false; }
        begin_pixel_op();
        ciencia::aplicar_branco(src_, g);
        char m[112] = "Balanço de branco aplicado: ganhos R ";
        cat_fix(m, g.r); kstd::strcat_safe(m, "  B ", sizeof(m)); cat_fix(m, g.b);
        end_pixel_op(m);
        return true;
    }
    bool apply_heal_texture() {
        if (!src_.px || !heal_mask_) return false;
        bool any = false; for (size_t i = 0, n = static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h); i < n && !any; ++i) any = heal_mask_[i];
        if (!any) { set_status("Retoque por textura: pinte a área primeiro (Pincel de retoque)."); redraw(); return false; }
        begin_pixel_op();
        int nb = ciencia::inpaint_exemplar(src_, heal_mask_, 9, 48);
        clear_heal_mask();
        char m[96] = "Textura reconstruída: ";
        kstd::cat_u64(m, static_cast<uint64_t>(nb), sizeof(m)); kstd::strcat_safe(m, " blocos.", sizeof(m));
        end_pixel_op(m);
        return nb > 0;
    }
    // Exporta em RESOLUCAO TOTAL (nao a previa) para /disco/Imagens.
    bool export_file(bool as_jpeg) {
        if (!src_.px || !env_.fs) return false;
        kbuf s; ed_.serialize(s);
        void* mem = kmalloc(sizeof(photoed::Editor));
        if (!mem) { s.release(); set_status("Exportar: memória insuficiente."); redraw(); return false; }
        photoed::Editor* full = new (mem) photoed::Editor();
        uint32_t* out = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h) * 4));
        bool ok = out && full->set_source(src_, src_.w, src_.h) && full->parse(s.data, s.size) && full->render(out);
        s.release();
        kbuf enc;
        if (ok) ok = as_jpeg ? jpeg::encode(out, src_.w, src_.h, 92, enc) : img::encode_png(out, src_.w, src_.h, enc);
        if (out) kfree(out);
        full->release(); full->~Editor(); kfree(mem);
        if (!ok) { enc.release(); set_status("Exportar: falhou (memória)."); redraw(); return false; }
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/Imagens");
        char base[48]; kstd::strcpy_safe(base, title_[0] ? title_ : "foto", sizeof(base));
        for (int i = static_cast<int>(kstd::strlen(base)) - 1; i > 0; --i) if (base[i] == '.') { base[i] = 0; break; }
        char name[72];
        for (uint32_t i = 1; i < 1000; ++i) {
            kstd::strcpy_safe(name, base, sizeof(name)); kstd::strcat_safe(name, "-editada", sizeof(name));
            if (i > 1) { kstd::strcat_safe(name, "-", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); }
            kstd::strcat_safe(name, as_jpeg ? ".jpg" : ".png", sizeof(name));
            if (fs.find_child(dir, name) < 0) break;
        }
        int f = dir >= 0 ? fs.create_bin(dir, name, false, enc.data, enc.size) : -1;
        size_t sz = enc.size; enc.release();
        if (f < 0) { set_status("Exportar: sem espaço na pasta Imagens."); redraw(); return false; }
        persist_to_boot_volume(fs, env_.info, f);
        char m[128] = "Salvo em /disco/Imagens/"; kstd::strcat_safe(m, name, sizeof(m));
        kstd::strcat_safe(m, " (", sizeof(m)); kstd::cat_u64(m, sz / 1024, sizeof(m)); kstd::strcat_safe(m, " KB)", sizeof(m));
        set_status(m);
        if (env_.desk) env_.desk->notify("Editor de Fotos", m, Tone::OK);
        redraw();
        return true;
    }
    void reset_all() {
        if (!src_.px) return;
        ed_.push_history();
        ed_.base() = lume::Params{};
        ed_.curves() = photoed::CurvesRGB{};
        ed_.hsl() = photoed::Hsl{};
        ed_.set_clarity(0); ed_.set_dehaze(0);
        dirty_ = true; set_status("Ajustes zerados."); redraw();
    }

    // Upscaling classico 2x/4x (NAO e IA treinada; ver upscale.hpp): amplia
    // a imagem original e reabre o resultado como nova fonte de edicao.
    // O arquivo original no disco nao e alterado.
    bool upscale_current(int factor) {
        if (!src_.px || (factor != 2 && factor != 4)) return false;
        upscale::Options opt;
        opt.factor = factor;
        img::Image out;
        if (!upscale::upscale(src_, opt, out)) { set_status("Ampliação falhou (memória ou tamanho)."); return false; }
        char msg[96] = "Ampliado ";
        kstd::cat_u64(msg, static_cast<uint64_t>(factor), sizeof(msg));
        kstd::strcat_safe(msg, "x (ampliação clássica): ", sizeof(msg));
        kstd::cat_u64(msg, static_cast<uint64_t>(out.w), sizeof(msg));
        kstd::strcat_safe(msg, " x ", sizeof(msg));
        kstd::cat_u64(msg, static_cast<uint64_t>(out.h), sizeof(msg));
        open_image(out);
        set_status(msg);
        return true;
    }

    // Retoque: aplica o inpainting na mascara pintada com o pincel de retoque.
    // A fonte e atualizada sem zerar o historico de ajustes.
    bool apply_heal() {
        if (!src_.px || !heal_mask_) return false;
        img::Image work;
        const char* err = nullptr;
        if (!img::alloc(work, src_.w, src_.h, &err)) return false;
        for (size_t i = 0, n = static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h); i < n; ++i) work.px[i] = src_.px[i];
        if (!heal::inpaint(work, heal_mask_, 8)) { work.release(); set_status("Retoque falhou."); return false; }
        ed_.push_history();
        push_snap(past_, np_, src_, ed_.history().undo_depth()); clear_future();   // o original vira instantaneo
        src_ = work;
        ed_.set_source(src_, prev_w_, prev_h_);
        alloc_buffers();
        dirty_ = true;
        set_status("Mancha removida (suavização por difusão).");
        redraw();
        return true;
    }
    void clear_heal_mask() {
        if (heal_mask_) for (size_t i = 0, n = static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h); i < n; ++i) heal_mask_[i] = 0;
    }
    int redeye_auto() {
        if (!src_.px) return 0;
        begin_pixel_op();
        int n = heal::fix_red_eye_auto(src_);
        ed_.set_source(src_, prev_w_, prev_h_);
        dirty_ = true;
        char msg[64] = "Olhos vermelhos: ";
        kstd::cat_u64(msg, static_cast<uint64_t>(n), sizeof(msg));
        kstd::strcat_safe(msg, n == 1 ? " região corrigida." : " regiões corrigidas.", sizeof(msg));
        set_status(msg);
        redraw();
        return n;
    }

    // Exporta a previa renderizada como PNG (mesmo tamanho da previa).
    // O JPEG de saida esta pendente (nao ha codificador JPEG no kernel).
    bool export_png(kbuf& out) {
        if (!src_.px || !prev_) return false;
        render_preview();
        return img::encode_png(prev_, prev_w_, prev_h_, out);
    }

    bool key(const InputEvent& ev) override {
        if (!src_.px) return false;
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        if (ev.key == Key::CHAR && ctrl && (ev.cp == 'z' || ev.cp == 'Z')) { undo(); return true; }
        if (ev.key == Key::CHAR && ctrl && (ev.cp == 'y' || ev.cp == 'Y')) { redo(); return true; }
        if (ev.key != Key::CHAR) return false;
        switch (ev.cp) {
            case 'b': case 'B': compare_ = !compare_; redraw(); return true;
            case 'a': case 'A': auto_tone(); return true;
            case 'e': case 'E': export_file(true); return true;
            case 'u': case 'U': upscale_current(2); return true;
            case 'r': case 'R': redeye_auto(); return true;
            case '+': case '=': set_zoom(zoom_ + 25); return true;
            case '-': case '_': set_zoom(zoom_ - 25); return true;
            case '0': fit_ = true; zoom_ = 100; pan_x_ = pan_y_ = 0; redraw(); return true;
            case '1': panel_ = P_BASIC; redraw(); return true;
            case '2': panel_ = P_CURVE; redraw(); return true;
            case '3': panel_ = P_HSL; redraw(); return true;
            case '4': panel_ = P_LAYERS; redraw(); return true;
            case '5': panel_ = P_HISTORY; redraw(); return true;
            case '6': panel_ = P_DETAIL; redraw(); return true;
            default: return false;
        }
    }

    void wheel(int32_t delta) override {
        if (!src_.px) return;
        set_zoom(zoom_ + (delta > 0 ? 25 : -25));
    }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        bool repeat = held_ == ctrl;
        held_ = ctrl;
        if (ctrl >= C_TAB && ctrl < C_TAB + 6) { panel_ = static_cast<Panel>(ctrl - C_TAB); rscroll_ = 0; redraw(); return; }
        if (ctrl >= C_SL && ctrl < C_SL + NSL) { if (!repeat) { ed_.push_history(); dragging_ = true; } slider_set(ctrl - C_SL, mx); return; }
        if (ctrl >= C_SLR && ctrl < C_SLR + NSL) { if (!repeat) ed_.push_history(); slider_reset(ctrl - C_SLR); return; }
        if (ctrl >= C_HSL && ctrl < C_HSL + 24) { if (!repeat) { ed_.push_history(); dragging_ = true; } hsl_slider_set(ctrl - C_HSL, mx); return; }
        if (ctrl == C_CURVE_DRAG) { if (!repeat) { ed_.push_history(); dragging_ = true; } curve_drag(mx, my); return; }
        if (ctrl == C_CURVE_S) {
            if (repeat) return;
            ed_.push_history();
            photoed::Curve& c = ed_.curves().master;
            c.n = 3; c.x[0] = 0; c.y[0] = 0; c.x[1] = 0.25f; c.y[1] = 0.18f; c.x[2] = 1; c.y[2] = 1;
            // Segundo ponto da curva em S (realces): insere com a API da curva.
            c.insert(0.75f, 0.82f);
            dirty_ = true; redraw();
            return;
        }
        if (ctrl == C_CURVE_RESET) {
            if (repeat) return;
            ed_.push_history();
            ed_.curves().master = photoed::Curve{};
            dirty_ = true; redraw();
            return;
        }
        if (ctrl >= C_PRESET && ctrl < C_PRESET + photoed::BUILTIN_PRESETS) { apply_preset(ctrl - C_PRESET); return; }
        if (ctrl >= C_HIST && ctrl < C_HIST + 32) { goto_history(ctrl - C_HIST); return; }
        if (ctrl >= C_LAYER && ctrl < C_LAYER + photoed::MAX_LAYERS) { sel_layer_ = ctrl - C_LAYER; redraw(); return; }
        if (ctrl >= C_BLEND && ctrl < C_BLEND + 7) {
            if (sel_layer_ >= 0 && sel_layer_ < ed_.layer_count()) {
                ed_.push_history();
                ed_.layer(sel_layer_).blend = static_cast<photoed::Blend>(ctrl - C_BLEND);
                dirty_ = true; redraw();
            }
            return;
        }
        if (repeat) return;
        switch (ctrl) {
            case C_COMPARE: compare_ = !compare_; redraw(); break;
            case C_UNDO: undo(); break;
            case C_REDO: redo(); break;
            case C_RESET: reset_all(); break;
            case C_AUTO_TONE: auto_tone(); break;
            case C_EXPORT: export_file(false); break;
            case C_EXPORT_JPG: export_file(true); break;
            case C_CLAHE: apply_clahe(); break;
            case C_AWB: apply_awb(); break;
            case C_HEAL_TEX: apply_heal_texture(); break;
            case C_ZOOM_IN: set_zoom(zoom_ + 25); break;
            case C_ZOOM_OUT: set_zoom(zoom_ - 25); break;
            case C_ZOOM_FIT: fit_ = true; zoom_ = 100; pan_x_ = pan_y_ = 0; redraw(); break;
            case C_UPSCALE2: upscale_current(2); break;
            case C_UPSCALE4: upscale_current(4); break;
            case C_HEAL_APPLY: apply_heal(); break;
            case C_HEAL_CLEAR: clear_heal_mask(); redraw(); break;
            case C_REDEYE_AUTO: redeye_auto(); break;
            case C_LAYER_ADD: {
                ed_.push_history();
                int i = ed_.add_layer("Ajuste");
                if (i >= 0) { sel_layer_ = i; dirty_ = true; }
                redraw();
                break;
            }
            case C_LAYER_DEL:
                if (sel_layer_ >= 0) { ed_.push_history(); ed_.remove_layer(sel_layer_); sel_layer_ = -1; dirty_ = true; redraw(); }
                break;
            case C_LAYER_UP:
                if (sel_layer_ > 0) { ed_.move_layer(sel_layer_, -1); --sel_layer_; dirty_ = true; redraw(); }
                break;
            case C_LAYER_DOWN:
                if (sel_layer_ >= 0) { ed_.move_layer(sel_layer_, 1); ++sel_layer_; dirty_ = true; redraw(); }
                break;
            case C_TOOL_NONE: tool_ = T_NONE; redraw(); break;
            case C_TOOL_BRUSH: tool_ = T_BRUSH; set_status("Pincel: arraste sobre a foto para pintar a máscara da camada."); redraw(); break;
            case C_TOOL_HEAL: tool_ = T_HEAL; set_status("Retoque: pinte a mancha e use Suavizar ou Refazer textura."); redraw(); break;
            case C_TOOL_REDEYE: tool_ = T_REDEYE; set_status("Olhos vermelhos: clique no olho ou use o automático."); redraw(); break;
            case C_OPEN_FILES: if (env_.desk) env_.desk->open_app(WIN_EXPLORER); break;
            default: break;
        }
    }

    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        if (up) { held_ = -1; dragging_ = false; return; }
        if (!src_.px) return;
        if (dragging_ && held_ >= C_SL && held_ < C_SL + NSL) { slider_set(held_ - C_SL, mx); return; }
        if (dragging_ && held_ >= C_HSL && held_ < C_HSL + 24) { hsl_slider_set(held_ - C_HSL, mx); return; }
        if (dragging_ && held_ == C_CURVE_DRAG) { curve_drag(mx, my); return; }
        if (!down || !(buttons & 1)) return;
        if (view_r_.w > 0 && mx >= view_r_.x && mx < view_r_.right() && my >= view_r_.y && my < view_r_.bottom()) {
            float u, v;
            if (view_uv(mx, my, u, v)) {
                if (tool_ == T_BRUSH && sel_layer_ >= 0 && sel_layer_ < ed_.layer_count()) {
                    photoed::Layer& L = ed_.layer(sel_layer_);
                    if (L.mask.kind != photoed::MaskKind::BRUSH) { L.mask.kind = photoed::MaskKind::BRUSH; L.mask.brush.alloc(prev_w_, prev_h_); }
                    L.mask.brush.stroke(last_u_ * prev_w_, last_v_ * prev_h_, u * prev_w_, v * prev_h_, brush_radius_, brush_flow_);
                    last_u_ = u; last_v_ = v;
                    dirty_ = true; redraw();
                } else if (tool_ == T_HEAL) {
                    paint_heal(u, v);
                    last_u_ = u; last_v_ = v;
                    redraw();
                } else if (tool_ == T_REDEYE) {
                    int32_t rx = static_cast<int32_t>(u * src_.w) - 24, ry = static_cast<int32_t>(v * src_.h) - 24;
                    ed_.push_history();
                    int n = heal::fix_red_eye(src_, rx, ry, 48, 48);
                    ed_.set_source(src_, prev_w_, prev_h_);
                    dirty_ = true;
                    char msg[48] = "Olhos vermelhos: ";
                    kstd::cat_u64(msg, static_cast<uint64_t>(n), sizeof(msg));
                    kstd::strcat_safe(msg, " pixels corrigidos.", sizeof(msg));
                    set_status(msg);
                    redraw();
                } else {
                    last_u_ = u; last_v_ = v;
                }
            }
        }
    }

    void render(Ui& ui, Rect body, bool focused) override {
        (void)focused;
        pct_ = ui.pct;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(body, t.dark ? rgba(24, 24, 28) : rgba(232, 232, 236));
        if (!src_.px) {
            int32_t is = ui.px(56);
            int32_t cy = body.y + body.h / 2;
            g.icon(body.x + (body.w - is) / 2, cy - ui.px(76), is, gfont::ICON_IMAGE, t.text3);
            g.text_center({body.x + ui.px(24), cy - ui.px(10), body.w - ui.px(48), ui.px(26)},
                          error_[0] ? "Não foi possível abrir a foto" : "Nenhuma foto aberta",
                          error_[0] ? t.red : t.text, ui.font(Type::subtitle));
            g.text_center({body.x + ui.px(24), cy + ui.px(18), body.w - ui.px(48), ui.px(22)},
                          error_[0] ? error_ : "Abra uma imagem para ajustar luz, cor, curvas e retoque.",
                          t.text2, ui.font(Type::body));
            int32_t bw = ui.px(164), bh = ui.px(34);
            ui.button({body.x + (body.w - bw) / 2, cy + ui.px(50), bw, bh}, "Abrir Arquivos", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_OPEN_FILES), Ui::Btn::PRIMARY, gfont::ICON_FOLDER);
            return;
        }
        int32_t th = ui.px(42);
        int32_t rw = kstd::min_i32(ui.px(300), body.w * 30 / 100);
        int32_t lw = body.w >= ui.px(980) ? ui.px(200) : 0;
        Rect top = {body.x, body.y, body.w, th};
        Rect left = {body.x, body.y + th, lw, body.h - th};
        Rect right = {body.right() - rw, body.y + th, rw, body.h - th};
        Rect center = {body.x + lw, body.y + th, body.w - lw - rw, body.h - th};
        render_toolbar(ui, top);
        if (lw) render_left(ui, left);
        render_viewer(ui, center);
        render_right(ui, right);
        // Barra de status (exibe aviso claro se a última tentativa de abertura falhou).
        char st[160];
        kstd::strcpy_safe(st, error_[0] ? error_ : status_, sizeof(st));
        g.text(body.x + ui.px(10), body.bottom() - ui.px(18), st, error_[0] ? t.red : t.text3, ui.font(Type::caption), body.w - ui.px(20));
    }

private:
    static constexpr int NSL = 16;
    struct SDef { const char* label; float lume::Params::* f; float lo, hi, def; int dec; const char* unit; bool bipolar; int extra; };
    // extra: 0 = campo do Lume, 1 = claridade, 2 = dehaze.
    static const SDef* sliders(int& n) {
        using P = lume::Params;
        static constexpr SDef S[] = {
            {"Exposição", &P::exposure, -5, 5, 0, 2, " EV", true, 0},
            {"Contraste", &P::contrast, -100, 100, 0, 0, "", true, 0},
            {"Realces", &P::highlights, -100, 100, 0, 0, "", true, 0},
            {"Sombras", &P::shadows, -100, 100, 0, 0, "", true, 0},
            {"Brancos", &P::whites, -100, 100, 0, 0, "", true, 0},
            {"Pretos", &P::blacks, -100, 100, 0, 0, "", true, 0},
            {"Temperatura", &P::temp, -100, 100, 0, 0, "", true, 0},
            {"Matiz", &P::tint, -100, 100, 0, 0, "", true, 0},
            {"Vibração", &P::vibrance, -100, 100, 0, 0, "", true, 0},
            {"Saturação", &P::saturation, -100, 100, 0, 0, "", true, 0},
            {"Claridade", nullptr, -100, 100, 0, 0, "", true, 1},
            {"Desembaçar", nullptr, 0, 100, 0, 0, "", false, 2},
            {"Nitidez", &P::sharpen, 0, 150, 0, 0, "", false, 0},
            {"Red. ruído lum.", &P::nr_luma, 0, 100, 0, 0, "", false, 0},
            {"Red. ruído cor", &P::nr_color, 0, 100, 0, 0, "", false, 0},
            {"Vinheta", &P::vignette, -100, 100, 0, 0, "", true, 0},
        };
        n = static_cast<int>(sizeof(S) / sizeof(S[0]));
        return S;
    }
    static const char* hsl_band_name(int b) {
        static constexpr const char* N[8] = {"Vermelho", "Laranja", "Amarelo", "Verde", "Ciano", "Azul", "Violeta", "Magenta"};
        return N[(b >= 0 && b < 8) ? b : 0];
    }

    img::Image src_;
    photoed::Editor ed_;
    uint32_t* prev_ = nullptr;      // previa renderizada
    uint32_t* before_ = nullptr;    // previa sem edicao
    size_t prev_n_ = 0;
    uint8_t* heal_mask_ = nullptr;  // mascara de retoque no tamanho original
    int32_t prev_w_ = 0, prev_h_ = 0;
    lume::Histogram hist_{};
    Panel panel_ = P_BASIC;
    Tool tool_ = T_NONE;
    bool compare_ = false, fit_ = true, dirty_ = true, dragging_ = false;
    int zoom_ = 100, pan_x_ = 0, pan_y_ = 0;
    int node_ = -1;
    int sel_preset_ = -1, sel_layer_ = -1, held_ = -1, pct_ = 100;
    int rscroll_ = 0, lscroll_ = 0;
    float brush_radius_ = 24, brush_flow_ = 0.8f;
    float last_u_ = 0, last_v_ = 0;
    float clarity_tmp_ = 0, dehaze_tmp_ = 0;
    Rect view_r_{}, curve_r_{};
    Rect sl_r_[NSL]{}, hsl_r_[24]{};
    char title_[96] = "Editor de Foto";
    char status_[160] = "Pronto.";
    char error_[128] = "";

    void set_status(const char* s) { kstd::strcpy_safe(status_, s, sizeof(status_)); }
    void set_zoom(int z) {
        if (z < 10) z = 10;
        if (z > 800) z = 800;
        zoom_ = z; fit_ = false;
        redraw();
    }
    void release_buffers() {
        if (prev_) kfree(prev_);
        if (before_) kfree(before_);
        if (heal_mask_) kfree(heal_mask_);
        prev_ = before_ = nullptr; heal_mask_ = nullptr; prev_n_ = 0;
    }
    void alloc_buffers() {
        release_buffers();
        size_t n = static_cast<size_t>(prev_w_) * static_cast<size_t>(prev_h_);
        prev_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * n));
        before_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * n));
        heal_mask_ = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h)));
        if (heal_mask_) for (size_t i = 0, m = static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h); i < m; ++i) heal_mask_[i] = 0;
        prev_n_ = (prev_ && before_) ? n : 0;
        dirty_ = true;
    }
    void render_preview() {
        if (!prev_ || !before_ || !prev_n_) return;
        if (!dirty_) return;
        ed_.render(prev_, &hist_);
        ed_.render_before(before_);
        dirty_ = false;
    }
    bool view_uv(int32_t mx, int32_t my, float& u, float& v) const {
        // view_r_ e o retangulo onde a foto foi desenhada (render_viewer).
        if (view_r_.w <= 0 || view_r_.h <= 0) return false;
        if (mx < view_r_.x || mx >= view_r_.right() || my < view_r_.y || my >= view_r_.bottom()) return false;
        u = static_cast<float>(mx - view_r_.x) / static_cast<float>(view_r_.w);
        v = static_cast<float>(my - view_r_.y) / static_cast<float>(view_r_.h);
        return u >= 0 && u <= 1 && v >= 0 && v <= 1;
    }
    void paint_heal(float u, float v) {
        if (!heal_mask_ || !src_.px) return;
        int32_t cx = static_cast<int32_t>(u * src_.w), cy = static_cast<int32_t>(v * src_.h);
        int32_t r = static_cast<int32_t>(brush_radius_ * src_.w / (prev_w_ > 0 ? prev_w_ : 1));
        if (r < 2) r = 2;
        for (int32_t y = cy - r; y <= cy + r; ++y) {
            if (y < 0 || y >= src_.h) continue;
            for (int32_t x = cx - r; x <= cx + r; ++x) {
                if (x < 0 || x >= src_.w) continue;
                int32_t dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy <= r * r) heal_mask_[static_cast<size_t>(y) * static_cast<size_t>(src_.w) + static_cast<size_t>(x)] = 1;
            }
        }
    }
    void slider_set(int i, int32_t mx) {
        int n = 0;
        const SDef* S = sliders(n);
        if (i < 0 || i >= n) return;
        float t = static_cast<float>(Ui::slider_value(sl_r_[i], mx, false, pct_)) / 1000.0f;
        float v = S[i].lo + (S[i].hi - S[i].lo) * t;
        if (S[i].extra == 1) ed_.set_clarity(v);
        else if (S[i].extra == 2) ed_.set_dehaze(v);
        else ed_.base().*(S[i].f) = v;
        dirty_ = true;
        redraw();
    }
    void slider_reset(int i) {
        int n = 0;
        const SDef* S = sliders(n);
        if (i < 0 || i >= n) return;
        if (S[i].extra == 1) ed_.set_clarity(S[i].def);
        else if (S[i].extra == 2) ed_.set_dehaze(S[i].def);
        else ed_.base().*(S[i].f) = S[i].def;
        dirty_ = true;
        redraw();
    }
    void hsl_slider_set(int i, int32_t mx) {
        int b = i / 3, k = i % 3;   // 0 matiz, 1 saturacao, 2 luminosidade
        if (b < 0 || b >= 8) return;
        float t = static_cast<float>(Ui::slider_value(hsl_r_[i], mx, false, pct_)) / 1000.0f;
        photoed::HslBand& band = ed_.hsl().band[b];
        if (k == 0) band.hue = -180.0f + 360.0f * t;
        else if (k == 1) band.sat = -100.0f + 200.0f * t;
        else band.lum = -100.0f + 200.0f * t;
        dirty_ = true;
        redraw();
    }
    void curve_drag(int32_t mx, int32_t my) {
        if (curve_r_.w <= 0) return;
        float x = static_cast<float>(mx - curve_r_.x) / static_cast<float>(curve_r_.w);
        float y = 1.0f - static_cast<float>(my - curve_r_.y) / static_cast<float>(curve_r_.h);
        photoed::Curve& c = ed_.curves().master;
        int best = -1;
        float bd = 1e9f;
        for (int i = 0; i < c.n; ++i) {
            float dx = c.x[i] - x, dy = c.y[i] - y;
            float d = dx * dx + dy * dy;
            if (d < bd) { bd = d; best = i; }
        }
        if (best >= 0 && bd < 0.04f) { c.move(best, x, y); dirty_ = true; redraw(); }
    }
    void goto_history(int depth) {
        // depth 0 = estado mais recente do historico; desfaz ate la.
        int have = ed_.history().undo_depth();
        if (depth < 0 || depth >= have) return;
        ed_.push_history();
        for (int i = 0; i <= depth; ++i) { if (!ed_.undo()) break; }
        dirty_ = true;
        redraw();
    }

    void render_toolbar(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.dark ? rgba(30, 30, 35) : rgba(244, 244, 247));
        g.hline(r.x, r.right(), r.bottom() - 1, t.divider);
        g.icon(r.x + ui.px(14), r.y + (r.h - ui.px(18)) / 2, ui.px(18), gfont::ICON_IMAGE, t.accent);
        char title[128];
        kstd::strcpy_safe(title, title_, sizeof(title));
        kstd::strcat_safe(title, "  ·  ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(src_.w), sizeof(title));
        kstd::strcat_safe(title, " x ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(src_.h), sizeof(title));
        kstd::strcat_safe(title, "  ·  ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(zoom_), sizeof(title));
        kstd::strcat_safe(title, "%", sizeof(title));
        int32_t bx = r.right() - ui.px(8);
        struct B { const char* l; int32_t c; int32_t w; bool on; };
        const B bs[9] = {{"JPEG", C_EXPORT_JPG, 58, false}, {"Exportar PNG", C_EXPORT, 110, false}, {"Antes/depois", C_COMPARE, 108, compare_},
                         {"Refazer", C_REDO, 74, false}, {"Desfazer", C_UNDO, 80, false},
                         {"Redefinir", C_RESET, 84, false}, {"Auto Tom", C_AUTO_TONE, 84, false},
                         {"Zoom -", C_ZOOM_OUT, 64, false}, {"Zoom +", C_ZOOM_IN, 64, false}};
        for (const B& bb : bs) {
            int32_t w = ui.px(bb.w);
            bx -= w + ui.px(5);
            bool en = bb.c == C_UNDO ? ed_.history().undo_depth() > 0 : bb.c == C_REDO ? ed_.history().redo_depth() > 0 : true;
            ui.button({bx, r.y + ui.px(6), w, r.h - ui.px(12)}, bb.l, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, bb.c),
                      bb.on ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, 0xFFFF, en);
        }
        g.text(r.x + ui.px(42), g.vcenter(r, ui.font(Type::body_bold)), title, t.text, ui.font(Type::body_bold), bx - r.x - ui.px(56));
    }

    void render_left(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.dark ? rgba(28, 28, 33) : rgba(240, 240, 244));
        g.vline(r.right() - 1, r.y, r.bottom(), t.divider);
        Rect saved = g.clip();
        g.set_clip(r.intersect(saved));
        int32_t y = r.y - lscroll_;
        ui.section(r.x + ui.px(10), y, "Predefinições");
        y += ui.px(24);
        for (int i = 0; i < photoed::BUILTIN_PRESETS; ++i) {
            Rect it = {r.x + ui.px(8), y, r.w - ui.px(16), ui.px(22)};
            bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_PRESET + i));
            if (i == sel_preset_) g.fill_round(it, ui.px(5), t.accent_soft);
            else if (hv) g.fill_round(it, ui.px(5), t.hover);
            g.text(it.x + ui.px(8), g.vcenter(it, ui.font(Type::caption)), photoed::builtin_preset_name(i), t.text, ui.font(Type::caption), it.w - ui.px(12));
            y += ui.px(24);
        }
        y += ui.px(8);
        ui.section(r.x + ui.px(10), y, "Histórico");
        y += ui.px(24);
        int depth = ed_.history().undo_depth();
        for (int i = 0; i < depth && i < 32; ++i) {
            Rect it = {r.x + ui.px(8), y, r.w - ui.px(16), ui.px(22)};
            bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HIST + i));
            if (hv) g.fill_round(it, ui.px(5), t.hover);
            char label[48] = "Estado ";
            kstd::cat_u64(label, static_cast<uint64_t>(depth - i), sizeof(label));
            g.text(it.x + ui.px(8), g.vcenter(it, ui.font(Type::caption)), label, t.text, ui.font(Type::caption), it.w - ui.px(12));
            y += ui.px(24);
        }
        if (!depth) g.text(r.x + ui.px(10), y, "Sem alterações ainda.", t.text3, ui.font(Type::caption), r.w - ui.px(20));
        g.set_clip(saved);
    }

    void render_viewer(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.dark ? rgba(18, 18, 22) : rgba(210, 210, 215));
        render_preview();
        int32_t dw = prev_w_ * zoom_ / 100, dh = prev_h_ * zoom_ / 100;
        if (fit_) {
            float s = 1.0f;
            if (prev_w_ > 0 && prev_h_ > 0) {
                float sx = static_cast<float>(r.w) / static_cast<float>(prev_w_);
                float sy = static_cast<float>(r.h - ui.px(110)) / static_cast<float>(prev_h_);
                s = sx < sy ? sx : sy;
                if (s > 1) s = 1;
            }
            dw = static_cast<int32_t>(prev_w_ * s);
            dh = static_cast<int32_t>(prev_h_ * s);
        }
        Rect img_r = {r.x + (r.w - dw) / 2 + pan_x_, r.y + (r.h - ui.px(110) - dh) / 2 + pan_y_, dw, dh};
        view_r_ = img_r;
        const uint32_t* show = compare_ && before_ ? before_ : prev_;
        if (show) g.blit_scaled(img_r, show, prev_w_, prev_h_, prev_w_);
        if (compare_) g.text(img_r.x + ui.px(8), img_r.y + ui.px(6), "ANTES (segure B para comparar)", t.text, ui.font(Type::caption), img_r.w - ui.px(16));
        // Histograma RGB sobreposto embaixo.
        Rect hr = {r.x + ui.px(12), r.bottom() - ui.px(104), r.w - ui.px(24), ui.px(96)};
        g.fill_rect(hr, t.dark ? rgba(30, 30, 35) : rgba(244, 244, 247));
        g.text(hr.x + ui.px(6), hr.y + ui.px(4), "Histograma (R/G/B/L)", t.text3, ui.font(Type::caption), hr.w - ui.px(12));
        int32_t bars = 64, bw = (hr.w - ui.px(12)) / bars;
        uint32_t peak = hist_.peak ? hist_.peak : 1;
        for (int b = 0; b < bars; ++b) {
            uint32_t v[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4; ++k) {
                uint32_t m = 0;
                for (int c = 0; c < 4; ++c) {
                    uint32_t x = hist_.l[b * 4 + c];
                    if (k == 0) x = hist_.r[b * 4 + c];
                    else if (k == 1) x = hist_.g[b * 4 + c];
                    else if (k == 2) x = hist_.b[b * 4 + c];
                    if (x > m) m = x;
                }
                v[k] = m;
            }
            int32_t bx = hr.x + ui.px(6) + b * bw;
            int32_t bh = hr.h - ui.px(22);
            Color cols[4] = {rgba(220, 60, 60), rgba(60, 180, 80), rgba(60, 120, 220), rgba(150, 150, 150)};
            for (int k = 0; k < 4; ++k) {
                int32_t hgt = static_cast<int32_t>(static_cast<uint64_t>(v[k]) * static_cast<uint64_t>(bh) / peak);
                if (hgt > 0) g.fill_rect(bx, hr.bottom() - ui.px(6) - hgt, bw - 1, hgt, cols[k]);
            }
        }
    }

    void render_right(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.dark ? rgba(28, 28, 33) : rgba(240, 240, 244));
        g.vline(r.x, r.y, r.bottom(), t.divider);
        static const char* TABS[6] = {"Básico", "Curva", "HSL", "Camadas", "Histórico", "Detalhe"};
        {
            int32_t tw = (r.w - ui.px(16) - ui.px(5) * 5) / 6;
            for (int i = 0; i < 6; ++i) {
                Rect tr = {r.x + ui.px(8) + i * (tw + ui.px(5)), r.y + ui.px(8), tw, ui.px(28)};
                ui.button(tr, TABS[i], Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_TAB + i),
                          panel_ == static_cast<Panel>(i) ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            }
        }
        Rect saved = g.clip();
        g.set_clip(r.intersect(saved));
        int32_t y = r.y + ui.px(44) - rscroll_;
        int32_t x = r.x + ui.px(10), w = r.w - ui.px(20);
        auto slider_row = [&](int i, const SDef& S, float v) {
            Rect lr = {x, y, w, ui.px(16)};
            char label[96];
            kstd::strcpy_safe(label, S.label, sizeof(label));
            kstd::strcat_safe(label, ": ", sizeof(label));
            // Valor com as casas decimais da definicao (ex.: exposicao 1.25 EV).
            char vb[32] = "";
            if (v < 0) kstd::strcat_safe(vb, "-", sizeof(vb));
            float av = v < 0 ? -v : v;
            int ip = static_cast<int>(av);
            kstd::u64_to_str(static_cast<uint64_t>(ip), vb + kstd::strlen(vb));
            if (S.dec > 0) {
                kstd::strcat_safe(vb, ".", sizeof(vb));
                int fp = static_cast<int>((av - static_cast<float>(ip)) * 100.0f + 0.5f);
                if (fp < 10) kstd::strcat_safe(vb, "0", sizeof(vb));
                kstd::u64_to_str(static_cast<uint64_t>(fp), vb + kstd::strlen(vb));
            }
            kstd::strcat_safe(label, vb, sizeof(label));
            kstd::strcat_safe(label, S.unit, sizeof(label));
            g.text(lr.x, lr.y, label, t.text, ui.font(Type::caption), lr.w);
            y += ui.px(18);
            Rect sr = {x, y, w, ui.px(20)};
            sl_r_[i] = sr;
            int32_t pct = static_cast<int32_t>(photoed::clampf((v - S.lo) / (S.hi - S.lo), 0, 1) * 1000.0f);
            ui.slider(sr, pct, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_SL + i));
            ui.hot({sr.x + sr.w - ui.px(18), sr.y, ui.px(18), sr.h}, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_SLR + i));
            y += ui.px(26);
        };
        if (panel_ == P_BASIC) {
            ui.section(x, y, "Luz e cor");
            y += ui.px(22);
            int n = 0;
            const SDef* S = sliders(n);
            for (int i = 0; i < n; ++i) {
                float v = S[i].extra == 1 ? ed_.clarity() : S[i].extra == 2 ? ed_.dehaze() : ed_.base().*(S[i].f);
                slider_row(i, S[i], v);
            }
        } else if (panel_ == P_CURVE) {
            ui.section(x, y, "Curva de tons (mestra)");
            y += ui.px(22);
            Rect cr = {x, y, w, w};
            curve_r_ = cr;
            g.fill_rect(cr, t.dark ? rgba(20, 20, 24) : rgba(255, 255, 255));
            g.text(cr.x + ui.px(4), cr.y + ui.px(4), "Arraste um ponto para ajustar a curva.", t.text3, ui.font(Type::caption), cr.w - ui.px(8));
            const photoed::Curve& c = ed_.curves().master;
            for (int i = 0; i < 3; ++i) {
                int32_t gx = cr.x + cr.w * (i + 1) / 4;
                g.vline(gx, cr.y, cr.bottom(), t.divider);
                int32_t gy = cr.y + cr.h * (i + 1) / 4;
                g.hline(cr.x, cr.right(), gy, t.divider);
            }
            float px = -1, py = -1;
            for (int s = 0; s <= 32; ++s) {
                float v = static_cast<float>(s) / 32.0f;
                float o = c.eval(v);
                float fx = cr.x + v * cr.w, fy = cr.bottom() - o * cr.h;
                if (px >= 0) g.line(px, py, fx, fy, 1.5f, t.accent);
                px = fx; py = fy;
            }
            for (int i = 0; i < c.n; ++i) {
                int32_t cx = cr.x + static_cast<int32_t>(c.x[i] * cr.w) - ui.px(3);
                int32_t cy = cr.bottom() - static_cast<int32_t>(c.y[i] * cr.h) - ui.px(3);
                g.fill_rect(cx, cy, ui.px(6), ui.px(6), t.accent);
            }
            ui.hot(cr, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_CURVE_DRAG));
            y += w + ui.px(10);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Curva em S", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_CURVE_S), Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Zerar curva", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_CURVE_RESET), Ui::Btn::SECONDARY);
        } else if (panel_ == P_HSL) {
            ui.section(x, y, "HSL por cor");
            y += ui.px(22);
            for (int b = 0; b < 8; ++b) {
                g.text(x, y, hsl_band_name(b), t.text, ui.font(Type::caption), w);
                y += ui.px(16);
                static const char* KN[3] = {"Matiz", "Sat.", "Lum."};
                for (int k = 0; k < 3; ++k) {
                    int idx = b * 3 + k;
                    const photoed::HslBand& band = ed_.hsl().band[b];
                    float v = k == 0 ? band.hue : k == 1 ? band.sat : band.lum;
                    float lo = k == 0 ? -180.0f : -100.0f, hi = k == 0 ? 180.0f : 100.0f;
                    Rect lr = {x, y, w, ui.px(14)};
                    char label[48];
                    kstd::strcpy_safe(label, KN[k], sizeof(label));
                    kstd::strcat_safe(label, ": ", sizeof(label));
                    char vb[24] = "";
                    int iv = static_cast<int>(v);
                    if (iv < 0) { kstd::strcat_safe(vb, "-", sizeof(vb)); iv = -iv; }
                    kstd::u64_to_str(static_cast<uint64_t>(iv), vb + kstd::strlen(vb));
                    kstd::strcat_safe(label, vb, sizeof(label));
                    g.text(lr.x, lr.y, label, t.text3, ui.font(Type::caption), lr.w);
                    y += ui.px(16);
                    Rect sr = {x, y, w, ui.px(18)};
                    hsl_r_[idx] = sr;
                    int32_t pct = static_cast<int32_t>(photoed::clampf((v - lo) / (hi - lo), 0, 1) * 1000.0f);
                    ui.slider(sr, pct, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HSL + idx));
                    y += ui.px(24);
                }
            }
        } else if (panel_ == P_LAYERS) {
            ui.section(x, y, "Camadas de ajuste");
            y += ui.px(22);
            for (int i = 0; i < ed_.layer_count(); ++i) {
                const photoed::Layer& L = ed_.layer(i);
                Rect it = {x, y, w, ui.px(40)};
                bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_LAYER + i));
                if (i == sel_layer_) g.fill_round(it, ui.px(5), t.accent_soft);
                else if (hv) g.fill_round(it, ui.px(5), t.hover);
                g.text(it.x + ui.px(6), it.y + ui.px(4), L.name, t.text, ui.font(Type::caption), it.w - ui.px(12));
                char sub[64];
                kstd::strcpy_safe(sub, photoed::blend_name(L.blend), sizeof(sub));
                kstd::strcat_safe(sub, L.on ? " · ligada" : " · desligada", sizeof(sub));
                g.text(it.x + ui.px(6), it.y + ui.px(20), sub, t.text3, ui.font(Type::caption), it.w - ui.px(12));
                y += ui.px(44);
            }
            if (!ed_.layer_count()) { g.text(x, y, "Nenhuma camada. Adicione uma abaixo.", t.text3, ui.font(Type::caption), w); y += ui.px(20); }
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Adicionar", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_LAYER_ADD), Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Remover", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_LAYER_DEL), Ui::Btn::SECONDARY);
            y += ui.px(34);
            if (sel_layer_ >= 0 && sel_layer_ < ed_.layer_count()) {
                ui.section(x, y, "Mesclagem da camada");
                y += ui.px(22);
                static const char* BM[7] = {"Normal", "Multiplicar", "Tela", "Sobrepor", "Luz suave", "Clarear", "Escurecer"};
                for (int b = 0; b < 7; ++b) {
                    Rect it = {x, y, w, ui.px(20)};
                    bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_BLEND + b));
                    if (ed_.layer(sel_layer_).blend == static_cast<photoed::Blend>(b)) g.fill_round(it, ui.px(4), t.accent_soft);
                    else if (hv) g.fill_round(it, ui.px(4), t.hover);
                    g.text(it.x + ui.px(6), g.vcenter(it, ui.font(Type::caption)), BM[b], t.text, ui.font(Type::caption), it.w - ui.px(10));
                    y += ui.px(22);
                }
                y += ui.px(6);
                ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Pincel de máscara", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_TOOL_BRUSH),
                          tool_ == T_BRUSH ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
                ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Subir/descer", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_LAYER_UP), Ui::Btn::SECONDARY);
            }
        } else if (panel_ == P_HISTORY) {
            ui.section(x, y, "Histórico (toque para voltar)");
            y += ui.px(22);
            int depth = ed_.history().undo_depth();
            for (int i = 0; i < depth && i < 32; ++i) {
                Rect it = {x, y, w, ui.px(22)};
                bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HIST + i));
                if (hv) g.fill_round(it, ui.px(5), t.hover);
                char label[48] = "Estado ";
                kstd::cat_u64(label, static_cast<uint64_t>(depth - i), sizeof(label));
                g.text(it.x + ui.px(8), g.vcenter(it, ui.font(Type::caption)), label, t.text, ui.font(Type::caption), it.w - ui.px(12));
                y += ui.px(24);
            }
            if (!depth) g.text(x, y, "Sem alterações ainda.", t.text3, ui.font(Type::caption), w);
        } else {  // P_DETAIL: upscale + retoque
            ui.section(x, y, "Ampliação (clássica)");
            y += ui.px(22);
            g.text(x, y, "Ampliação clássica com nitidez guiada por borda. Não cria detalhe novo.", t.text3, ui.font(Type::caption), w);
            y += ui.px(30);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Ampliar 2x", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_UPSCALE2), Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Ampliar 4x", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_UPSCALE4), Ui::Btn::SECONDARY);
            y += ui.px(40);
            ui.section(x, y, "Correção automática");
            y += ui.px(22);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Contraste local", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_CLAHE), Ui::Btn::SECONDARY, gfont::ICON_SUN);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Branco automático", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_AWB), Ui::Btn::SECONDARY);
            y += ui.px(32);
            g.text(x, y, "Ajuste de contraste local e balanço de branco. Ctrl+Z desfaz as alterações.", t.text3, ui.font(Type::caption), w);
            y += ui.px(30);
            ui.section(x, y, "Retoque");
            y += ui.px(22);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Pincel de retoque", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_TOOL_HEAL),
                      tool_ == T_HEAL ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Limpar máscara", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HEAL_CLEAR), Ui::Btn::SECONDARY);
            y += ui.px(34);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Suavizar (difusão)", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HEAL_APPLY), Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Refazer textura", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_HEAL_TEX), Ui::Btn::PRIMARY);
            y += ui.px(34);
            ui.button({x, y, w / 2 - ui.px(4), ui.px(28)}, "Olhos vermelhos", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_TOOL_REDEYE),
                      tool_ == T_REDEYE ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            ui.button({x + w / 2 + ui.px(4), y, w / 2 - ui.px(4), ui.px(28)}, "Corrigir auto", Hit::APP, app_ctrl(WIN_PHOTO_EDITOR, C_REDEYE_AUTO), Ui::Btn::SECONDARY);
            y += ui.px(40);
            g.text(x, y, "Retoque: pinte a área. Suavizar = poeira e riscos; Refazer textura = grama, tecido e parede.", t.text3, ui.font(Type::caption), w);
        }
        g.set_clip(saved);
    }
    // ---- instantaneos de pixels para desfazer operacoes destrutivas
    struct Snap { img::Image im; int depth = 0; };
    static constexpr int PXS = 4;
    Snap past_[PXS]{}, fut_[PXS]{};
    int np_ = 0, nf_ = 0;
    static void push_snap(Snap* st, int& n, img::Image& im, int depth) {
        if (n == PXS) { st[0].im.release(); for (int i = 1; i < PXS; ++i) st[i - 1] = st[i]; --n; }
        st[n].im = im; st[n].depth = depth; ++n;
        im = img::Image{};
    }
    void clear_future() { for (int i = 0; i < nf_; ++i) fut_[i].im.release(); nf_ = 0; }
    void px_clear() { for (int i = 0; i < np_; ++i) past_[i].im.release(); np_ = 0; clear_future(); }
    // troca src_ pelo instantaneo; o atual volta em `im`
    void swap_src(img::Image& im) { img::Image cur = src_; src_ = im; im = cur; }
    void begin_pixel_op() {
        ed_.push_history();
        img::Image copy; const char* err = nullptr;
        if (img::alloc(copy, src_.w, src_.h, &err)) {
            for (size_t i = 0, n = static_cast<size_t>(src_.w) * static_cast<size_t>(src_.h); i < n; ++i) copy.px[i] = src_.px[i];
            push_snap(past_, np_, copy, ed_.history().undo_depth());
        }
        clear_future();
    }
    void end_pixel_op(const char* msg) { ed_.set_source(src_, prev_w_, prev_h_); dirty_ = true; set_status(msg); redraw(); }
    static void cat_fix(char* o, float v) {
        int64_t c = static_cast<int64_t>(v * 100 + 0.5f);
        kstd::cat_u64(o, static_cast<uint64_t>(c / 100), 112); kstd::strcat_safe(o, ".", 112);
        if (c % 100 < 10) kstd::strcat_safe(o, "0", 112);
        kstd::cat_u64(o, static_cast<uint64_t>(c % 100), 112);
    }

};
