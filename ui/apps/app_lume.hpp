#pragma once
// Lume — revelacao de fotografias no estilo Lightroom (v1.2).
//
// Biblioteca (tira de miniaturas das pastas de imagens), revelacao nao
// destrutiva (arquivo ".lume" ao lado da foto) com historico e desfazer,
// predefinicoes (de fabrica e do usuario: salvar com nome, importar e
// compartilhar como arquivo), mascaras locais (radial, linear, assunto),
// perfis de lente com desfoque optico e mistura de perfis, filmes inspirados
// em Kodak e exportacao em JPEG, PNG, BMP, QOI ou PPM em varios tamanhos.
// O motor de imagem esta em kernel/photo/develop.hpp.
#include "../app_base.hpp"
#include "../../kernel/photo/develop.hpp"
#include "../../kernel/photo/jpeg.hpp"

class LumeApp final : public App {
public:
    enum Tab : uint8_t { T_BASIC = 0, T_CURVE, T_DETAIL, T_OPTICS, T_FILM, T_MASKS, T_EXPORT, TABS };
    static constexpr int MAX_LIB = 64;
    static constexpr int MAX_HIST = 48;
    static constexpr int MAX_UP = 32;
    static constexpr int TW = 96, TH = 64;
    static constexpr const char* PRESET_DIR = "/usuarios/admin/Lume/predefinicoes";
    static constexpr const char* SHARE_DIR = "/disco/predefinicoes";
    static constexpr const char* EXPORT_DIR = "/disco/exportados";
    static constexpr const char* FMT_NAME[5] = {"JPEG", "PNG", "BMP", "QOI", "PPM"};
    static constexpr const char* FMT_EXT[5] = {"jpg", "png", "bmp", "qoi", "ppm"};
    static constexpr const char* SIZE_NAME[4] = {"Original", "2048 px", "1080 px", "50%"};

    // ---------------------------------------------------------------- acesso (testes e atalhos)
    int  photo_count() const { return nlib_; }
    int  current_photo() const { return cur_; }
    int  photo_node(int i) const { return i >= 0 && i < nlib_ ? lib_[i] : -1; }
    lume::Params& params() { return p_; }
    void edit(const char* label, int ctrl = -1) { commit(label, ctrl); }   // depois de mudar params()
    void set_tab(Tab t) { tab_ = t; rscroll_ = 0; redraw(); }
    Tab  tab() const { return tab_; }
    void set_compare(bool on) { compare_ = on; redraw(); }
    bool compare() const { return compare_; }
    void set_overlay(bool on) { show_overlay_ = on; dirty_ = true; redraw(); }
    int  history_size() const { return nhist_; }
    int  history_pos() const { return hpos_; }
    const char* history_label(int i) const { return hist_ && i >= 0 && i < nhist_ ? hist_[i].label : ""; }
    const uint32_t* preview() const { return view_; }
    const uint32_t* before() const { return before_; }
    int32_t preview_w() const { return vw_; }
    int32_t preview_h() const { return vh_; }
    const lume::Histogram& histogram() const { return histo_; }
    lume::Engine& engine() { return eng_; }
    int  user_preset_count() const { return nup_; }
    const char* user_preset_name(int i) const { return i >= 0 && i < nup_ ? up_name_[i] : ""; }
    const char* last_export() const { return export_path_; }
    size_t last_export_bytes() const { return export_bytes_; }
    int  selected_mask() const { return sel_mask_; }
    void set_export(int fmt, int size, int quality) { fmt_ = kstd::clamp_i32(fmt, 0, 4); size_ = kstd::clamp_i32(size, 0, 3); quality_ = kstd::clamp_i32(quality, 10, 100); }

    // ---------------------------------------------------------------- ciclo de vida
    void on_open() override {
        if (!scanned_) scan_library();
        if (cur_ < 0 && nlib_ > 0) {
            int pick = 0;
            for (int i = 0; i < nlib_; ++i) if (kstd::streq(env_.fs->node(lib_[i]).name, "entardecer.png")) pick = i;
            select_photo(pick);
        }
        load_user_presets();
    }
    bool open_node(int node) override {
        if (!env_.fs || !env_.fs->is_valid(node)) return false;
        const OmniNode& n = env_.fs->node(node);
        if (kstd::ends_with(n.name, ".lumepreset")) {
            bool ok = import_file(node);
            load_user_presets();
            notify(ok ? "Predefinição importada" : "Arquivo de predefinição inválido", ok ? Tone::OK : Tone::ERR);
            return ok;
        }
        if (!img::is_image_name(n.name)) return false;
        if (!scanned_) scan_library();
        for (int i = 0; i < nlib_; ++i) if (lib_[i] == node) return select_photo(i);
        if (nlib_ >= MAX_LIB) return false;
        lib_[nlib_] = node; thumb_[nlib_] = nullptr; thumb_tried_[nlib_] = false; ++nlib_;
        return select_photo(nlib_ - 1);
    }
    bool animating() const override { return pending_thumbs() || sidecar_dirty_; }
    void tick(uint64_t now_ms) override {
        now_ = now_ms;
        for (int i = 0; i < nlib_; ++i) if (!thumb_tried_[i]) { make_thumb(i); redraw(); break; }
        if (sidecar_dirty_ && now_ms - changed_ms_ > 1500) save_sidecar();
    }

