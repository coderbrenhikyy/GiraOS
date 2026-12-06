#pragma once
// Instalador Grafico do GiraOS Elite (x86_64 Desktop & Notebook) — v1.8.
// Assistente passo a passo (estilo Windows/Linux moderno):
//   1. Boas-vindas & Layout de Teclado (ABNT2 / US) + Modo de Boot
//   2. Selecao de Disco Fisico (NVMe PCIe / SATA AHCI / USB) com status GPT/ESP
//   3. Revisao do Plano de Particionamento (GPT UEFI + FAT32 ESP + /disco)
//   4. Instalacao ao vivo com progresso + verificacao criptografica SHA-256
//   5. Conclusao pronta para remover o pendrive e reiniciar
#include "../app_base.hpp"
#include "../../kernel/installer.hpp"

// v2.1: sem `final` e com run_install() virtual — a subclasse InstallerAppV21
// (instalador_v21.hpp: backend de pre-checagem/progresso) precisa derivar
// daqui e especializar a instalacao. Sem isto a fusao da GUI nao compila.
class InstallerApp : public App {
public:
    enum Step : uint8_t { S_WELCOME = 0, S_DISK = 1, S_REVIEW = 2, S_PROGRESS = 3, S_DONE = 4 };
    enum Ctrl : int32_t {
        C_NEXT = 1, C_BACK = 2, C_RESCAN = 3, C_KB_ABNT2 = 4, C_KB_US = 5,
        C_MODE_AUTO = 6, C_MODE_NATIVO = 7, C_MODE_FW = 8,
        C_COPY_USER = 9, C_VERIFY_SHA = 10, C_INSTALL_NOW = 11,
        C_DISK_BASE = 100
    };

    Step                     step_ = S_WELCOME;
    installer::DiskSummary   disks_[8]{};
    int                      ndisks_ = 0;
    int                      selected_ = -1;
    installer::InstallOptions opt_{};
    installer::InstallResult  result_{};
    int                      progress_pct_ = 0;
    char                     progress_msg_[128] = "Pronto para iniciar.";
    bool                     scanned_ = false;

    void refresh_disks() {
        ndisks_ = installer::scan_disks(disks_, 8);
        scanned_ = true;
        if (selected_ < 0 || selected_ >= ndisks_) selected_ = ndisks_ > 0 ? 0 : -1;
    }

    static void on_progress(void* ctx, int pct, const char* stage) {
        auto* self = static_cast<InstallerApp*>(ctx);
        if (!self) return;
        self->progress_pct_ = pct;
        kstd::strcpy_safe(self->progress_msg_, stage ? stage : "", sizeof(self->progress_msg_));
    }

