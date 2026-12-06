#pragma once
// Sobre o GiraOS — identidade, versao e resumo do hardware detectado.
#include "../app_base.hpp"
#include "../../arch/soc.hpp"
#include "../../arch/power.hpp"
#include "../../kernel/crypto/random.hpp"

class AboutApp final : public App {
public:
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1 && env_.info) {
            const BootInfo& bi = *env_.info;
            kbuf& cb = clipboard();
            cb.clear();
            cb.append(GIRAOS_NOME " v" GIRAOS_VERSAO " (C++20 freestanding)\n");
            cb.append("Arquitetura: "); cb.append(hal::arch_name()); cb.append("\n");
            cb.append("Processador: "); cb.append(bi.cpu_vendor); cb.append("\n");
            cb.append("Recursos: "); cb.append(hal::cpu_features()); cb.append("\n");
            cb.append("RAM: "); cb.append_u64(bi.total_ram_bytes >> 20); cb.append(" MiB\n");
            cb.append("Tela: "); cb.append_u64(bi.fb.width); cb.append("x"); cb.append_u64(bi.fb.height); cb.append("\n");
            cb.append("Energia: "); cb.append(power::manager().snapshot().status_text); cb.append("\n");
            cb.append("CSPRNG: "); cb.append(crypto::rng().status()); cb.append("\n");
            if (env_.desk) env_.desk->notify("Sobre", "Especificações copiadas para a área de transferência", Tone::OK);
        }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        if (!env_.info) return;
        int32_t ls = ui.px(92);
        ui.logo(b.x + (b.w - ls) / 2, b.y + ui.px(18), ls);
        int32_t y = b.y + ui.px(18) + ls + ui.px(12);
        g.text_center({b.x, y, b.w, ui.px(32)}, GIRAOS_NOME, t.text, ui.font(Type::title_lg));
        y += ui.px(32);
        g.text_center({b.x, y, b.w, ui.px(20)}, "Versão " GIRAOS_VERSAO " — edição High-End", t.text2, ui.font(Type::body));
        y += ui.px(28);
        const BootInfo& bi = *env_.info;
        char v[128];
        struct KV { const char* k; const char* v; };
        char ram[64] = "";
        kstd::cat_u64(ram, bi.total_ram_bytes >> 20, sizeof(ram)); kstd::strcat_safe(ram, " MiB", sizeof(ram));
        char vid[64] = "";
        kstd::cat_u64(vid, bi.fb.width, sizeof(vid)); kstd::strcat_safe(vid, " × ", sizeof(vid)); kstd::cat_u64(vid, bi.fb.height, sizeof(vid));
        kstd::strcpy_safe(v, hal::boot_mode_name(), sizeof(v));
        soc::Info si = soc::classify(bi.smbios_cpu, bi.smbios_maker, bi.smbios_product, (bi.midr >> 24) & 0xFF, (bi.midr >> 4) & 0xFFF);
        char plat[128] = "";
        kstd::strcpy_safe(plat, si.family[0] ? si.family : "—", sizeof(plat));
        if (bi.smbios_cpu[0] && !soc::has(plat, bi.smbios_cpu)) { kstd::strcat_safe(plat, " · ", sizeof(plat)); kstd::strcat_safe(plat, bi.smbios_cpu, sizeof(plat)); }
        char tune[96] = "";
        const soc::Tune& tn = soc::tune();
        if (tn.erms) kstd::strcat_safe(tune, tn.fsrm ? "rep movsb (FSRM)  " : "rep movsb (ERMS)  ", sizeof(tune));
        if (tn.zva) { kstd::strcat_safe(tune, "DC ZVA ", sizeof(tune)); kstd::cat_u64(tune, tn.zva, sizeof(tune)); kstd::strcat_safe(tune, " B  ", sizeof(tune)); }
        kstd::strcat_safe(tune, "pré-busca ", sizeof(tune)); kstd::cat_u64(tune, tn.prefetch, sizeof(tune)); kstd::strcat_safe(tune, " B", sizeof(tune));
        if (tn.core != soc::CoreClass::UNKNOWN) kstd::strcat_safe(tune, tn.core == soc::CoreClass::BIG ? " · núcleo grande" : (tn.core == soc::CoreClass::LITTLE ? " · núcleo eficiente" : " · núcleo intermediário"), sizeof(tune));
        char sys[112] = "";
        kstd::strcpy_safe(sys, bi.smbios_maker, sizeof(sys));
        if (bi.smbios_product[0]) { if (sys[0]) kstd::strcat_safe(sys, " ", sizeof(sys)); kstd::strcat_safe(sys, bi.smbios_product, sizeof(sys)); }
        KV rows[] = {{"Processador", bi.cpu_vendor}, {"Plataforma", plat}, {"Sistema", sys[0] ? sys : "—"}, {"Arquitetura", hal::arch_name()}, {"Recursos", hal::cpu_features()},
                     {"Otimização", tune}, {"Memória", ram}, {"Tela", vid}, {"Energia", power::manager().snapshot().status_text},
                     {"Segurança", crypto::rng().status()}, {"Firmware", bi.firmware_vendor}, {"Modo", v}};
        int32_t kw = ui.px(116);
        int32_t x0 = b.x + kstd::max_i32(ui.px(24), (b.w - ui.px(440)) / 2);
        int32_t w = b.right() - x0 - ui.px(24);
        for (const KV& r : rows) {
            if (y + ui.px(20) > b.bottom() - ui.px(64)) break;
            g.text(x0, y, r.k, t.text3, ui.font(Type::body), kw);
            g.text(x0 + kw, y, r.v, t.text, ui.font(Type::body), w - kw);
            y += ui.px(22);
        }
        int32_t bw = ui.px(200), bh = ui.px(30);
        ui.button({b.x + (b.w - bw) / 2, b.bottom() - ui.px(56), bw, bh}, "Copiar especificações", Hit::APP, app_ctrl(WIN_ABOUT, 1), Ui::Btn::SECONDARY, gfont::ICON_COPY);
        g.text_center({b.x, b.bottom() - ui.px(22), b.w, ui.px(16)}, "Sistema operacional autoral escrito do zero em C++20 freestanding.", t.text3, ui.font(Type::caption));
    }
};