    // ---------------------------------------------------------------- fotos
    bool select_photo(int i) {
        if (i < 0 || i >= nlib_ || !env_.fs) return false;
        if (sidecar_dirty_) save_sidecar();
        const OmniNode& n = env_.fs->node(lib_[i]);
        img::Image im;
        const char* err = nullptr;
        if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), im, &err)) {
            notify(err ? err : "Imagem inválida", Tone::ERR);
            return false;
        }
        src_.release();
        src_ = im;
        cur_ = i;
        strip_follow_ = true;
        p_ = lume::Params{};
        load_sidecar();
        sel_mask_ = -1; curve_sel_ = -1; sel_preset_ = -1;
        reset_history("Abrir");
        vw_ = vh_ = 0;                                          // a previa e refeita no proximo quadro
        eng_.release();
        redraw();
        return true;
    }
    // Refaz a previa no tamanho W x H (chamado pelo render ou por testes).
    bool prepare_preview(int32_t W, int32_t H) {
        if (!src_.px || W < 8 || H < 8) return false;
        if (!eng_.set_source(src_, W, H)) { notify("Memória insuficiente para a prévia", Tone::ERR); return false; }
        if (view_) kfree(view_);
        if (before_) kfree(before_);
        view_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(W) * static_cast<size_t>(H)));
        before_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(W) * static_cast<size_t>(H)));
        if (!view_ || !before_) return false;
        vw_ = W; vh_ = H;
        eng_.render_before(before_);
        if (needs_depth()) eng_.estimate_subject();
        dirty_ = true;
        return true;
    }
    bool render_now() {
        if (!view_ || !eng_.base().p) return false;
        if (needs_depth() && !eng_.has_depth()) eng_.estimate_subject();
        bool ok = eng_.render(p_, view_, &histo_);
        if (ok && show_overlay_ && (tab_ == T_OPTICS || (tab_ == T_MASKS && sel_mask_ >= 0))) {
            int m = tab_ == T_OPTICS ? -1 : sel_mask_;
            Color oc = tab_ == T_OPTICS ? Color{70, 130, 255, 255} : Color{255, 60, 60, 255};
            for (int32_t y = 0; y < vh_; ++y)
                for (int32_t x = 0; x < vw_; ++x) {
                    float w = eng_.mask_weight(p_, m, (static_cast<float>(x) + 0.5f) / static_cast<float>(vw_), (static_cast<float>(y) + 0.5f) / static_cast<float>(vh_));
                    uint32_t& px = view_[static_cast<size_t>(y) * static_cast<size_t>(vw_) + static_cast<size_t>(x)];
                    uint32_t a = static_cast<uint32_t>(lume::clampf(w, 0, 1) * 140.0f);
                    uint32_t r = (((px >> 16) & 255) * (255 - a) + oc.r * a) / 255, g = (((px >> 8) & 255) * (255 - a) + oc.g * a) / 255, b = ((px & 255) * (255 - a) + oc.b * a) / 255;
                    px = 0xFF000000u | (r << 16) | (g << 8) | b;
                }
        }
        if (ok && show_clipping_) {
            for (int32_t i = 0; i < vw_ * vh_; ++i) {
                uint32_t px = view_[i];
                uint32_t r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255;
                if (r >= 253 && g >= 253 && b >= 253) view_[i] = 0xFFFF2A2Au;
                else if (r <= 2 && g <= 2 && b <= 2) view_[i] = 0xFF2A70FFu;
            }
        }
        dirty_ = false;
        return ok;
    }
    bool clipping_on() const { return show_clipping_; }
    void set_clipping(bool on) { show_clipping_ = on; dirty_ = true; redraw(); }
    void auto_tone() {
        uint64_t total = 0, sum = 0;
        for (int i = 0; i < 256; ++i) { total += histo_.l[i]; sum += static_cast<uint64_t>(i) * histo_.l[i]; }
        if (!total) return;
        float mean = static_cast<float>(sum) / static_cast<float>(total * 255ULL);
        p_.exposure = lume::clampf((0.46f - mean) * 2.2f, -2.0f, 2.0f);
        p_.contrast = 16.0f;
        p_.highlights = -18.0f;
        p_.shadows = 22.0f;
        p_.vibrance = 14.0f;
        commit("Auto Tom", -1);
    }
    void copy_develop() { copied_p_ = p_; has_copied_ = true; notify("Ajustes de revelação copiados", Tone::OK); }
    void paste_develop() { if (!has_copied_) { notify("Nenhum ajuste copiado", Tone::WARN); return; } p_ = copied_p_; commit("Colar ajustes", -1); }

    // ---------------------------------------------------------------- historico
    bool undo() { if (hpos_ <= 1) return false; --hpos_; p_ = hist_[hpos_ - 1].p; after_jump(); return true; }
    bool redo() { if (hpos_ >= nhist_) return false; p_ = hist_[hpos_].p; ++hpos_; after_jump(); return true; }
    bool goto_history(int i) { if (!hist_ || i < 0 || i >= nhist_) return false; hpos_ = i + 1; p_ = hist_[i].p; after_jump(); return true; }

    // ---------------------------------------------------------------- ferramentas
    bool auto_blur() {
        if (!eng_.base().p) return false;
        if (!eng_.has_depth() && !eng_.estimate_subject()) return false;
        p_.auto_depth = true;
        if (p_.blur < 60) p_.blur = 60;
        p_.focus_x = eng_.subject_x(); p_.focus_y = eng_.subject_y();
        commit("Desfoque automático", -1);
        return true;
    }
    int add_mask(lume::MaskKind k) {
        for (int i = 0; i < lume::MAX_MASKS; ++i) {
            if (p_.mask[i].on) continue;
            lume::Mask m;
            m.on = true; m.kind = k;
            if (k == lume::MaskKind::RADIAL) { m.x0 = 0.5f; m.y0 = 0.5f; m.x1 = 0.75f; m.y1 = 0.80f; m.exposure = 0.5f; }
            else if (k == lume::MaskKind::LINEAR) { m.x0 = 0.5f; m.y0 = 0.0f; m.x1 = 0.5f; m.y1 = 0.55f; m.exposure = -0.7f; }
            else { m.exposure = 0.4f; if (!eng_.has_depth()) eng_.estimate_subject(); }
            p_.mask[i] = m;
            sel_mask_ = i;
            commit(k == lume::MaskKind::RADIAL ? "Máscara radial" : k == lume::MaskKind::LINEAR ? "Máscara linear" : "Máscara de assunto", -1);
            return i;
        }
        notify("Limite de 4 máscaras", Tone::WARN);
        return -1;
    }
    bool apply_preset(int idx) {
        if (idx < 0 || idx >= lume::BUILTIN_PRESETS + nup_) return false;
        char label[64] = "Predefinição: ";
        if (idx < lume::BUILTIN_PRESETS) {
            kstd::strcat_safe(label, lume::builtin_preset(idx, p_), sizeof(label));
        } else {
            const OmniNode& n = env_.fs->node(up_node_[idx - lume::BUILTIN_PRESETS]);
            lume::Params t = p_;
            if (!lume::parse(n.content, static_cast<size_t>(n.size_bytes), t, true)) { notify("Predefinição inválida", Tone::ERR); return false; }
            p_ = t;
            kstd::strcat_safe(label, up_name_[idx - lume::BUILTIN_PRESETS], sizeof(label));
        }
        sel_preset_ = idx;
        commit(label, -1);
        return true;
    }
    bool save_preset(const char* name) {
        char fname[64];
        safe_name(name, fname, sizeof(fname) - 12);
        if (!fname[0]) return false;
        kstd::strcat_safe(fname, ".lumepreset", sizeof(fname));
        kbuf b;
        lume::serialize(p_, b, true, name);
        bool ok = write_file(PRESET_DIR, fname, b.data, b.size);
        b.release();
        load_user_presets();
        for (int i = 0; i < nup_; ++i) if (kstd::streq(up_name_[i], name)) sel_preset_ = lume::BUILTIN_PRESETS + i;
        notify(ok ? "Predefinição salva" : "Não foi possível salvar a predefinição", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    // Copia arquivos .lumepreset encontrados em /disco e /usuarios/admin para a pasta de predefinicoes.
    int import_presets() {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, PRESET_DIR);
        kvec<int> found;
        find_files(fs.resolve("/disco", OmniFS::ROOT), ".lumepreset", found, 0);
        find_files(fs.resolve("/usuarios/admin", OmniFS::ROOT), ".lumepreset", found, 0);
        int n = 0;
        for (size_t i = 0; i < found.size; ++i) if (fs.node(found[i]).parent_idx != dir && import_file(found[i])) ++n;
        found.release();
        load_user_presets();
        char msg[64] = "";
        kstd::cat_u64(msg, static_cast<uint64_t>(n), sizeof(msg));
        kstd::strcat_safe(msg, n == 1 ? " predefinição importada" : " predefinições importadas", sizeof(msg));
        notify(msg, n ? Tone::OK : Tone::NORMAL);
        return n;
    }
    // Grava a predefinicao escolhida (ou o visual atual) em /disco/predefinicoes.
    bool share_preset() {
        char name[48] = "Visual atual";
        lume::Params t = p_;
        if (sel_preset_ >= 0 && sel_preset_ < lume::BUILTIN_PRESETS) kstd::strcpy_safe(name, lume::builtin_preset(sel_preset_, t), sizeof(name));
        else if (sel_preset_ >= lume::BUILTIN_PRESETS && sel_preset_ < lume::BUILTIN_PRESETS + nup_) {
            const OmniNode& n = env_.fs->node(up_node_[sel_preset_ - lume::BUILTIN_PRESETS]);
            if (!lume::parse(n.content, static_cast<size_t>(n.size_bytes), t, true)) return false;
            kstd::strcpy_safe(name, up_name_[sel_preset_ - lume::BUILTIN_PRESETS], sizeof(name));
        }
        char fname[64];
        safe_name(name, fname, sizeof(fname) - 12);
        kstd::strcat_safe(fname, ".lumepreset", sizeof(fname));
        kbuf b;
        lume::serialize(t, b, true, name);
        bool ok = write_file(SHARE_DIR, fname, b.data, b.size);
        b.release();
        if (ok) { kstd::strcpy_safe(share_path_, SHARE_DIR, sizeof(share_path_)); kstd::strcat_safe(share_path_, "/", sizeof(share_path_)); kstd::strcat_safe(share_path_, fname, sizeof(share_path_)); }
        notify(ok ? "Predefinição gravada em /disco/predefinicoes" : "Não foi possível gravar", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    const char* shared_path() const { return share_path_; }

    bool export_photo() {
        if (!src_.px || cur_ < 0) return false;
        int32_t W = src_.w, H = src_.h;
        int32_t lim = size_ == 1 ? 2048 : size_ == 2 ? 1080 : 0;
        if (lim && kstd::max_i32(W, H) > lim) {
            if (W >= H) { H = static_cast<int32_t>(static_cast<int64_t>(H) * lim / W); W = lim; }
            else { W = static_cast<int32_t>(static_cast<int64_t>(W) * lim / H); H = lim; }
        }
        if (size_ == 3) { W = kstd::max_i32(16, W / 2); H = kstd::max_i32(16, H / 2); }
        // o motor usa ~70 bytes por pixel; recusa antes de comecar se nao houver memoria
        void* probe = kmalloc(static_cast<size_t>(W) * static_cast<size_t>(H) * 72);
        if (!probe) { notify("Memória insuficiente para esse tamanho: escolha 2048 ou 1080 px", Tone::ERR); return false; }
        kfree(probe);
        lume::Engine e;
        uint32_t* out = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(W) * static_cast<size_t>(H)));
        bool ok = out && e.set_source(src_, W, H);
        if (ok) { e.copy_depth_from(eng_); ok = e.render(p_, out); }
        kbuf file;
        if (ok) {
            switch (fmt_) {
                case 0: ok = jpeg::encode(out, W, H, quality_, file); break;
                case 1: ok = img::encode_png(out, W, H, file); break;
                case 2: ok = img::encode_bmp(out, W, H, file); break;
                case 3: ok = img::encode_qoi(out, W, H, file); break;
                default: ok = img::encode_ppm(out, W, H, file); break;
            }
        }
        e.release();
        if (out) kfree(out);
        char fname[64];
        base_name(fname, sizeof(fname) - 12);
        kstd::strcat_safe(fname, "_lume.", sizeof(fname));
        kstd::strcat_safe(fname, FMT_EXT[fmt_], sizeof(fname));
        if (ok) ok = write_file(EXPORT_DIR, fname, file.data, file.size);
        export_bytes_ = ok ? file.size : 0;
        export_w_ = W; export_h_ = H;
        file.release();
        if (ok) { kstd::strcpy_safe(export_path_, EXPORT_DIR, sizeof(export_path_)); kstd::strcat_safe(export_path_, "/", sizeof(export_path_)); kstd::strcat_safe(export_path_, fname, sizeof(export_path_)); }
        notify(ok ? "Foto exportada" : "Falha ao exportar", ok ? Tone::OK : Tone::ERR);
        return ok;
    }

    bool save_sidecar() {
        sidecar_dirty_ = false;
        if (cur_ < 0 || !env_.fs) return false;
        OmniFS& fs = *env_.fs;
        const OmniNode& n = fs.node(lib_[cur_]);
        char name[64];
        if (kstd::strlen(n.name) + 6 > sizeof(name)) return false;
        kstd::strcpy_safe(name, n.name, sizeof(name));
        kstd::strcat_safe(name, ".lume", sizeof(name));
        kbuf b;
        lume::serialize(p_, b, false);
        int f = fs.find_child(n.parent_idx, name);
        if (f < 0) f = fs.create(n.parent_idx, name, false, "");
        bool ok = f >= 0 && fs.write_bin(f, b.data, b.size, false) == FsError::OK;
        if (ok) persist_to_boot_volume(fs, env_.info, f);
        b.release();
        return ok;
    }

    // ---------------------------------------------------------------- entrada
    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY) return false;
        if (naming_) {
            if (ev.key == Key::ESC) { naming_ = false; redraw(); return true; }
            if (ev.key == Key::ENTER) { naming_ = false; if (name_buf_[0]) save_preset(name_buf_); redraw(); return true; }
            if (ev.key == Key::BACKSPACE) {
                size_t l = kstd::strlen(name_buf_);
                while (l > 0 && (static_cast<uint8_t>(name_buf_[l - 1]) & 0xC0) == 0x80) --l;
                if (l > 0) --l;
                name_buf_[l] = 0;
                redraw();
                return true;
            }
            if (ev.key == Key::CHAR && ev.cp >= 32 && !(ev.mods & Mod::CTRL)) { append_utf8(name_buf_, sizeof(name_buf_), ev.cp); redraw(); return true; }
            return true;
        }
        bool ctrl = ev.mods & Mod::CTRL;
        bool shift = ev.mods & Mod::SHIFT;
        if (ctrl && ev.key == Key::CHAR) {
            uint32_t c = ev.cp | 0x20;
            if (c == 'z' && shift) { redo(); return true; }
            if (c == 'z') { undo(); return true; }
            if (c == 'y') { redo(); return true; }
            if (c == 'e') { export_photo(); return true; }
            if (c == 'c' && shift) { copy_develop(); return true; }
            if (c == 'v' && shift) { paste_develop(); return true; }
        }
        if (ev.key == Key::CHAR && !ctrl && (ev.cp | 0x20) == 'j') { set_clipping(!show_clipping_); return true; }
        if (ev.key == Key::CHAR && ev.cp == '\\') { set_compare(!compare_); return true; }
        if (ev.key == Key::LEFT && cur_ > 0) { select_photo(cur_ - 1); return true; }
        if (ev.key == Key::RIGHT && cur_ + 1 < nlib_) { select_photo(cur_ + 1); return true; }
        return false;
    }
    void wheel(int32_t delta) override { wheel_ctrl(delta, -1); }
    void wheel_ctrl(int32_t delta, int32_t ctrl) override {
        bool left = ctrl == C_LPANEL || (ctrl >= C_PRESET && ctrl < C_HIST + MAX_HIST) || (ctrl >= C_PRESET_SAVE && ctrl <= C_NAME_CANCEL);
        bool strip = ctrl == C_STRIP || (ctrl >= C_THUMB && ctrl < C_THUMB + MAX_LIB);
        if (left) lscroll_ = kstd::max_i32(0, lscroll_ - delta * 48);
        else if (strip) strip_first_ = kstd::max_i32(0, strip_first_ - delta);
        else rscroll_ = kstd::max_i32(0, rscroll_ - delta * 48);
        redraw();
    }
    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        (void)buttons; (void)down;
        if (drag_ != D_NONE && !up) drag_to(mx, my);
        if (up) { drag_ = D_NONE; held_ = -1; open_ctrl_ = -1; }
    }
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void render(Ui& ui, Rect body, bool focused) override;

    // identificadores dos controles (publicos para os testes clicarem pela rota real)
    enum : int32_t {
        C_TAB = 1, C_COMPARE = 20, C_UNDO, C_REDO, C_RESET, C_AUTO_BLUR, C_AUTO_DEPTH, C_OVERLAY, C_CURVE, C_CURVE_DEL, C_CURVE_RESET,
        C_VIEW, C_MASK_RADIAL, C_MASK_LINEAR, C_MASK_SUBJECT, C_MASK_DEL, C_MASK_INV, C_PRESET_SAVE, C_PRESET_IMPORT, C_PRESET_SHARE,
        C_NAME_OK, C_NAME_CANCEL, C_EXPORT, C_EXP_Q, C_LENS_B_PREV, C_LENS_B_NEXT, C_LPANEL, C_RPANEL, C_STRIP,
        C_AUTO_TONE, C_CLIPPING, C_COPY_DEV, C_PASTE_DEV,
        C_SL = 100, C_SLR = 200, C_MSL = 300, C_MSLR = 310, C_LENS = 320, C_FILM = 340, C_MASK_SEL = 360, C_EXP_FMT = 370, C_EXP_SIZE = 380,
        C_THUMB = 400, C_PRESET = 500, C_HIST = 600
    };