    virtual void run_install() {
        if (selected_ < 0 || selected_ >= ndisks_) return;
        opt_.target_block_idx = disks_[selected_].block_idx;
        step_ = S_PROGRESS;
        progress_pct_ = 0;
        result_ = installer::install_to_disk(opt_, env_.fs, on_progress, this);
        step_ = S_DONE;
        if (env_.desk) {
            if (result_.ok) env_.desk->notify("Instalador", "GiraOS Elite instalado com sucesso no disco!", Tone::OK);
            else env_.desk->notify("Instalador", result_.error[0] ? result_.error : "Falha na instalacao", Tone::ERR);
        }
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == C_KB_ABNT2) opt_.kb_layout = 0;
        else if (ctrl == C_KB_US) opt_.kb_layout = 1;
        else if (ctrl == C_MODE_AUTO) opt_.boot_mode = 0;
        else if (ctrl == C_MODE_NATIVO) opt_.boot_mode = 1;
        else if (ctrl == C_MODE_FW) opt_.boot_mode = 2;
        else if (ctrl == C_COPY_USER) opt_.copy_user_files = !opt_.copy_user_files;
        else if (ctrl == C_VERIFY_SHA) opt_.verify_sha256 = !opt_.verify_sha256;
        else if (ctrl == C_RESCAN) refresh_disks();
        else if (ctrl >= C_DISK_BASE && ctrl < C_DISK_BASE + 8) {
            int idx = ctrl - C_DISK_BASE;
            if (idx < ndisks_) selected_ = idx;
        } else if (ctrl == C_BACK) {
            if (step_ == S_DISK) step_ = S_WELCOME;
            else if (step_ == S_REVIEW) step_ = S_DISK;
            else if (step_ == S_DONE) step_ = S_WELCOME;
        } else if (ctrl == C_NEXT) {
            if (step_ == S_WELCOME) { refresh_disks(); step_ = S_DISK; }
            else if (step_ == S_DISK && selected_ >= 0) step_ = S_REVIEW;
        } else if (ctrl == C_INSTALL_NOW) {
            run_install();
        }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        if (!scanned_) refresh_disks();
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.window);

        // Barra lateral de etapas (estilo assistente moderno)
        int32_t side_w = ui.px(210);
        Rect side{b.x, b.y, side_w, b.h};
        g.fill_rect(side, t.sidebar);
        g.fill_rect({side.right() - 1, b.y, 1, b.h}, t.border);

        ui.logo(side.x + ui.px(20), side.y + ui.px(18), ui.px(42));
        g.text(side.x + ui.px(72), side.y + ui.px(22), "Instalador", t.text, ui.font(Type::body_bold));
        g.text(side.x + ui.px(72), side.y + ui.px(44), "GiraOS v" GIRAOS_VERSAO, t.text3, ui.font(Type::caption));

        static constexpr const char* STEPS[5] = {
            "1. Boas-vindas", "2. Escolher disco", "3. Particoes GPT", "4. Instalacao", "5. Concluido"
        };
        int32_t sy = side.y + ui.px(86);
        for (int i = 0; i < 5; ++i) {
            bool cur = (static_cast<int>(step_) == i);
            bool done = (static_cast<int>(step_) > i);
            Rect sr{side.x + ui.px(12), sy, side_w - ui.px(24), ui.px(32)};
            if (cur) g.fill_round(sr, ui.px(8), t.accent);
            Color tc = cur ? Color{255, 255, 255, 255} : (done ? t.green : t.text2);
            g.text(sr.x + ui.px(12), sr.y + ui.px(8), STEPS[i], tc, ui.font(Type::body));
            sy += ui.px(38);
        }

        // Area principal do passo atual
        Rect main{side.right() + ui.px(24), b.y + ui.px(20), b.w - side_w - ui.px(48), b.h - ui.px(88)};
        int32_t y = main.y;

        if (step_ == S_WELCOME) {
            g.text(main.x, y, "Instalar o GiraOS Elite no computador", t.text, ui.font(Type::title_lg));
            y += ui.px(36);
            g.text(main.x, y, "Este assistente grava o GiraOS em seu SSD NVMe ou HD SATA com tabela GPT UEFI,", t.text2, ui.font(Type::body));
            y += ui.px(22);
            g.text(main.x, y, "particao EFI FAT32 e persistencia nativa — sem precisar manter o pendrive.", t.text2, ui.font(Type::body));
            y += ui.px(36);

            g.text(main.x, y, "Layout do teclado:", t.text, ui.font(Type::body_bold));
            y += ui.px(26);
            ui.button({main.x, y, ui.px(160), ui.px(32)}, "Portugues (ABNT2)", Hit::APP, app_ctrl(WIN_INSTALLER, C_KB_ABNT2),
                      opt_.kb_layout == 0 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            ui.button({main.x + ui.px(172), y, ui.px(160), ui.px(32)}, "Ingles (US)", Hit::APP, app_ctrl(WIN_INSTALLER, C_KB_US),
                      opt_.kb_layout == 1 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            y += ui.px(48);

            g.text(main.x, y, "Modo de inicializacao padrao:", t.text, ui.font(Type::body_bold));
            y += ui.px(26);
            ui.button({main.x, y, ui.px(130), ui.px(32)}, "Automatico", Hit::APP, app_ctrl(WIN_INSTALLER, C_MODE_AUTO),
                      opt_.boot_mode == 0 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            ui.button({main.x + ui.px(140), y, ui.px(130), ui.px(32)}, "Nativo", Hit::APP, app_ctrl(WIN_INSTALLER, C_MODE_NATIVO),
                      opt_.boot_mode == 1 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            ui.button({main.x + ui.px(280), y, ui.px(150), ui.px(32)}, "Firmware UEFI", Hit::APP, app_ctrl(WIN_INSTALLER, C_MODE_FW),
                      opt_.boot_mode == 2 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        } else if (step_ == S_DISK) {
            g.text(main.x, y, "Escolha o disco de destino", t.text, ui.font(Type::title_lg));
            ui.button({main.right() - ui.px(140), y, ui.px(140), ui.px(30)}, "Redetectar", Hit::APP, app_ctrl(WIN_INSTALLER, C_RESCAN), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
            y += ui.px(42);
            if (ndisks_ == 0) {
                Rect box{main.x, y, main.w, ui.px(96)};
                g.fill_round(box, ui.px(10), t.sidebar);
                g.text(box.x + ui.px(16), box.y + ui.px(18), "Nenhum disco gravavel (NVMe / SATA AHCI) detectado.", t.orange, ui.font(Type::body_bold));
                g.text(box.x + ui.px(16), box.y + ui.px(46), "Verifique se o modo AHCI/NVMe esta ativo no UEFI/BIOS e clique em Redetectar.", t.text2, ui.font(Type::body));
            } else {
                for (int i = 0; i < ndisks_; ++i) {
                    const auto& d = disks_[i];
                    Rect card{main.x, y, main.w, ui.px(66)};
                    bool sel = (i == selected_);
                    ui.hot(card, Hit::APP, app_ctrl(WIN_INSTALLER, C_DISK_BASE + i));
                    g.fill_round(card, ui.px(10), sel ? t.accent_soft : t.sidebar);
                    g.stroke_round(card, ui.px(10), sel ? t.accent : t.border);
                    char title[96];
                    kstd::strcpy_safe(title, d.name, sizeof(title));
                    kstd::strcat_safe(title, "  —  ", sizeof(title));
                    kstd::strcat_safe(title, d.model, sizeof(title));
                    g.text(card.x + ui.px(16), card.y + ui.px(12), title, t.text, ui.font(Type::body_bold));
                    char sub[128] = "";
                    kstd::strcat_safe(sub, d.bus_name, sizeof(sub));
                    kstd::strcat_safe(sub, " · ", sizeof(sub));
                    if (d.total_mib >= 1024) {
                        kstd::cat_u64(sub, d.total_mib / 1024, sizeof(sub));
                        kstd::strcat_safe(sub, " GiB", sizeof(sub));
                    } else {
                        kstd::cat_u64(sub, d.total_mib, sizeof(sub));
                        kstd::strcat_safe(sub, " MiB", sizeof(sub));
                    }
                    kstd::strcat_safe(sub, d.has_gpt ? " · GPT existente" : " · Sem GPT", sizeof(sub));
                    g.text(card.x + ui.px(16), card.y + ui.px(38), sub, t.text2, ui.font(Type::body));
                    y += ui.px(74);
                }
            }
        } else if (step_ == S_REVIEW) {
            g.text(main.x, y, "Revisar plano de particoes GPT", t.text, ui.font(Type::title_lg));
            y += ui.px(36);
            if (selected_ >= 0 && selected_ < ndisks_) {
                block::Device* dev = block::manager().get(disks_[selected_].block_idx);
                installer::PartitionPlan plan = dev ? installer::compute_plan(*dev) : installer::PartitionPlan{};
                char info[128] = "Disco selecionado: ";
                kstd::strcat_safe(info, disks_[selected_].name, sizeof(info));
                kstd::strcat_safe(info, " (", sizeof(info));
                kstd::strcat_safe(info, disks_[selected_].model, sizeof(info));
                kstd::strcat_safe(info, ")", sizeof(info));
                g.text(main.x, y, info, t.text, ui.font(Type::body_bold));
                y += ui.px(30);

                // Barra visual das particoes GPT
                Rect bar{main.x, y, main.w, ui.px(34)};
                g.fill_round(bar, ui.px(8), t.sidebar);
                int32_t esp_w = plan.data_mib > 0 ? kstd::max_i32(ui.px(110), bar.w / 4) : bar.w;
                g.fill_round({bar.x, bar.y, esp_w, bar.h}, ui.px(8), t.accent);
                g.text(bar.x + ui.px(10), bar.y + ui.px(9), "ESP FAT32 (UEFI)", Color{255, 255, 255, 255}, ui.font(Type::caption));
                if (plan.data_mib > 0) {
                    g.fill_round({bar.x + esp_w + ui.px(4), bar.y, bar.w - esp_w - ui.px(4), bar.h}, ui.px(8), t.green);
                    g.text(bar.x + esp_w + ui.px(14), bar.y + ui.px(9), "Dados GiraOS (/disco)", Color{20, 24, 28, 255}, ui.font(Type::caption));
                }
                y += ui.px(48);

                g.text(main.x, y, "Atencao: todos os dados atuais no disco selecionado serao substituidos pela nova tabela GPT.", t.orange, ui.font(Type::body));
                y += ui.px(32);

                Rect r1{main.x, y, main.w, ui.px(32)};
                g.text(r1.x, r1.y + ui.px(6), "Copiar arquivos iniciais para /disco", t.text, ui.font(Type::body));
                ui.toggle({r1.right() - ui.px(48), r1.y + ui.px(4), ui.px(44), ui.px(24)}, opt_.copy_user_files, Hit::APP, app_ctrl(WIN_INSTALLER, C_COPY_USER));
                y += ui.px(38);

                Rect r2{main.x, y, main.w, ui.px(32)};
                g.text(r2.x, r2.y + ui.px(6), "Verificar integridade SHA-256 de BOOTX64.EFI apos gravar", t.text, ui.font(Type::body));
                ui.toggle({r2.right() - ui.px(48), r2.y + ui.px(4), ui.px(44), ui.px(24)}, opt_.verify_sha256, Hit::APP, app_ctrl(WIN_INSTALLER, C_VERIFY_SHA));
            }
        } else if (step_ == S_PROGRESS || step_ == S_DONE) {
            g.text(main.x, y, step_ == S_PROGRESS ? "Instalando o GiraOS Elite..." : (result_.ok ? "Instalacao concluida com sucesso!" : "Erro na instalacao"),
                   step_ == S_DONE ? (result_.ok ? t.green : t.red) : t.text, ui.font(Type::title_lg));
            y += ui.px(40);
            Rect pb{main.x, y, main.w, ui.px(18)};
            g.fill_round(pb, ui.px(9), t.sidebar);
            int32_t fw = (pb.w * kstd::clamp_i32(progress_pct_, 0, 100)) / 100;
            if (fw > 0) g.fill_round({pb.x, pb.y, fw, pb.h}, ui.px(9), result_.ok || step_ == S_PROGRESS ? t.accent : t.red);
            y += ui.px(30);
            g.text(main.x, y, result_.ok || step_ == S_PROGRESS ? progress_msg_ : result_.error, t.text2, ui.font(Type::body));
            y += ui.px(36);
            if (step_ == S_DONE && result_.ok) {
                char st[128] = "Arquivos gravados: ";
                kstd::cat_u64(st, result_.files_copied, sizeof(st));
                kstd::strcat_safe(st, " · Total: ", sizeof(st));
                kstd::cat_u64(st, result_.bytes_written, sizeof(st));
                kstd::strcat_safe(st, " bytes", sizeof(st));
                g.text(main.x, y, st, t.text, ui.font(Type::body));
                y += ui.px(24);
                if (result_.sha256_verified) {
                    g.text(main.x, y, "SHA-256 BOOTX64.EFI [VERIFICADO OK]:", t.green, ui.font(Type::body));
                    y += ui.px(20);
                    g.text(main.x, y, result_.efi_sha256_hex, t.text3, ui.font(Type::mono));
                }
            }
        }

        // Rodape de navegacao
        Rect foot{side.right(), b.bottom() - ui.px(56), b.w - side_w, ui.px(56)};
        g.fill_rect({foot.x, foot.y, foot.w, 1}, t.border);
        if (step_ == S_DISK || step_ == S_REVIEW || step_ == S_DONE) {
            ui.button({foot.x + ui.px(24), foot.y + ui.px(12), ui.px(120), ui.px(32)},
                      step_ == S_DONE ? "Inicio" : "Voltar", Hit::APP, app_ctrl(WIN_INSTALLER, C_BACK), Ui::Btn::SECONDARY);
        }
        if (step_ == S_WELCOME) {
            ui.button({foot.right() - ui.px(164), foot.y + ui.px(12), ui.px(140), ui.px(32)}, "Continuar", Hit::APP, app_ctrl(WIN_INSTALLER, C_NEXT), Ui::Btn::PRIMARY);
        } else if (step_ == S_DISK && selected_ >= 0) {
            ui.button({foot.right() - ui.px(164), foot.y + ui.px(12), ui.px(140), ui.px(32)}, "Revisar plano", Hit::APP, app_ctrl(WIN_INSTALLER, C_NEXT), Ui::Btn::PRIMARY);
        } else if (step_ == S_REVIEW && selected_ >= 0) {
            ui.button({foot.right() - ui.px(194), foot.y + ui.px(12), ui.px(170), ui.px(32)}, "Instalar agora", Hit::APP, app_ctrl(WIN_INSTALLER, C_INSTALL_NOW), Ui::Btn::PRIMARY);
        }
    }
};