private:
    enum Drag : uint8_t { D_NONE, D_CURVE, D_SPLIT, D_FOCUS, D_MASK0, D_MASK1 };
    struct SDef { const char* label; float lume::Params::* f; float lo, hi, def; int dec; const char* unit; bool bipolar; };
    struct MDef { const char* label; float lume::Mask::* f; float lo, hi, def; int dec; const char* unit; bool bipolar; };
    struct Hist { char label[48]; lume::Params p; };
    static const SDef* sliders(int& n) {
        using P = lume::Params;
        static constexpr SDef S[] = {
            {"Exposição", &P::exposure, -5, 5, 0, 2, " EV", true}, {"Contraste", &P::contrast, -100, 100, 0, 0, "", true},
            {"Realces", &P::highlights, -100, 100, 0, 0, "", true}, {"Sombras", &P::shadows, -100, 100, 0, 0, "", true},
            {"Brancos", &P::whites, -100, 100, 0, 0, "", true}, {"Pretos", &P::blacks, -100, 100, 0, 0, "", true},
            {"Temperatura", &P::temp, -100, 100, 0, 0, "", true}, {"Matiz", &P::tint, -100, 100, 0, 0, "", true},
            {"Vibração", &P::vibrance, -100, 100, 0, 0, "", true}, {"Saturação", &P::saturation, -100, 100, 0, 0, "", true},
            {"Nitidez", &P::sharpen, 0, 150, 0, 0, "", false}, {"Raio", &P::sharpen_radius, 0.5f, 3, 1, 1, " px", false},
            {"Luminância", &P::nr_luma, 0, 100, 0, 0, "", false}, {"Cor", &P::nr_color, 0, 100, 0, 0, "", false},
            {"Distorção", &P::fix_distortion, -100, 100, 0, 0, "", true}, {"Aberração cromática", &P::fix_ca, -100, 100, 0, 0, "", true},
            {"Vinheta da lente", &P::fix_vignette, 0, 100, 0, 0, "", false},
            {"Vinheta", &P::vignette, -100, 100, 0, 0, "", true}, {"Ponto médio", &P::vignette_mid, 0, 100, 50, 0, "", false},
            {"Suavidade", &P::vignette_feather, 0, 100, 50, 0, "", false},
            {"Granulação", &P::grain, 0, 100, 0, 0, "", false}, {"Tamanho do grão", &P::grain_size, 0, 100, 25, 0, "", false},
            {"Aspereza", &P::grain_rough, 0, 100, 50, 0, "", false},
            {"Mistura A ↔ B", &P::lens_mix, 0, 1, 0, 2, "", false}, {"Intensidade do perfil", &P::lens_amount, 0, 100, 100, 0, "%", false},
            {"Redemoinho", &P::swirl, 0, 200, 100, 0, "%", false}, {"Distância focal", &P::focal, 16.5f, 110, 16.5f, 1, " mm", false},
            {"Desfoque", &P::blur, 0, 100, 0, 0, "", false}, {"Zona de foco", &P::focus_size, 0, 100, 30, 0, "", false},
            {"Transição entre planos", &P::transition, 0, 100, 50, 0, "", false},
            {"Intensidade", &P::film_amount, 0, 100, 100, 0, "%", false}, {"Contraste do filme", &P::film_contrast, -50, 50, 0, 0, "", true},
            {"Saturação do filme", &P::film_sat, -50, 50, 0, 0, "", true}, {"Calor", &P::film_warmth, -50, 50, 0, 0, "", true},
            {"Grão do filme", &P::film_grain, 0, 200, 100, 0, "%", false}, {"Halação", &P::film_halation, 0, 200, 100, 0, "%", false},
        };
        n = static_cast<int>(sizeof(S) / sizeof(S[0]));
        return S;
    }
    static const MDef* mask_sliders(int& n) {
        using M = lume::Mask;
        static constexpr MDef S[] = {
            {"Exposição", &M::exposure, -2, 2, 0, 2, " EV", true}, {"Contraste", &M::contrast, -100, 100, 0, 0, "", true},
            {"Saturação", &M::saturation, -100, 100, 0, 0, "", true}, {"Temperatura", &M::temp, -100, 100, 0, 0, "", true},
            {"Suavidade da borda", &M::feather, 0, 100, 50, 0, "", false},
        };
        n = static_cast<int>(sizeof(S) / sizeof(S[0]));
        return S;
    }
    static constexpr int NSL = 36;

    // estado
    bool        scanned_ = false;
    int         lib_[MAX_LIB] = {};
    int         nlib_ = 0, cur_ = -1, strip_first_ = 0;
    uint32_t*   thumb_[MAX_LIB] = {};
    bool        thumb_tried_[MAX_LIB] = {};
    img::Image  src_{};
    lume::Engine eng_{};
    lume::Params p_{};
    lume::Histogram histo_{};
    uint32_t*   view_ = nullptr;
    uint32_t*   before_ = nullptr;
    int32_t     vw_ = 0, vh_ = 0;
    bool        dirty_ = false;
    Hist*       hist_ = nullptr;
    int         nhist_ = 0, hpos_ = 0, open_ctrl_ = -1;
    Tab         tab_ = T_BASIC;
    bool        compare_ = false, show_overlay_ = false, show_clipping_ = false, has_copied_ = false;
    lume::Params copied_p_{};
    float       split_ = 0.5f;
    Drag        drag_ = D_NONE;
    int         held_ = -1, curve_sel_ = -1, sel_mask_ = -1, sel_preset_ = -1;
    int32_t     rscroll_ = 0, lscroll_ = 0, pct_ = 100;
    bool        strip_follow_ = true;
    Rect        img_r_{0, 0, 0, 0}, curve_r_{0, 0, 0, 0}, qual_r_{0, 0, 0, 0};
    Rect        sl_r_[NSL] = {};
    Rect        msl_r_[5] = {};
    int         up_node_[MAX_UP] = {};
    char        up_name_[MAX_UP][48] = {};
    int         nup_ = 0;
    bool        naming_ = false;
    char        name_buf_[48] = "";
    int         fmt_ = 0, size_ = 0, quality_ = 90;
    char        export_path_[160] = "";
    char        share_path_[160] = "";
    size_t      export_bytes_ = 0;
    int32_t     export_w_ = 0, export_h_ = 0;
    bool        sidecar_dirty_ = false;
    uint64_t    now_ = 0, changed_ms_ = 0;

    void redraw() { if (env_.desk) env_.desk->request_redraw(); }
    void notify(const char* msg, Tone t = Tone::NORMAL) { if (env_.desk) env_.desk->notify("Lume", msg, t); }
    bool pending_thumbs() const { for (int i = 0; i < nlib_; ++i) if (!thumb_tried_[i]) return true; return false; }
    bool needs_depth() const {
        if (p_.auto_depth) return true;
        for (const auto& m : p_.mask) if (m.on && m.kind == lume::MaskKind::SUBJECT) return true;
        return false;
    }
    void after_jump() { dirty_ = true; sidecar_dirty_ = true; changed_ms_ = now_; open_ctrl_ = -1; if (sel_mask_ >= 0 && !p_.mask[sel_mask_].on) sel_mask_ = -1; redraw(); }
    void reset_history(const char* label) {
        if (!hist_) hist_ = static_cast<Hist*>(kmalloc(sizeof(Hist) * MAX_HIST));
        nhist_ = hpos_ = 0;
        open_ctrl_ = -1;
        if (!hist_) return;
        kstd::strcpy_safe(hist_[0].label, label, sizeof(hist_[0].label));
        hist_[0].p = p_;
        nhist_ = hpos_ = 1;
    }
    // Registra o estado atual. Mudancas seguidas no mesmo controle (arrastar) viram uma entrada.
    void commit(const char* label, int ctrl) {
        dirty_ = true;
        sidecar_dirty_ = true;
        changed_ms_ = now_;
        redraw();
        if (!hist_) return;
        if (ctrl >= 0 && ctrl == open_ctrl_ && hpos_ > 0 && hpos_ == nhist_) {
            kstd::strcpy_safe(hist_[hpos_ - 1].label, label, sizeof(hist_[0].label));
            hist_[hpos_ - 1].p = p_;
            return;
        }
        nhist_ = hpos_;
        if (nhist_ >= MAX_HIST) {
            for (int i = 1; i + 1 < MAX_HIST; ++i) hist_[i] = hist_[i + 1];   // a entrada 0 (abrir) fica
            nhist_ = MAX_HIST - 1;
        }
        kstd::strcpy_safe(hist_[nhist_].label, label, sizeof(hist_[0].label));
        hist_[nhist_].p = p_;
        hpos_ = ++nhist_;
        open_ctrl_ = ctrl;
    }
    static void fmt_value(char* o, size_t n, float v, int dec, const char* unit, bool sign) {
        o[0] = 0;
        if (sign && v > 0.00001f) kstd::strcat_safe(o, "+", n);
        if (v < 0) { kstd::strcat_safe(o, "−", n); v = -v; }
        float m = dec == 0 ? 1 : dec == 1 ? 10 : 100;
        uint64_t s = static_cast<uint64_t>(v * m + 0.5f);
        kstd::cat_u64(o, s / static_cast<uint64_t>(m), n);
        if (dec) {
            kstd::strcat_safe(o, ",", n);
            uint64_t f = s % static_cast<uint64_t>(m);
            if (dec == 2 && f < 10) kstd::strcat_safe(o, "0", n);
            kstd::cat_u64(o, f, n);
        }
        kstd::strcat_safe(o, unit, n);
    }
    static void append_utf8(char* buf, size_t cap, uint32_t cp) {
        char t[5] = {0, 0, 0, 0, 0};
        if (cp < 0x80) t[0] = static_cast<char>(cp);
        else if (cp < 0x800) { t[0] = static_cast<char>(0xC0 | (cp >> 6)); t[1] = static_cast<char>(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { t[0] = static_cast<char>(0xE0 | (cp >> 12)); t[1] = static_cast<char>(0x80 | ((cp >> 6) & 63)); t[2] = static_cast<char>(0x80 | (cp & 63)); }
        else return;
        if (kstd::strlen(buf) + kstd::strlen(t) + 1 < cap) kstd::strcat_safe(buf, t, cap);
    }
    // Nome de arquivo seguro (sem barras nem controles), no maximo n bytes.
    static void safe_name(const char* in, char* out, size_t n) {
        size_t k = 0;
        for (size_t i = 0; in[i] && k + 1 < n; ++i) {
            uint8_t c = static_cast<uint8_t>(in[i]);
            if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
            out[k++] = static_cast<char>(c);
        }
        while (k > 0 && (static_cast<uint8_t>(out[k - 1]) & 0xC0) == 0x80) {   // nao corta no meio de um caractere
            size_t s = k - 1;
            while (s > 0 && (static_cast<uint8_t>(out[s]) & 0xC0) == 0x80) --s;
            size_t need = (static_cast<uint8_t>(out[s]) >= 0xF0) ? 4 : (static_cast<uint8_t>(out[s]) >= 0xE0) ? 3 : 2;
            if (k - s >= need) break;
            k = s;
        }
        out[k] = 0;
    }
    void base_name(char* out, size_t n) const {
        out[0] = 0;
        if (cur_ < 0) return;
        const char* nm = env_.fs->node(lib_[cur_]).name;
        size_t len = kstd::strlen(nm), dot = len;
        for (size_t i = 0; i < len; ++i) if (nm[i] == '.') dot = i;
        size_t k = 0;
        for (size_t i = 0; i < dot && k + 1 < n; ++i) out[k++] = nm[i];
        out[k] = 0;
    }
    bool write_file(const char* dir_path, const char* name, const void* data, size_t n) {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, dir_path);
        if (dir < 0) return false;
        int f = fs.find_child(dir, name);
        if (f < 0) f = fs.create(dir, name, false, "");
        if (f < 0 || fs.write_bin(f, data, n, false) != FsError::OK) return false;
        persist_to_boot_volume(fs, env_.info, f);
        return true;
    }
    void find_files(int dir, const char* suffix, kvec<int>& out, int depth) {
        if (dir < 0 || depth > 4 || out.size >= 64) return;
        OmniFS& fs = *env_.fs;
        kvec<int> kids;
        fs.children_of(dir, kids);
        for (size_t i = 0; i < kids.size && out.size < 64; ++i) {
            const OmniNode& n = fs.node(kids[i]);
            if (n.is_dir) find_files(kids[i], suffix, out, depth + 1);
            else if (kstd::ends_with(n.name, suffix)) out.push(kids[i]);
        }
        kids.release();
    }
    bool import_file(int node) {
        OmniFS& fs = *env_.fs;
        const OmniNode& n = fs.node(node);
        lume::Params t;
        char name[48] = "";
        if (!lume::parse(n.content, static_cast<size_t>(n.size_bytes), t, true, name, sizeof(name))) return false;
        return write_file(PRESET_DIR, n.name, n.content, static_cast<size_t>(n.size_bytes));
    }
    void load_user_presets() {
        nup_ = 0;
        if (!env_.fs) return;
        OmniFS& fs = *env_.fs;
        int dir = fs.resolve(PRESET_DIR, OmniFS::ROOT);
        if (dir < 0) return;
        kvec<int> kids;
        fs.children_of(dir, kids);
        for (size_t i = 0; i < kids.size && nup_ < MAX_UP; ++i) {
            const OmniNode& n = fs.node(kids[i]);
            if (n.is_dir || !kstd::ends_with(n.name, ".lumepreset")) continue;
            lume::Params t;
            char name[48] = "";
            if (!lume::parse(n.content, static_cast<size_t>(n.size_bytes), t, true, name, sizeof(name))) continue;
            if (!name[0]) { kstd::strcpy_safe(name, n.name, sizeof(name)); size_t l = kstd::strlen(name); if (l > 11) name[l - 11] = 0; }
            kstd::strcpy_safe(up_name_[nup_], name, sizeof(up_name_[0]));
            up_node_[nup_++] = kids[i];
        }
        kids.release();
    }
    void scan_dir(int dir, int depth) {
        if (dir < 0 || depth > 3 || nlib_ >= MAX_LIB) return;
        OmniFS& fs = *env_.fs;
        kvec<int> kids;
        fs.children_of(dir, kids);
        for (size_t i = 0; i < kids.size && nlib_ < MAX_LIB; ++i) {
            const OmniNode& n = fs.node(kids[i]);
            if (n.is_dir) { if (!kstd::streq(n.name, "exportados")) scan_dir(kids[i], depth + 1); continue; }
            if (!img::is_image_name(n.name) || !n.size_bytes) continue;
            bool dup = false;
            for (int k = 0; k < nlib_; ++k) if (lib_[k] == kids[i]) dup = true;
            if (dup) continue;
            lib_[nlib_] = kids[i]; thumb_[nlib_] = nullptr; thumb_tried_[nlib_] = false; ++nlib_;
        }
        kids.release();
    }
    void scan_library() {
        scanned_ = true;
        if (!env_.fs) return;
        scan_dir(env_.fs->resolve("/disco/fotos", OmniFS::ROOT), 0);
        scan_dir(env_.fs->resolve("/usuarios/admin/Imagens", OmniFS::ROOT), 0);
    }
    void make_thumb(int i) {
        thumb_tried_[i] = true;
        const OmniNode& n = env_.fs->node(lib_[i]);
        img::Image im;
        if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), im, nullptr)) return;
        uint32_t* t = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * TW * TH));
        if (t) {
            // recorte "cobrir" (preenche a miniatura inteira)
            int64_t sw = im.w, sh = im.h;
            if (sw * TH > sh * TW) sw = sh * TW / TH; else sh = sw * TH / TW;
            int64_t ox = (im.w - sw) / 2, oy = (im.h - sh) / 2;
            for (int32_t y = 0; y < TH; ++y)
                for (int32_t x = 0; x < TW; ++x) {
                    int64_t x0 = ox + x * sw / TW, x1 = ox + (x + 1) * sw / TW, y0 = oy + y * sh / TH, y1 = oy + (y + 1) * sh / TH;
                    if (x1 <= x0) x1 = x0 + 1;
                    if (y1 <= y0) y1 = y0 + 1;
                    uint32_t r = 0, g = 0, b = 0, c = 0;
                    for (int64_t yy = y0; yy < y1 && yy < im.h; ++yy)
                        for (int64_t xx = x0; xx < x1 && xx < im.w; ++xx) {
                            uint32_t p = im.px[static_cast<size_t>(yy) * static_cast<size_t>(im.w) + static_cast<size_t>(xx)];
                            r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; ++c;
                        }
                    if (!c) c = 1;
                    t[y * TW + x] = 0xFF000000u | ((r / c) << 16) | ((g / c) << 8) | (b / c);
                }
        }
        thumb_[i] = t;
        im.release();
    }
    void load_sidecar() {
        OmniFS& fs = *env_.fs;
        const OmniNode& n = fs.node(lib_[cur_]);
        char name[64];
        if (kstd::strlen(n.name) + 6 > sizeof(name)) return;
        kstd::strcpy_safe(name, n.name, sizeof(name));
        kstd::strcat_safe(name, ".lume", sizeof(name));
        int f = fs.find_child(n.parent_idx, name);
        if (f < 0) return;
        const OmniNode& s = fs.node(f);
        lume::Params t;
        if (lume::parse(s.content, static_cast<size_t>(s.size_bytes), t, false)) p_ = t;
        sidecar_dirty_ = false;
    }

    // ---- interacao no visualizador e na curva ----
    void view_press(int32_t mx, int32_t my) {
        if (img_r_.w <= 0) return;
        float u = lume::clampf(static_cast<float>(mx - img_r_.x) / static_cast<float>(img_r_.w), 0, 1);
        float v = lume::clampf(static_cast<float>(my - img_r_.y) / static_cast<float>(img_r_.h), 0, 1);
        int32_t sx = img_r_.x + static_cast<int32_t>(split_ * static_cast<float>(img_r_.w));
        if (compare_ && (mx - sx < 12 && sx - mx < 12)) { drag_ = D_SPLIT; drag_to(mx, my); return; }
        if (tab_ == T_OPTICS && !p_.auto_depth) { drag_ = D_FOCUS; p_.focus_x = u; p_.focus_y = v; commit("Ponto de foco", C_VIEW); return; }
        if (tab_ == T_MASKS && sel_mask_ >= 0 && p_.mask[sel_mask_].on && p_.mask[sel_mask_].kind != lume::MaskKind::SUBJECT) {
            const lume::Mask& m = p_.mask[sel_mask_];
            int32_t h1x = img_r_.x + static_cast<int32_t>(m.x1 * static_cast<float>(img_r_.w)), h1y = img_r_.y + static_cast<int32_t>(m.y1 * static_cast<float>(img_r_.h));
            int32_t d1 = (mx - h1x) * (mx - h1x) + (my - h1y) * (my - h1y);
            drag_ = d1 < 18 * 18 ? D_MASK1 : D_MASK0;
            drag_to(mx, my);
        }
    }
    void curve_press(int32_t mx, int32_t my) {
        if (curve_r_.w <= 0) return;
        float x = lume::clampf(static_cast<float>(mx - curve_r_.x) / static_cast<float>(curve_r_.w), 0, 1);
        float y = lume::clampf(1.0f - static_cast<float>(my - curve_r_.y) / static_cast<float>(curve_r_.h), 0, 1);
        int best = -1;
        int32_t bd = 14 * 14;
        for (int i = 0; i < p_.ncurve; ++i) {
            int32_t px = curve_r_.x + static_cast<int32_t>(p_.cx[i] * static_cast<float>(curve_r_.w));
            int32_t py = curve_r_.y + static_cast<int32_t>((1.0f - p_.cy[i]) * static_cast<float>(curve_r_.h));
            int32_t d = (mx - px) * (mx - px) + (my - py) * (my - py);
            if (d < bd) { bd = d; best = i; }
        }
        if (best < 0) best = lume::curve_insert(p_, x, y);
        curve_sel_ = best;
        if (best >= 0) { drag_ = D_CURVE; lume::curve_move(p_, best, x, y); commit("Curva", C_CURVE); }
    }
    void drag_to(int32_t mx, int32_t my) {
        if (drag_ == D_CURVE && curve_r_.w > 0 && curve_sel_ >= 0) {
            float x = lume::clampf(static_cast<float>(mx - curve_r_.x) / static_cast<float>(curve_r_.w), 0, 1);
            float y = lume::clampf(1.0f - static_cast<float>(my - curve_r_.y) / static_cast<float>(curve_r_.h), 0, 1);
            lume::curve_move(p_, curve_sel_, x, y);
            commit("Curva", C_CURVE);
            return;
        }
        if (img_r_.w <= 0) return;
        float u = lume::clampf(static_cast<float>(mx - img_r_.x) / static_cast<float>(img_r_.w), 0, 1);
        float v = lume::clampf(static_cast<float>(my - img_r_.y) / static_cast<float>(img_r_.h), 0, 1);
        if (drag_ == D_SPLIT) { split_ = u; redraw(); return; }
        if (drag_ == D_FOCUS) { p_.focus_x = u; p_.focus_y = v; commit("Ponto de foco", C_VIEW); return; }
        if ((drag_ == D_MASK0 || drag_ == D_MASK1) && sel_mask_ >= 0) {
            lume::Mask& m = p_.mask[sel_mask_];
            if (drag_ == D_MASK0) {
                if (m.kind == lume::MaskKind::RADIAL) { float dx = m.x1 - m.x0, dy = m.y1 - m.y0; m.x0 = u; m.y0 = v; m.x1 = u + dx; m.y1 = v + dy; }
                else { m.x0 = u; m.y0 = v; }
            } else { m.x1 = u; m.y1 = v; }
            commit("Máscara: posição", C_VIEW + 1);
        }
    }
    void slider_set(int i, int32_t mx) {
        int n = 0;
        const SDef* S = sliders(n);
        if (i < 0 || i >= n || sl_r_[i].w <= 0) return;
        float t = static_cast<float>(Ui::slider_value(sl_r_[i], mx, false, pct_)) / 1000.0f;
        float v = S[i].lo + (S[i].hi - S[i].lo) * t;
        float q = S[i].dec == 0 ? 1.0f : S[i].dec == 1 ? 0.1f : 0.01f;
        v = static_cast<float>(lume::floori(v / q + 0.5f)) * q;
        set_param(i, v);
    }
    void set_param(int i, float v) {
        int n = 0;
        const SDef* S = sliders(n);
        if (i < 0 || i >= n) return;
        v = lume::clampf(v, S[i].lo, S[i].hi);
        p_.*(S[i].f) = v;
        char label[48], val[24];
        kstd::strcpy_safe(label, S[i].label, sizeof(label));
        fmt_value(val, sizeof(val), v, S[i].dec, S[i].unit, S[i].bipolar);
        kstd::strcat_safe(label, " ", sizeof(label));
        kstd::strcat_safe(label, val, sizeof(label));
        commit(label, C_SL + i);
    }
    void mask_slider_set(int i, int32_t mx, bool reset) {
        int n = 0;
        const MDef* S = mask_sliders(n);
        if (i < 0 || i >= n || sel_mask_ < 0) return;
        float v = S[i].def;
        if (!reset) {
            if (msl_r_[i].w <= 0) return;
            float t = static_cast<float>(Ui::slider_value(msl_r_[i], mx, false, pct_)) / 1000.0f;
            v = S[i].lo + (S[i].hi - S[i].lo) * t;
            float q = S[i].dec == 0 ? 1.0f : 0.01f;
            v = static_cast<float>(lume::floori(v / q + 0.5f)) * q;
        }
        p_.mask[sel_mask_].*(S[i].f) = lume::clampf(v, S[i].lo, S[i].hi);
        char label[48] = "Máscara: ";
        kstd::strcat_safe(label, S[i].label, sizeof(label));
        commit(label, C_MSL + i);
    }

    // ---- desenho ----
    void slider_row(Ui& ui, Rect clip, int32_t& y, int i);
    void mask_slider_row(Ui& ui, Rect clip, int32_t& y, int i);
    void header(Ui& ui, Rect clip, int32_t& y, const char* text);
    void render_toolbar(Ui& ui, Rect r);
    void render_left(Ui& ui, Rect r);
    void render_viewer(Ui& ui, Rect r);
    void render_strip(Ui& ui, Rect r);
    void render_right(Ui& ui, Rect r);
    void render_curve(Ui& ui, Rect clip, int32_t& y, int32_t x, int32_t w);
    static bool inside(Rect clip, Rect r) { return r.y >= clip.y && r.bottom() <= clip.bottom(); }
};

// ====================================================================== cliques
inline void LumeApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    bool repeat = held_ == ctrl;                               // o desktop repete o clique enquanto arrasta
    held_ = ctrl;
    bool drag_ok = (ctrl >= C_SL && ctrl < C_SL + NSL) || (ctrl >= C_MSL && ctrl < C_MSL + 5) || ctrl == C_EXP_Q || ctrl == C_CURVE || ctrl == C_VIEW;
    if (repeat && !drag_ok) return;
    if (repeat && (ctrl == C_CURVE || ctrl == C_VIEW)) { drag_to(mx, my); return; }
    if (ctrl >= C_TAB && ctrl < C_TAB + static_cast<int32_t>(TABS)) { tab_ = static_cast<Tab>(ctrl - C_TAB); rscroll_ = 0; if (show_overlay_) dirty_ = true; }
    else if (ctrl >= C_SL && ctrl < C_SL + NSL) slider_set(ctrl - C_SL, mx);
    else if (ctrl >= C_SLR && ctrl < C_SLR + NSL) { int n = 0; const SDef* S = sliders(n); set_param(ctrl - C_SLR, S[ctrl - C_SLR].def); }
    else if (ctrl >= C_MSL && ctrl < C_MSL + 5) mask_slider_set(ctrl - C_MSL, mx, false);
    else if (ctrl >= C_MSLR && ctrl < C_MSLR + 5) mask_slider_set(ctrl - C_MSLR, mx, true);
    else if (ctrl >= C_LENS && ctrl <= C_LENS + lume::LENSES) {
        p_.lens_a = ctrl - C_LENS - 1;
        if (p_.lens_a >= 0) {
            const lume::LensProfile& L = lume::lens_profile(p_.lens_a);
            p_.focal = L.focal_lo;
        }
        char label[64] = "Lente: ";
        kstd::strcat_safe(label, p_.lens_a >= 0 ? lume::lens_profile(p_.lens_a).name : "nenhuma", sizeof(label));
        commit(label, -1);
    } else if (ctrl == C_LENS_B_PREV || ctrl == C_LENS_B_NEXT) {
        int b = p_.lens_b + (ctrl == C_LENS_B_NEXT ? 1 : -1);
        if (b < -1) b = lume::LENSES - 1;
        if (b >= lume::LENSES) b = -1;
        p_.lens_b = b;
        if (b >= 0 && p_.lens_mix <= 0) p_.lens_mix = 0.5f;
        commit("Mistura de lentes", -1);
    } else if (ctrl >= C_FILM && ctrl <= C_FILM + lume::FILMS) {
        p_.film = ctrl - C_FILM - 1;
        char label[64] = "Filme: ";
        kstd::strcat_safe(label, p_.film >= 0 ? lume::film_stock(p_.film).name : "nenhum", sizeof(label));
        commit(label, -1);
    } else if (ctrl >= C_MASK_SEL && ctrl < C_MASK_SEL + lume::MAX_MASKS) { sel_mask_ = ctrl - C_MASK_SEL; if (show_overlay_) dirty_ = true; }
    else if (ctrl >= C_EXP_FMT && ctrl < C_EXP_FMT + 5) fmt_ = ctrl - C_EXP_FMT;
    else if (ctrl >= C_EXP_SIZE && ctrl < C_EXP_SIZE + 4) size_ = ctrl - C_EXP_SIZE;
    else if (ctrl >= C_THUMB && ctrl < C_THUMB + MAX_LIB) select_photo(ctrl - C_THUMB);
    else if (ctrl >= C_PRESET && ctrl < C_PRESET + lume::BUILTIN_PRESETS + MAX_UP) apply_preset(ctrl - C_PRESET);
    else if (ctrl >= C_HIST && ctrl < C_HIST + MAX_HIST) goto_history(ctrl - C_HIST);
    else switch (ctrl) {
        case C_COMPARE: compare_ = !compare_; break;
        case C_UNDO: undo(); break;
        case C_REDO: redo(); break;
        case C_RESET: { p_ = lume::Params{}; sel_mask_ = -1; curve_sel_ = -1; sel_preset_ = -1; commit("Redefinir tudo", -1); break; }
        case C_AUTO_TONE: auto_tone(); break;
        case C_CLIPPING: show_clipping_ = !show_clipping_; dirty_ = true; break;
        case C_COPY_DEV: copy_develop(); break;
        case C_PASTE_DEV: paste_develop(); break;
        case C_AUTO_BLUR: auto_blur(); break;
        case C_AUTO_DEPTH:
            p_.auto_depth = !p_.auto_depth;
            if (p_.auto_depth && !eng_.has_depth()) eng_.estimate_subject();
            commit(p_.auto_depth ? "Profundidade automática" : "Profundidade manual", -1);
            break;
        case C_OVERLAY: show_overlay_ = !show_overlay_; dirty_ = true; break;
        case C_CURVE: curve_press(mx, my); break;
        case C_CURVE_DEL: if (curve_sel_ > 0 && curve_sel_ < p_.ncurve - 1) { lume::curve_remove(p_, curve_sel_); curve_sel_ = -1; commit("Curva: ponto removido", -1); } break;
        case C_CURVE_RESET: { lume::Params d; p_.ncurve = d.ncurve; for (int i = 0; i < lume::MAX_CURVE; ++i) { p_.cx[i] = d.cx[i]; p_.cy[i] = d.cy[i]; } curve_sel_ = -1; commit("Curva zerada", -1); break; }
        case C_VIEW: view_press(mx, my); break;
        case C_MASK_RADIAL: add_mask(lume::MaskKind::RADIAL); break;
        case C_MASK_LINEAR: add_mask(lume::MaskKind::LINEAR); break;
        case C_MASK_SUBJECT: add_mask(lume::MaskKind::SUBJECT); break;
        case C_MASK_DEL: if (sel_mask_ >= 0) { p_.mask[sel_mask_].on = false; sel_mask_ = -1; commit("Máscara excluída", -1); } break;
        case C_MASK_INV: if (sel_mask_ >= 0) { p_.mask[sel_mask_].invert = !p_.mask[sel_mask_].invert; commit("Máscara invertida", -1); } break;
        case C_PRESET_SAVE: {
            naming_ = true;
            kstd::strcpy_safe(name_buf_, "Minha predefinição ", sizeof(name_buf_));
            kstd::cat_u64(name_buf_, static_cast<uint64_t>(nup_ + 1), sizeof(name_buf_));
            break;
        }
        case C_NAME_OK: naming_ = false; if (name_buf_[0]) save_preset(name_buf_); break;
        case C_NAME_CANCEL: naming_ = false; break;
        case C_PRESET_IMPORT: import_presets(); break;
        case C_PRESET_SHARE: share_preset(); break;
        case C_EXPORT: export_photo(); break;
        case C_EXP_Q: if (qual_r_.w > 0) quality_ = 10 + Ui::slider_value(qual_r_, mx, false, pct_) * 90 / 1000; break;
        default: break;
    }
    redraw();
}

// ====================================================================== desenho
inline void LumeApp::header(Ui& ui, Rect clip, int32_t& y, const char* text) {
    y += ui.px(6);
    Rect r = {clip.x, y, clip.w, ui.px(22)};
    if (inside(clip, r)) ui.g->text(clip.x + ui.px(14), y + ui.px(3), text, ui.t->text2, ui.font(Type::body_bold));
    y += ui.px(24);
}

inline void LumeApp::slider_row(Ui& ui, Rect clip, int32_t& y, int i) {
    int n = 0;
    const SDef* S = sliders(n);
    Rect r = {clip.x + ui.px(14), y, clip.w - ui.px(28), ui.px(40)};
    y += ui.px(42);
    sl_r_[i] = {0, 0, 0, 0};
    if (!inside(clip, r)) return;
    Compositor& g = *ui.g;
    float v = p_.*(S[i].f);
    Rect lab = {r.x, r.y, r.w, ui.px(16)};
    bool hv = ui.hot(lab, Hit::APP, app_ctrl(WIN_LUME, C_SLR + i));   // clicar no nome volta ao padrao
    g.text(r.x, r.y, S[i].label, hv ? ui.t->accent : ui.t->text, ui.font(Type::caption));
    char val[24];
    fmt_value(val, sizeof(val), v, S[i].dec, S[i].unit, S[i].bipolar);
    g.text_right(r.right(), r.y, val, v != S[i].def ? ui.t->accent : ui.t->text3, ui.font(Font{11, Weight::SEMIBOLD, false, gfont::Family::UI, true}));
    Rect s = {r.x, r.y + ui.px(17), r.w, ui.px(20)};
    ui.slider(s, static_cast<int32_t>(lume::clampf((v - S[i].lo) / (S[i].hi - S[i].lo), 0, 1) * 1000.0f), Hit::APP, app_ctrl(WIN_LUME, C_SL + i));
    sl_r_[i] = s;
}

inline void LumeApp::mask_slider_row(Ui& ui, Rect clip, int32_t& y, int i) {
    int n = 0;
    const MDef* S = mask_sliders(n);
    Rect r = {clip.x + ui.px(14), y, clip.w - ui.px(28), ui.px(40)};
    y += ui.px(42);
    msl_r_[i] = {0, 0, 0, 0};
    if (!inside(clip, r) || sel_mask_ < 0) return;
    Compositor& g = *ui.g;
    float v = p_.mask[sel_mask_].*(S[i].f);
    Rect lab = {r.x, r.y, r.w, ui.px(16)};
    bool hv = ui.hot(lab, Hit::APP, app_ctrl(WIN_LUME, C_MSLR + i));
    g.text(r.x, r.y, S[i].label, hv ? ui.t->accent : ui.t->text, ui.font(Type::caption));
    char val[24];
    fmt_value(val, sizeof(val), v, S[i].dec, S[i].unit, S[i].bipolar);
    g.text_right(r.right(), r.y, val, v != S[i].def ? ui.t->accent : ui.t->text3, ui.font(Font{11, Weight::SEMIBOLD, false, gfont::Family::UI, true}));
    Rect s = {r.x, r.y + ui.px(17), r.w, ui.px(20)};
    ui.slider(s, static_cast<int32_t>(lume::clampf((v - S[i].lo) / (S[i].hi - S[i].lo), 0, 1) * 1000.0f), Hit::APP, app_ctrl(WIN_LUME, C_MSL + i));
    msl_r_[i] = s;
}

inline void LumeApp::render(Ui& ui, Rect b, bool focused) {
    (void)focused;
    pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(b, t.dark ? rgba(24, 24, 28) : rgba(232, 232, 236));
    int32_t th = ui.px(42), fh = ui.px(84);
    int32_t rw = kstd::min_i32(ui.px(300), b.w * 30 / 100);
    int32_t lw = b.w >= ui.px(980) ? ui.px(200) : 0;
    Rect top = {b.x, b.y, b.w, th};
    Rect left = {b.x, b.y + th, lw, b.h - th};
    Rect right = {b.right() - rw, b.y + th, rw, b.h - th};
    Rect center = {b.x + lw, b.y + th, b.w - lw - rw, b.h - th};
    render_toolbar(ui, top);
    if (lw) render_left(ui, left);
    render_viewer(ui, {center.x, center.y, center.w, center.h - fh});
    render_strip(ui, {center.x, center.bottom() - fh, center.w, fh});
    render_right(ui, right);
}

inline void LumeApp::render_toolbar(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(30, 30, 35) : rgba(244, 244, 247));
    g.hline(r.x, r.right(), r.bottom() - 1, t.divider);
    g.icon(r.x + ui.px(14), r.y + (r.h - ui.px(18)) / 2, ui.px(18), gfont::ICON_IMAGE, t.accent);
    char title[120] = "Lume";
    if (cur_ >= 0 && src_.px) {
        kstd::strcpy_safe(title, env_.fs->node(lib_[cur_]).name, sizeof(title));
        kstd::strcat_safe(title, "  ·  ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(src_.w), sizeof(title));
        kstd::strcat_safe(title, " × ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(src_.h), sizeof(title));
    }
    int32_t bx = r.right() - ui.px(8);
    struct B { const char* l; int32_t c; int32_t w; bool on; };
    const B bs[6] = {{"Redefinir", C_RESET, 84, false}, {"Refazer", C_REDO, 74, false}, {"Desfazer", C_UNDO, 80, false}, {"Corte", C_CLIPPING, 64, show_clipping_}, {"Auto Tom", C_AUTO_TONE, 84, false}, {"Antes/depois", C_COMPARE, 108, compare_}};
    for (const B& bb : bs) {
        int32_t w = ui.px(bb.w);
        bx -= w + ui.px(5);
        bool en = bb.c == C_UNDO ? hpos_ > 1 : bb.c == C_REDO ? hpos_ < nhist_ : true;
        ui.button({bx, r.y + ui.px(6), w, r.h - ui.px(12)}, bb.l, Hit::APP, app_ctrl(WIN_LUME, bb.c), bb.on ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, 0xFFFF, en);
    }
    g.text(r.x + ui.px(42), g.vcenter(r, ui.font(Type::body_bold)), title, t.text, ui.font(Type::body_bold), bx - r.x - ui.px(56));
}

inline void LumeApp::render_left(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(28, 28, 33) : rgba(240, 240, 244));
    g.vline(r.right() - 1, r.y, r.bottom(), t.divider);
    ui.hot(r, Hit::APP, app_ctrl(WIN_LUME, C_LPANEL));          // fundo: a roda rola este painel
    Rect saved = g.clip();
    g.set_clip(r.intersect(saved));
    int32_t y = r.y - lscroll_;
    header(ui, r, y, "Predefinições");
    int32_t rows_h = ui.px(24);
    int total = lume::BUILTIN_PRESETS + nup_;
    for (int i = 0; i < total; ++i) {
        Rect it = {r.x + ui.px(8), y, r.w - ui.px(16), rows_h - ui.px(2)};
        if (!inside(r, it)) { y += rows_h; continue; }
        bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_LUME, C_PRESET + i));
        if (i == sel_preset_) g.fill_round(it, ui.px(5), t.accent_soft);
        else if (hv) g.fill_round(it, ui.px(5), t.hover);
        const char* nm = i < lume::BUILTIN_PRESETS ? lume::builtin_preset_name(i) : up_name_[i - lume::BUILTIN_PRESETS];
        g.icon(it.x + ui.px(6), it.y + (it.h - ui.px(12)) / 2, ui.px(12), i < lume::BUILTIN_PRESETS ? gfont::ICON_STAR : gfont::ICON_USER, t.text3);
        g.text(it.x + ui.px(24), g.vcenter(it, ui.font(Type::caption)), nm, t.text, ui.font(Type::caption), it.w - ui.px(28));
        y += rows_h;
    }
    y += ui.px(4);
    if (naming_) {
        Rect f = {r.x + ui.px(8), y, r.w - ui.px(16), ui.px(28)};
        if (inside(r, f)) ui.text_field(f, name_buf_, "Nome da predefinição", true);
        y += ui.px(32);
        int32_t bw = (r.w - ui.px(22)) / 2;
        Rect b0 = {r.x + ui.px(8), y, bw, ui.px(26)};
        if (inside(r, b0)) {
            ui.button(b0, "Salvar", Hit::APP, app_ctrl(WIN_LUME, C_NAME_OK), Ui::Btn::PRIMARY);
            ui.button({r.x + ui.px(14) + bw, y, bw, ui.px(26)}, "Cancelar", Hit::APP, app_ctrl(WIN_LUME, C_NAME_CANCEL));
        }
        y += ui.px(32);
    } else {
        // v4.5 a11y: 3 botoes numa linha so quando os rotulos cabem; senao 2 + 1 (sem "Compart." cortado)
        const int32_t need = ui.g->text_width("Compartilhar", ui.font(Type::body_med)) + ui.px(14);
        const bool one = (r.w - ui.px(28)) / 3 >= need;
        int32_t bw = one ? (r.w - ui.px(28)) / 3 : (r.w - ui.px(22)) / 2;
        Rect b0 = {r.x + ui.px(8), y, bw, ui.px(26)};
        if (inside(r, b0)) {
            ui.button(b0, "Salvar", Hit::APP, app_ctrl(WIN_LUME, C_PRESET_SAVE), Ui::Btn::SECONDARY);
            ui.button({r.x + ui.px(14) + bw, y, bw, ui.px(26)}, "Importar", Hit::APP, app_ctrl(WIN_LUME, C_PRESET_IMPORT), Ui::Btn::SECONDARY);
            Rect b2 = one ? Rect{r.x + ui.px(20) + 2 * bw, y, bw, ui.px(26)} : Rect{r.x + ui.px(8), y + ui.px(32), 2 * bw + ui.px(6), ui.px(26)};
            if (inside(r, b2)) ui.button(b2, "Compartilhar", Hit::APP, app_ctrl(WIN_LUME, C_PRESET_SHARE), Ui::Btn::SECONDARY, 0xFFFF, sel_preset_ >= 0);
        }
        y += ui.px(one ? 32 : 64);
    }
    if (y >= r.y && y < r.bottom()) g.hline(r.x + ui.px(8), r.right() - ui.px(8), y, t.divider);
    header(ui, r, y, "Histórico");
    for (int i = nhist_ - 1; i >= 0 && hist_; --i) {
        Rect it = {r.x + ui.px(8), y, r.w - ui.px(16), ui.px(22)};
        if (!inside(r, it)) { y += ui.px(23); continue; }
        bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_LUME, C_HIST + i));
        if (i == hpos_ - 1) g.fill_round(it, ui.px(5), t.accent_soft);
        else if (hv) g.fill_round(it, ui.px(5), t.hover);
        g.text(it.x + ui.px(8), g.vcenter(it, ui.font(Type::caption)), hist_[i].label, i < hpos_ ? t.text : t.text3, ui.font(Type::caption), it.w - ui.px(12));
        y += ui.px(23);
    }
    int32_t content_h = y + lscroll_ - r.y;
    lscroll_ = content_h <= r.h ? 0 : kstd::min_i32(lscroll_, content_h - r.h + ui.px(12));
    g.set_clip(saved);
}

inline void LumeApp::render_viewer(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(16, 16, 19) : rgba(206, 206, 212));
    img_r_ = {0, 0, 0, 0};
    if (cur_ < 0 || !src_.px) {
        g.text_center(r, nlib_ ? "Escolha uma foto na tira abaixo" : "Nenhuma foto em /disco/fotos nem em /usuarios/admin/Imagens", t.text2, ui.font(Type::body));
        return;
    }
    int32_t pad = ui.px(14);
    int32_t aw = kstd::min_i32(r.w - 2 * pad, 1200), ah = kstd::min_i32(r.h - 2 * pad, 900);
    if (aw < 16 || ah < 16) return;
    int32_t W = aw, H = static_cast<int32_t>(static_cast<int64_t>(aw) * src_.h / src_.w);
    if (H > ah) { H = ah; W = static_cast<int32_t>(static_cast<int64_t>(ah) * src_.w / src_.h); }
    if (W > src_.w) { W = src_.w; H = src_.h; }
    W = kstd::max_i32(8, W); H = kstd::max_i32(8, H);
    if (W != vw_ || H != vh_) prepare_preview(W, H);
    if (!view_) return;
    if (dirty_) render_now();
    Rect ir = {r.x + (r.w - vw_) / 2, r.y + (r.h - vh_) / 2, vw_, vh_};
    img_r_ = ir;
    ui.hot(ir, Hit::APP, app_ctrl(WIN_LUME, C_VIEW));
    if (compare_ && before_) {
        int32_t sw = kstd::clamp_i32(static_cast<int32_t>(split_ * static_cast<float>(vw_)), 0, vw_);
        g.blit(ir.x, ir.y, before_, sw, vh_, vw_);
        g.blit(ir.x + sw, ir.y, view_ + sw, vw_ - sw, vh_, vw_);
        g.vline(ir.x + sw, ir.y, ir.bottom(), rgba(255, 255, 255, 220));
        g.fill_circle(static_cast<float>(ir.x + sw), static_cast<float>(ir.y + vh_ / 2), static_cast<float>(ui.px(9)), rgba(255, 255, 255, 230));
        Font f = ui.font(Type::caption);
        g.fill_round({ir.x + ui.px(8), ir.y + ui.px(8), ui.px(56), ui.px(20)}, ui.px(10), rgba(0, 0, 0, 150));
        g.text_center({ir.x + ui.px(8), ir.y + ui.px(8), ui.px(56), ui.px(20)}, "Antes", rgba(255, 255, 255), f);
        g.fill_round({ir.right() - ui.px(72), ir.y + ui.px(8), ui.px(64), ui.px(20)}, ui.px(10), rgba(0, 0, 0, 150));
        g.text_center({ir.right() - ui.px(72), ir.y + ui.px(8), ui.px(64), ui.px(20)}, "Depois", rgba(255, 255, 255), f);
    } else {
        g.blit(ir.x, ir.y, view_, vw_, vh_, vw_);
    }
    // ponto de foco (manual)
    if (tab_ == T_OPTICS && !p_.auto_depth) {
        float fx = static_cast<float>(ir.x) + p_.focus_x * static_cast<float>(vw_), fy = static_cast<float>(ir.y) + p_.focus_y * static_cast<float>(vh_);
        g.stroke_circle(fx, fy, static_cast<float>(ui.px(14)), 2.0f, rgba(255, 255, 255, 230));
        g.fill_circle(fx, fy, static_cast<float>(ui.px(3)), rgba(255, 255, 255, 230));
    }
    // alcas da mascara
    if (tab_ == T_MASKS && sel_mask_ >= 0 && p_.mask[sel_mask_].on && p_.mask[sel_mask_].kind != lume::MaskKind::SUBJECT) {
        const lume::Mask& m = p_.mask[sel_mask_];
        float x0 = static_cast<float>(ir.x) + m.x0 * static_cast<float>(vw_), y0 = static_cast<float>(ir.y) + m.y0 * static_cast<float>(vh_);
        float x1 = static_cast<float>(ir.x) + m.x1 * static_cast<float>(vw_), y1 = static_cast<float>(ir.y) + m.y1 * static_cast<float>(vh_);
        g.line(x0, y0, x1, y1, 1.5f, rgba(255, 255, 255, 200));
        g.fill_circle(x0, y0, static_cast<float>(ui.px(6)), t.accent);
        g.stroke_circle(x0, y0, static_cast<float>(ui.px(6)), 1.5f, rgba(255, 255, 255));
        g.fill_circle(x1, y1, static_cast<float>(ui.px(5)), rgba(255, 255, 255));
    }
}

inline void LumeApp::render_strip(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(26, 26, 31) : rgba(238, 238, 242));
    g.hline(r.x, r.right(), r.y, t.divider);
    ui.hot(r, Hit::APP, app_ctrl(WIN_LUME, C_STRIP));
    int32_t ch = r.h - ui.px(16), cw = ch * 3 / 2, gap = ui.px(8);
    int32_t fit = kstd::max_i32(1, (r.w - gap) / (cw + gap));
    if (cur_ >= 0 && strip_follow_) {
        strip_follow_ = false;
        if (cur_ < strip_first_) strip_first_ = cur_;
        if (cur_ >= strip_first_ + fit) strip_first_ = cur_ - fit + 1;
    }
    strip_first_ = kstd::clamp_i32(strip_first_, 0, kstd::max_i32(0, nlib_ - fit));
    int32_t x = r.x + gap;
    for (int i = strip_first_; i < nlib_ && i < strip_first_ + fit; ++i) {
        Rect c = {x, r.y + ui.px(8), cw, ch};
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_LUME, C_THUMB + i));
        g.fill_round(c, ui.px(4), t.dark ? rgba(40, 40, 46) : rgba(214, 214, 220));
        if (thumb_[i]) g.blit_scaled({c.x + ui.px(2), c.y + ui.px(2), c.w - ui.px(4), c.h - ui.px(4)}, thumb_[i], TW, TH, TW);
        else g.icon(c.x + (c.w - ui.px(18)) / 2, c.y + (c.h - ui.px(18)) / 2, ui.px(18), gfont::ICON_IMAGE, t.text3);
        if (i == cur_) g.stroke_round(c, ui.px(4), t.accent, 2.0f);
        else if (hv) g.stroke_round(c, ui.px(4), t.border_strong, 1.0f);
        x += cw + gap;
    }
}

inline void LumeApp::render_curve(Ui& ui, Rect clip, int32_t& y, int32_t x, int32_t w) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    Rect cr = {x, y, w, w};
    y += w + ui.px(8);
    curve_r_ = {0, 0, 0, 0};
    if (!inside(clip, cr)) return;
    curve_r_ = cr;
    g.fill_rect(cr, t.dark ? rgba(18, 18, 22) : rgba(250, 250, 252));
    // histograma de luminancia ao fundo
    for (int32_t i = 0; i < cr.w; ++i) {
        int bin = i * 256 / cr.w;
        int32_t hgt = static_cast<int32_t>(static_cast<uint64_t>(histo_.l[bin]) * static_cast<uint64_t>(cr.h) / (histo_.peak ? histo_.peak : 1));
        hgt = kstd::min_i32(hgt, cr.h);
        if (hgt > 0) g.vline(cr.x + i, cr.bottom() - hgt, cr.bottom(), t.dark ? rgba(255, 255, 255, 22) : rgba(0, 0, 0, 18));
    }
    for (int k = 1; k < 4; ++k) {
        g.vline(cr.x + cr.w * k / 4, cr.y, cr.bottom(), t.divider);
        g.hline(cr.x, cr.right(), cr.y + cr.h * k / 4, t.divider);
    }
    g.line(static_cast<float>(cr.x), static_cast<float>(cr.bottom()), static_cast<float>(cr.right()), static_cast<float>(cr.y), 1.0f, t.dark ? rgba(255, 255, 255, 40) : rgba(0, 0, 0, 40));
    float px0 = static_cast<float>(cr.x), py0 = static_cast<float>(cr.bottom()) - lume::curve_eval(p_, 0) * static_cast<float>(cr.h);
    for (int s = 1; s <= 64; ++s) {
        float xx = static_cast<float>(s) / 64.0f;
        float px1 = static_cast<float>(cr.x) + xx * static_cast<float>(cr.w), py1 = static_cast<float>(cr.bottom()) - lume::curve_eval(p_, xx) * static_cast<float>(cr.h);
        g.line(px0, py0, px1, py1, 2.0f, t.text);
        px0 = px1; py0 = py1;
    }
    for (int i = 0; i < p_.ncurve; ++i) {
        float cx = static_cast<float>(cr.x) + p_.cx[i] * static_cast<float>(cr.w), cy = static_cast<float>(cr.bottom()) - p_.cy[i] * static_cast<float>(cr.h);
        if (i == curve_sel_) g.fill_circle(cx, cy, static_cast<float>(ui.px(6)), t.accent);
        g.stroke_circle(cx, cy, static_cast<float>(ui.px(5)), 1.5f, t.text);
    }
    g.stroke_round(cr, 0, t.border, 1.0f);
    ui.hot(cr, Hit::APP, app_ctrl(WIN_LUME, C_CURVE));
}

inline void LumeApp::render_right(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(28, 28, 33) : rgba(240, 240, 244));
    g.vline(r.x, r.y, r.bottom(), t.divider);
    ui.hot(r, Hit::APP, app_ctrl(WIN_LUME, C_RPANEL));
    // histograma
    Rect hr = {r.x + ui.px(12), r.y + ui.px(8), r.w - ui.px(24), ui.px(62)};
    g.fill_round(hr, ui.px(6), t.dark ? rgba(16, 16, 20) : rgba(252, 252, 254));
    if (view_) {
        for (int32_t i = 0; i < hr.w - ui.px(8); ++i) {
            int bin = i * 256 / (hr.w - ui.px(8));
            int32_t base = hr.bottom() - ui.px(4), maxh = hr.h - ui.px(8);
            auto hh = [&](uint32_t v) { return kstd::min_i32(maxh, static_cast<int32_t>(static_cast<uint64_t>(v) * static_cast<uint64_t>(maxh) / (histo_.peak ? histo_.peak : 1))); };
            int32_t xx = hr.x + ui.px(4) + i;
            g.vline(xx, base - hh(histo_.r[bin]), base, rgba(255, 80, 80, 120));
            g.vline(xx, base - hh(histo_.g[bin]), base, rgba(80, 220, 120, 110));
            g.vline(xx, base - hh(histo_.b[bin]), base, rgba(90, 140, 255, 120));
        }
    }
    // abas (2 linhas)
    static constexpr const char* TAB_NAME[TABS] = {"Básico", "Curva", "Detalhe", "Óptica", "Filme", "Máscaras", "Exportar"};
    int32_t ty = hr.bottom() + ui.px(10);
    for (int row = 0; row < 2; ++row) {
        int first = row == 0 ? 0 : 4, count = row == 0 ? 4 : 3;
        int32_t tw = (r.w - ui.px(24) - (count - 1) * ui.px(4)) / count;
        for (int k = 0; k < count; ++k) {
            int i = first + k;
            Rect tr = {r.x + ui.px(12) + k * (tw + ui.px(4)), ty, tw, ui.px(26)};
            bool hv = ui.hot(tr, Hit::APP, app_ctrl(WIN_LUME, C_TAB + i));
            g.fill_round(tr, ui.px(6), i == tab_ ? t.accent : (hv ? t.hover : (t.dark ? rgba(255, 255, 255, 10) : rgba(0, 0, 0, 8))));
            g.text_center(tr, TAB_NAME[i], i == tab_ ? t.on_accent : t.text, ui.font(Type::caption));
        }
        ty += ui.px(30);
    }
    Rect c = {r.x, ty + ui.px(2), r.w, r.bottom() - ty - ui.px(2)};
    Rect saved = g.clip();
    g.set_clip(c.intersect(saved));
    int32_t y = c.y - rscroll_;
    int32_t pad = ui.px(14);
    auto text_line = [&](const char* s, Color col) {
        Rect lr = {c.x, y, c.w, ui.px(18)};
        if (inside(c, lr)) g.text(c.x + pad, y, s, col, ui.font(Type::caption), c.w - 2 * pad);
        y += ui.px(18);
    };
    auto button_row = [&](const char* label, int32_t ctrl, Ui::Btn style, bool enabled) {
        Rect br = {c.x + pad, y, c.w - 2 * pad, ui.px(30)};
        if (inside(c, br)) ui.button(br, label, Hit::APP, app_ctrl(WIN_LUME, ctrl), style, 0xFFFF, enabled);
        y += ui.px(36);
    };
    auto toggle_row = [&](const char* label, bool on, int32_t ctrl) {
        Rect tr = {c.x + pad, y, c.w - 2 * pad, ui.px(28)};
        if (inside(c, tr)) {
            g.text(tr.x, g.vcenter(tr, ui.font(Type::caption)), label, t.text, ui.font(Type::caption), tr.w - ui.px(56));
            ui.toggle({tr.right() - ui.px(44), tr.y + (tr.h - ui.px(22)) / 2, ui.px(44), ui.px(22)}, on, Hit::APP, app_ctrl(WIN_LUME, ctrl), label);
        }
        y += ui.px(32);
    };
    auto choice = [&](Rect cr, const char* label, bool on, int32_t ctrl) {
        if (!inside(c, cr)) return;
        bool hv = ui.hot(cr, Hit::APP, app_ctrl(WIN_LUME, ctrl));
        g.fill_round(cr, ui.px(6), on ? t.accent_soft : (hv ? t.hover : (t.dark ? rgba(255, 255, 255, 8) : rgba(0, 0, 0, 6))));
        if (on) g.stroke_round(cr, ui.px(6), t.accent, 1.0f);
        g.text(cr.x + ui.px(8), g.vcenter(cr, ui.font(Type::caption)), label, t.text, ui.font(Type::caption), cr.w - ui.px(12));
    };
    for (int i = 0; i < NSL; ++i) sl_r_[i] = {0, 0, 0, 0};
    for (auto& m : msl_r_) m = {0, 0, 0, 0};
    curve_r_ = {0, 0, 0, 0};
    qual_r_ = {0, 0, 0, 0};
    switch (tab_) {
        case T_BASIC:
            header(ui, c, y, "Balanço de branco");
            slider_row(ui, c, y, 6); slider_row(ui, c, y, 7);
            header(ui, c, y, "Tom");
            for (int i = 0; i < 6; ++i) slider_row(ui, c, y, i);
            header(ui, c, y, "Presença");
            slider_row(ui, c, y, 8); slider_row(ui, c, y, 9);
            text_line("Clique no nome de um ajuste para voltar ao padrão.", t.text3);
            break;
        case T_CURVE: {
            header(ui, c, y, "Curva de tons (RGB)");
            render_curve(ui, c, y, c.x + pad, c.w - 2 * pad);
            text_line("Clique na curva para criar um ponto e arraste.", t.text3);
            text_line("Os pontos das pontas só sobem ou descem.", t.text3);
            y += ui.px(6);
            button_row("Remover ponto", C_CURVE_DEL, Ui::Btn::SECONDARY, curve_sel_ > 0 && curve_sel_ < p_.ncurve - 1);
            button_row("Zerar curva", C_CURVE_RESET, Ui::Btn::SECONDARY, !p_.curve_identity());
            break;
        }
        case T_DETAIL:
            header(ui, c, y, "Nitidez");
            slider_row(ui, c, y, 10); slider_row(ui, c, y, 11);
            header(ui, c, y, "Redução de ruído");
            slider_row(ui, c, y, 12); slider_row(ui, c, y, 13);
            header(ui, c, y, "Correção de lente (manual)");
            slider_row(ui, c, y, 14); slider_row(ui, c, y, 15); slider_row(ui, c, y, 16);
            header(ui, c, y, "Vinheta");
            slider_row(ui, c, y, 17); slider_row(ui, c, y, 18); slider_row(ui, c, y, 19);
            header(ui, c, y, "Granulação");
            slider_row(ui, c, y, 20); slider_row(ui, c, y, 21); slider_row(ui, c, y, 22);
            break;
        case T_OPTICS: {
            header(ui, c, y, "Desfoque e profundidade");
            button_row("Desfoque automático", C_AUTO_BLUR, Ui::Btn::PRIMARY, true);
            toggle_row("Profundidade automática (estimada)", p_.auto_depth, C_AUTO_DEPTH);
            toggle_row("Mostrar mapa de desfoque", show_overlay_, C_OVERLAY);
            slider_row(ui, c, y, 27);
            if (!p_.auto_depth) slider_row(ui, c, y, 28);
            slider_row(ui, c, y, 29);
            text_line(p_.auto_depth ? "Estimativa por nitidez, pele e posição (sem IA)." : "Clique na foto para escolher o ponto de foco.", t.text3);
            header(ui, c, y, "Perfil de lente (simulação)");
            for (int i = -1; i < lume::LENSES; ++i) {
                Rect lr = {c.x + pad, y, c.w - 2 * pad, ui.px(26)};
                choice(lr, i < 0 ? "Nenhum" : lume::lens_profile(i).name, p_.lens_a == i, C_LENS + i + 1);
                y += ui.px(29);
            }
            if (p_.lens_a >= 0) {
                const char* dsc = lume::lens_profile(p_.lens_a).desc;
                Rect dr = {c.x, y, c.w, ui.px(34)};
                if (inside(c, dr)) g.text_wrapped({c.x + pad, y, c.w - 2 * pad, ui.px(34)}, dsc, t.text3, ui.font(Type::caption));
                y += ui.px(38);
                Rect br = {c.x + pad, y, c.w - 2 * pad, ui.px(28)};
                if (inside(c, br)) {
                    g.text(br.x, g.vcenter(br, ui.font(Type::caption)), "Misturar com:", t.text2, ui.font(Type::caption));
                    int32_t bs = ui.px(26);
                    ui.icon_button({br.right() - 2 * bs - ui.px(4), br.y, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_LUME, C_LENS_B_PREV));
                    ui.icon_button({br.right() - bs, br.y, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_LUME, C_LENS_B_NEXT));
                }
                y += ui.px(30);
                text_line(p_.lens_b >= 0 ? lume::lens_profile(p_.lens_b).name : "(nenhuma)", p_.lens_b >= 0 ? t.accent : t.text3);
                if (p_.lens_b >= 0) slider_row(ui, c, y, 23);
                slider_row(ui, c, y, 24);
                slider_row(ui, c, y, 25);
                bool zoom = lume::lens_profile(p_.lens_a).focal_hi > lume::lens_profile(p_.lens_a).focal_lo ||
                            (p_.lens_b >= 0 && lume::lens_profile(p_.lens_b).focal_hi > lume::lens_profile(p_.lens_b).focal_lo);
                if (zoom) slider_row(ui, c, y, 26);
            }
            break;
        }
        case T_FILM: {
            header(ui, c, y, "Filme (inspirado em Kodak)");
            int32_t colw = (c.w - 2 * pad - ui.px(6)) / 2;
            for (int i = -1; i < lume::FILMS; i += 2) {
                for (int k = 0; k < 2; ++k) {
                    int f = i + k;
                    if (f >= lume::FILMS) break;
                    Rect fr = {c.x + pad + k * (colw + ui.px(6)), y, colw, ui.px(26)};
                    choice(fr, f < 0 ? "Nenhum" : lume::film_stock(f).name, p_.film == f, C_FILM + f + 1);
                }
                y += ui.px(29);
            }
            if (p_.film >= 0) {
                const lume::FilmStock& s = lume::film_stock(p_.film);
                text_line(s.kind, t.accent);
                Rect dr = {c.x, y, c.w, ui.px(34)};
                if (inside(c, dr)) g.text_wrapped({c.x + pad, y, c.w - 2 * pad, ui.px(34)}, s.desc, t.text3, ui.font(Type::caption));
                y += ui.px(38);
                for (int i = 30; i < 36; ++i) slider_row(ui, c, y, i);
            }
            text_line("Aproximação visual, não medição do filme real.", t.text3);
            break;
        }
        case T_MASKS: {
            header(ui, c, y, "Ajustes locais");
            int32_t bw = (c.w - 2 * pad - ui.px(12)) / 3;
            Rect b0 = {c.x + pad, y, bw, ui.px(28)};
            if (inside(c, b0)) {
                ui.button(b0, "+ Radial", Hit::APP, app_ctrl(WIN_LUME, C_MASK_RADIAL));
                ui.button({b0.x + bw + ui.px(6), y, bw, ui.px(28)}, "+ Linear", Hit::APP, app_ctrl(WIN_LUME, C_MASK_LINEAR));
                ui.button({b0.x + 2 * (bw + ui.px(6)), y, bw, ui.px(28)}, "+ Assunto", Hit::APP, app_ctrl(WIN_LUME, C_MASK_SUBJECT));
            }
            y += ui.px(36);
            int shown = 0;
            for (int i = 0; i < lume::MAX_MASKS; ++i) {
                if (!p_.mask[i].on) continue;
                ++shown;
                static constexpr const char* KN[3] = {"Radial", "Linear", "Assunto (automático)"};
                char nm[48] = "";
                kstd::cat_u64(nm, static_cast<uint64_t>(i + 1), sizeof(nm));
                kstd::strcat_safe(nm, ". ", sizeof(nm));
                kstd::strcat_safe(nm, KN[static_cast<int>(p_.mask[i].kind)], sizeof(nm));
                if (p_.mask[i].invert) kstd::strcat_safe(nm, " (invertida)", sizeof(nm));
                choice({c.x + pad, y, c.w - 2 * pad, ui.px(26)}, nm, sel_mask_ == i, C_MASK_SEL + i);
                y += ui.px(29);
            }
            if (!shown) text_line("Nenhuma máscara. Crie uma acima.", t.text3);
            if (sel_mask_ >= 0 && p_.mask[sel_mask_].on) {
                toggle_row("Inverter", p_.mask[sel_mask_].invert, C_MASK_INV);
                toggle_row("Mostrar máscara", show_overlay_, C_OVERLAY);
                for (int i = 0; i < 5; ++i) mask_slider_row(ui, c, y, i);
                button_row("Excluir máscara", C_MASK_DEL, Ui::Btn::SECONDARY, true);
                if (p_.mask[sel_mask_].kind != lume::MaskKind::SUBJECT) text_line("Arraste os pontos na foto para posicionar.", t.text3);
                else text_line("O assunto é estimado (nitidez, pele, posição).", t.text3);
            }
            break;
        }
        case T_EXPORT: {
            header(ui, c, y, "Formato");
            int32_t fw = (c.w - 2 * pad - 4 * ui.px(4)) / 5;
            for (int i = 0; i < 5; ++i) choice({c.x + pad + i * (fw + ui.px(4)), y, fw, ui.px(26)}, FMT_NAME[i], fmt_ == i, C_EXP_FMT + i);
            y += ui.px(32);
            if (fmt_ == 0) {
                Rect qr = {c.x + pad, y, c.w - 2 * pad, ui.px(40)};
                if (inside(c, qr)) {
                    g.text(qr.x, qr.y, "Qualidade", t.text, ui.font(Type::caption));
                    char q[8] = "";
                    kstd::cat_u64(q, static_cast<uint64_t>(quality_), sizeof(q));
                    g.text_right(qr.right(), qr.y, q, t.accent, ui.font(Type::caption));
                    qual_r_ = {qr.x, qr.y + ui.px(17), qr.w, ui.px(20)};
                    ui.slider(qual_r_, (quality_ - 10) * 1000 / 90, Hit::APP, app_ctrl(WIN_LUME, C_EXP_Q));
                }
                y += ui.px(44);
            }
            header(ui, c, y, "Tamanho");
            int32_t sw = (c.w - 2 * pad - 3 * ui.px(4)) / 4;
            for (int i = 0; i < 4; ++i) choice({c.x + pad + i * (sw + ui.px(4)), y, sw, ui.px(26)}, SIZE_NAME[i], size_ == i, C_EXP_SIZE + i);
            y += ui.px(34);
            char dest[160] = "Destino: ";
            kstd::strcat_safe(dest, EXPORT_DIR, sizeof(dest));
            text_line(dest, t.text2);
            text_line("O original não é alterado.", t.text3);
            y += ui.px(4);
            button_row("Exportar", C_EXPORT, Ui::Btn::PRIMARY, src_.px != nullptr);
            if (export_path_[0]) {
                text_line("Último arquivo:", t.text2);
                text_line(export_path_, t.accent);
                char info[64] = "";
                kstd::cat_u64(info, static_cast<uint64_t>(export_w_), sizeof(info));
                kstd::strcat_safe(info, " × ", sizeof(info));
                kstd::cat_u64(info, static_cast<uint64_t>(export_h_), sizeof(info));
                kstd::strcat_safe(info, " · ", sizeof(info));
                kstd::cat_u64(info, static_cast<uint64_t>((export_bytes_ + 1023) / 1024), sizeof(info));
                kstd::strcat_safe(info, " KiB", sizeof(info));
                text_line(info, t.text3);
            }
            break;
        }
        default: break;
    }
    int32_t content_h = y + rscroll_ - c.y;
    rscroll_ = content_h <= c.h ? 0 : kstd::min_i32(rscroll_, content_h - c.h + ui.px(16));
    g.set_clip(saved);
}

