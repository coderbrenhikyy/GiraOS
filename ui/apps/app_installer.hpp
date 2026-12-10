#pragma once
// Instalador Grafico do GiraOS Elite — v2.6 (x86_64, ARM64, ARMv7, RISC-V).
//
// Sete etapas, cada uma validada antes de liberar a seguinte:
//   1. Boas-vindas   teclado (ABNT2/US) com campo de teste ao vivo, modo de boot e
//                    o ganso Gaspar (modo travesso, liga/desliga)
//   2. Regiao        fuso horario brasileiro (sem horario de verao desde 2019) com
//                    relogio ao vivo; aplicado na hora ao sistema em execucao
//   3. Conta         nome, usuario, senha (forca por entropia + tempo de quebra) e
//                    nome do computador; a senha vira PBKDF2-HMAC-SHA256 no giraos.cfg
//                    e e exigida pela tela de bloqueio do sistema instalado
//   4. Disco e modo  "Apagar o disco inteiro" ou "Ao lado do Windows" (dual boot real:
//                    entrada GPT nova no espaco nao alocado, carregador em \EFI\GiraOS,
//                    entrada UEFI no firmware e menu GiraOS/Windows no carregador)
//   5. Resumo        plano visual + pre-checagem REAL; apagar exige confirmacao explicita
//   6. Instalacao    PRECHECK -> SNAPSHOT (copia da GPT) -> WRITE -> ROLLBACK em falha;
//                    tempo restante estimado, apresentacao de recursos e registro detalhado
//   7. Concluido     resumo honesto + reiniciar
//
// Regras de seguranca mantidas da v2.5: nada e gravado antes da pre-checagem passar, a GPT
// e copiada antes e restaurada em falha, Cancelar so existe enquanto nada foi gravado.
// O ganso nunca atrapalha a gravacao: durante PRECHECK/SNAPSHOT/WRITE ele dorme num canto,
// nao recebe cliques e nao mexe em botoes.
#include "../app_base.hpp"
#include "../companion.hpp"
#include "../line_edit.hpp"
#include "../installer_account.hpp"
#include "../../kernel/installer.hpp"
#include "../../kernel/installer_dual.hpp"
#include "../../kernel/crypto/pbkdf2.hpp"
#include "../../arch/power.hpp"
#include "installer_v21.hpp"

class InstallerApp : public App {
public:
    enum Step : uint8_t { S_WELCOME = 0, S_REGION, S_ACCOUNT, S_DISK, S_SUMMARY, S_PROGRESS, S_DONE, STEP_COUNT };
    // Mantidos para codigo antigo: S_REVIEW == resumo.
    static constexpr Step S_REVIEW = S_SUMMARY;
    enum Ctrl : int32_t {
        C_NEXT = 1, C_BACK = 2, C_RESCAN = 3, C_KB_ABNT2 = 4, C_KB_US = 5,
        C_MODE_AUTO = 6, C_MODE_NATIVO = 7, C_MODE_FW = 8,
        C_COPY_USER = 9, C_VERIFY_SHA = 10, C_INSTALL_NOW = 11, C_CANCEL = 12,
        C_GOOSE_TOGGLE = 13, C_GOOSE = 14, C_NOTE_CLOSE = 15,        // +i (3 bilhetes)
        C_INST_ERASE = 20, C_INST_DUAL = 21, C_CONFIRM = 22, C_SHOWPW = 23, C_LOG = 24, C_REBOOT = 25,
        C_SLIDE_PREV = 26, C_SLIDE_NEXT = 27, C_KBTEST = 28,
        C_FIELD_BASE = 40,                                              // +i (5 campos da conta)
        C_ZONE_BASE = 60,                                               // +i
        C_DISK_BASE = 100
    };
    enum class Phase : uint8_t { IDLE, PRECHECK, SNAPSHOT, WRITE, FINISHED };
    enum class Mode : uint8_t { ERASE = 0, ALONGSIDE = 1 };
    enum Field : int { F_NAME = 0, F_USER, F_PW, F_PW2, F_HOST, F_COUNT };

    Step                      step_ = S_WELCOME;
    Phase                     phase_ = Phase::IDLE;
    Mode                      mode_ = Mode::ERASE;
    installer::DiskSummary    disks_[8]{};
    int                       ndisks_ = 0;
    int                       selected_ = -1;
    installer::InstallOptions opt_{};
    installer::InstallResult  result_{};
    dualboot::Result          dual_result_{};
    dualboot::Analysis        dual_{};
    bool                      dual_fresh_ = false;
    uint64_t                  dual_min_sectors_ = dualboot::MIN_DATA_SECTORS;   // testes usam discos pequenos
    installer_v21::PrecheckResult  precheck_{};
    installer_v21::ProgressTracker tracker_{};
    installer_v21::GptSnapshot     snapshot_{};   // 34 KiB: membro, nunca pilha
    installer_v21::Outcome         outcome_{};
    bool                      have_snapshot_ = false;
    bool                      precheck_fresh_ = false;
    bool                      confirm_erase_ = false;
    int                       progress_pct_ = 0;
    char                      progress_msg_[128] = "Pronto para iniciar.";
    char                      summary_buf_[768]{};
    bool                      scanned_ = false;
    uint64_t                  now_ms_ = 0, started_ms_ = 0;

    // Conta e regiao
    LineEdit<48> f_[F_COUNT]{};
    LineEdit<48> kbtest_{};
    int          focus_ = -1;            // campo da conta em foco (-1 nenhum)
    bool         user_edited_ = false, host_edited_ = false, show_pw_ = false;
    int          zone_ = 0;              // indice em instacc::zones()
    instacc::Strength strength_{};

    // Registro detalhado da instalacao
    struct LogLine { uint32_t ms; char text[96]; };
    static constexpr int LOG_MAX = 16;
    LogLine log_[LOG_MAX]{};
    int     nlog_ = 0;
    bool    log_open_ = false;
    int     slide_ = 0;
    uint64_t slide_t0_ = 0;

    // Gaspar, o ganso do instalador
    Companion goose_{};
    bool      goose_on_ = true;
    Rect      body_{0, 0, 0, 0};
    Rect      next_btn_{0, 0, 0, 0};
    int32_t   pct_ = 100;
    enum class Prank : uint8_t { NONE, STEAL_WALK, STEAL_DRAG, STEAL_HOLD, PEEK };
    Prank     prank_ = Prank::NONE;
    uint64_t  prank_t0_ = 0, next_prank_ms_ = 0;
    float     steal_dx_ = 0, steal_v_ = 0;  // deslocamento do botao "Continuar" (mola na volta)
    uint32_t  prng_ = 0xC0FFEE11u;
    instacc::Level last_level_ = instacc::Level::VAZIA;
    uint32_t  pranks_done_ = 0;
    bool      celebrated_ = false;

    // O desktop e constinit: nada de construtor. Valores iniciais sao aplicados no 1o uso.
    bool inited_ = false;
    void init_once() {
        if (inited_) return;
        inited_ = true;
        f_[F_HOST].set("giraos-pc");
        goose_.cfg.enabled = false;
        goose_.cfg.footprints = true; goose_.cfg.notes = true; goose_.cfg.talk = true;
        goose_.cfg.memes = true; goose_.cfg.speed = 3; goose_.cfg.size = 2; goose_.cfg.hat = 1;
        goose_.cfg.break_minutes = 0;   // sem lembrete de pausa dentro do instalador
        if (env_.settings) {           // fuso atual pre-selecionado
            int nz = 0; const instacc::Zone* z = instacc::zones(nz);
            for (int i = 0; i < nz && i < 5; ++i) if (z[i].off_min == env_.settings->tz_offset_min) { zone_ = i; break; }   // so fusos BR; UTC do QEMU fica em Brasilia
            opt_.kb_layout = env_.settings->kb_layout;
        }
    }

    // ------------------------------------------------------------ backend
    void refresh_disks() {
        ndisks_ = installer::scan_disks(disks_, 8);
        scanned_ = true;
        if (selected_ < 0 || selected_ >= ndisks_) selected_ = ndisks_ > 0 ? 0 : -1;
        precheck_fresh_ = false;
        dual_fresh_ = false;
    }

    block::Device* target_device() {
        if (selected_ < 0 || selected_ >= ndisks_) return nullptr;
        return block::manager().get(disks_[selected_].block_idx);
    }

    void analyze_dual() {
        dual_ = selected_ >= 0 && selected_ < ndisks_ ? dualboot::analyze(disks_[selected_].block_idx, dual_min_sectors_) : dualboot::Analysis{};
        dual_fresh_ = true;
    }

    static bool io_read(void* c, uint64_t lba, uint32_t n, void* buf) { return static_cast<block::Device*>(c)->read(lba, n, buf); }
    static bool io_write(void* c, uint64_t lba, uint32_t n, const void* buf) { return static_cast<block::Device*>(c)->write(lba, n, buf); }
    static bool io_flush(void* c) { return static_cast<block::Device*>(c)->flush(); }

    installer_v21::DiskIo disk_io(block::Device* d) {
        installer_v21::DiskIo io{};
        if (!d) return io;
        io.ctx = d; io.read = io_read; io.write = io_write; io.flush = io_flush;
        io.sectors = d->sector_count; io.sector_bytes = d->sector_bytes;
        return io;
    }

    // Pre-checagem com dados reais do disco, do carregador em memoria e da bateria.
    void compute_precheck() {
        installer_v21::PrecheckInput in{};
        block::Device* d = target_device();
        in.disk_present = d && d->active;
        in.disk_read_only = d && d->read_only;
        in.disk_is_boot_device = d && d == block::manager().boot_device();
        in.disk_total_mib = d ? d->total_bytes() >> 20 : 0;
        const installer::BootImage& img = installer::boot_image();
        in.payload = static_cast<const uint8_t*>(img.data);
        in.payload_size = img.size;
        in.payload_pe_valid = installer::is_valid_efi_native(in.payload, in.payload_size);
        in.required_mib = installer_v21::required_mib_for(in.payload_size);
        power::Snapshot ps = power::manager().snapshot();
        in.battery_pct = ps.has_battery ? ps.pct : -1;
        in.on_ac = !ps.has_battery || ps.ac_online;   // desktop sem bateria = rede eletrica
        precheck_ = installer_v21::run_prechecks(in);
        if (precheck_.ok && mode_ == Mode::ALONGSIDE) {
            if (!dual_fresh_) analyze_dual();
            if (!dual_.possible()) {
                precheck_.ok = false;
                kstd::strcpy_safe(precheck_.error, dual_.why[0] ? dual_.why : "Instalação ao lado do Windows indisponível neste disco.", sizeof(precheck_.error));
            }
        }
        precheck_fresh_ = true;
    }

    void add_log(const char* m) {
        if (!m || !*m) return;
        if (nlog_ > 0 && kstd::streq(log_[nlog_ - 1].text, m)) return;
        if (nlog_ == LOG_MAX) { for (int i = 1; i < LOG_MAX; ++i) log_[i - 1] = log_[i]; --nlog_; }
        uint64_t c = clock_ms();
        log_[nlog_].ms = static_cast<uint32_t>(c >= started_ms_ ? c - started_ms_ : 0);
        kstd::strcpy_safe(log_[nlog_].text, m, sizeof(log_[nlog_].text));
        ++nlog_;
        hal::serial_write("[Instalador] "); hal::serial_write(m); hal::serial_write("\n");   // vai ao relatorio de diagnostico
    }

    static void on_progress(void* ctx, int pct, const char* stage) {
        auto* self = static_cast<InstallerApp*>(ctx);
        if (!self) return;
        self->tracker_.on_progress(pct, stage);
        self->progress_pct_ = 10 + pct * 90 / 100;
        kstd::strcpy_safe(self->progress_msg_, stage ? stage : "", sizeof(self->progress_msg_));
        self->add_log(stage);
    }

    static int nvram_cb(void* ctx, const uint8_t* opt, size_t len, bool first) {
        auto* self = static_cast<InstallerApp*>(ctx);
        if (!self || !self->env_.info) return -1;
        return hal::efi_add_boot_entry(*self->env_.info, opt, len, first);
    }

    void set_msg(int pct, const char* m) {
        progress_pct_ = pct;
        kstd::strcpy_safe(progress_msg_, m, sizeof(progress_msg_));
        add_log(m);
        redraw();
    }

    // Relogio real (a gravacao roda dentro de um unico tick, entao o tempo do
    // quadro nao avancaria durante ela).
    static uint64_t clock_ms() {
        uint64_t f = hal::ticks_per_second();
        return f ? hal::read_ticks() * 1000 / f : 0;
    }

    // ------------------------------------------------------------ conta
    void sync_suggestions() {
        char u[32], h[32];
        instacc::suggest(f_[F_NAME].buf, u, sizeof(u), h, sizeof(h));
        if (!user_edited_) f_[F_USER].set(f_[F_NAME].len ? u : "");
        if (!host_edited_) f_[F_HOST].set(f_[F_NAME].len ? h : "giraos-pc");
    }
    void update_strength() { strength_ = instacc::estimate(f_[F_PW].buf, f_[F_NAME].buf, f_[F_USER].buf); }

    bool pw_match() const { return kstd::streq(f_[F_PW].buf, f_[F_PW2].buf); }
    bool account_ok(const char** why = nullptr) const {
        const char* w = nullptr;
        if (!f_[F_NAME].len) w = "Informe seu nome.";
        else if (!instacc::valid_username(f_[F_USER].buf)) w = "Usuário: use letras minúsculas, dígitos, _ ou -, começando por letra (2 a 31 caracteres).";
        else if (f_[F_PW].len && strength_.level == instacc::Level::MUITO_FRACA) w = "Senha muito fraca: use 10 ou mais caracteres e evite palavras comuns.";
        else if (!pw_match()) w = "As senhas não conferem. Digite a mesma senha nos dois campos.";
        else if (!instacc::valid_hostname(f_[F_HOST].buf)) w = "Nome do computador: use letras, dígitos e hífen (1 a 31 caracteres).";
        if (why) *why = w;
        return w == nullptr;
    }

    void fill_options() {
        opt_.target_block_idx = disks_[selected_].block_idx;
        kstd::strcpy_safe(opt_.fullname, f_[F_NAME].buf, sizeof(opt_.fullname));
        kstd::strcpy_safe(opt_.username, f_[F_USER].buf, sizeof(opt_.username));
        kstd::strcpy_safe(opt_.hostname, f_[F_HOST].buf, sizeof(opt_.hostname));
        int nz = 0; const instacc::Zone* z = instacc::zones(nz);
        opt_.tz_min = z[zone_ < nz ? zone_ : 0].off_min;
        opt_.tz_valid = true;
        opt_.pw_record[0] = 0;
        if (f_[F_PW].len) {
            uint8_t salt[16];
            fat32::random_id(salt, sizeof(salt));
            pbkdf2::make_record(f_[F_PW].buf, salt, pbkdf2::DEFAULT_ITER, opt_.pw_record, sizeof(opt_.pw_record));
        }
    }
    void wipe_secrets() {
        const int secret[2] = {F_PW, F_PW2};
        for (int i : secret) { for (int k = 0; k < 48; ++k) f_[i].buf[k] = 0; f_[i].len = 0; }
        update_strength();
    }

    // ------------------------------------------------------------ fases
    void start_install() {
        if (phase_ != Phase::IDLE && phase_ != Phase::FINISHED) return;
        if (!target_device()) return;
        fill_options();
        tracker_ = installer_v21::ProgressTracker{};
        tracker_.begin();
        outcome_ = installer_v21::Outcome{};
        result_ = installer::InstallResult{};
        dual_result_ = dualboot::Result{};
        have_snapshot_ = false;
        summary_buf_[0] = 0;
        nlog_ = 0;
        started_ms_ = clock_ms();
        slide_ = 0; slide_t0_ = now_ms_;
        step_ = S_PROGRESS;
        phase_ = Phase::PRECHECK;
        prank_ = Prank::NONE; steal_dx_ = 0;
        set_msg(1, "Verificando disco, inicialização e energia…");
    }

    void finish() {
        phase_ = Phase::FINISHED;
        step_ = S_DONE;
        uint64_t end_ms = clock_ms();
        installer_v21::format_summary(outcome_, precheck_, end_ms >= started_ms_ ? end_ms - started_ms_ : 0,
                                      summary_buf_, sizeof(summary_buf_));
        if (outcome_.ok && mode_ == Mode::ALONGSIDE) {
            kstd::strcat_safe(summary_buf_, dual_result_.boot_num >= 0 ? "\nSistema duplo: entrada \"GiraOS\" criada no firmware (Boot"
                                                                        : "\nSistema duplo: ao ligar, aperte F12 e escolha GiraOS no menu de inicialização", sizeof(summary_buf_));
            if (dual_result_.boot_num >= 0) {
                static const char hx[] = "0123456789ABCDEF";
                char n[6] = {hx[(dual_result_.boot_num >> 12) & 15], hx[(dual_result_.boot_num >> 8) & 15], hx[(dual_result_.boot_num >> 4) & 15], hx[dual_result_.boot_num & 15], ')', 0};
                kstd::strcat_safe(summary_buf_, n, sizeof(summary_buf_));
            }
            kstd::strcat_safe(summary_buf_, "\nWindows preservado: suas partições e arquivos continuam intactos.", sizeof(summary_buf_));
        }
        if (outcome_.ok && env_.settings && env_.info) {
            env_.settings->tz_offset_min = opt_.tz_min;              // tambem vale para esta sessao
            hal::save_settings(*env_.info, env_.settings->to_persisted());
        }
        if (env_.desk) {
            if (outcome_.ok) env_.desk->notify("Instalador", mode_ == Mode::ALONGSIDE ? "GiraOS instalado ao lado do Windows." : "GiraOS Elite instalado com sucesso no disco.", Tone::OK);
            else if (outcome_.cancelled) env_.desk->notify("Instalador", "Instalação cancelada; nada foi gravado no disco.", Tone::NORMAL);
            else env_.desk->notify("Instalador", outcome_.error[0] ? outcome_.error : "Não foi possível concluir a instalação. Verifique o disco e tente novamente.", Tone::ERR);
        }
        wipe_secrets();
        if (goose_.active()) {
            if (outcome_.ok) { goose_.dance(); goose_.shout("QUÁ! Instalado!"); goose_.bring_note("Instalado! Agora esse disco também é meu território. QUÁ."); }
            else goose_.shout("Quá... :(");
        }
        redraw();
    }

    void cancel_before_write() {
        tracker_.request_cancel();
        tracker_.set_stage(installer_v21::Stage::CANCELLED, 0, "Cancelado antes de gravar.");
        outcome_ = installer_v21::Outcome{};
        outcome_.cancelled = true;
        set_msg(0, "Cancelado antes de qualquer gravação.");
        finish();
    }

    // Uma fase por quadro: a GUI redesenha entre a pre-checagem, o snapshot e a gravacao.
    void step_phase() {
        if (phase_ == Phase::PRECHECK) {
            if (tracker_.cancel_requested()) { cancel_before_write(); return; }
            compute_precheck();
            if (!precheck_.ok) {
                tracker_.set_stage(installer_v21::Stage::FAILED, 0, precheck_.error);
                kstd::strcpy_safe(outcome_.error, precheck_.error, sizeof(outcome_.error));
                set_msg(0, precheck_.error);
                finish();
                return;
            }
            tracker_.set_stage(installer_v21::Stage::SNAPSHOT, 4, "Salvando cópia de segurança da tabela de partições…");
            phase_ = Phase::SNAPSHOT;
            set_msg(4, "Salvando cópia de segurança da tabela de partições…");
        } else if (phase_ == Phase::SNAPSHOT) {
            if (tracker_.cancel_requested()) { cancel_before_write(); return; }
            char err[128] = "";
            installer_v21::DiskIo io = disk_io(target_device());
            have_snapshot_ = installer_v21::take_snapshot(io, snapshot_, err, sizeof(err));
            phase_ = Phase::WRITE;
            set_msg(8, have_snapshot_ ? "Cópia de segurança salva. Gravando o sistema (não desligue o computador)…"
                                      : "Gravando o sistema no disco (não desligue o computador)…");
        } else if (phase_ == Phase::WRITE) {
            // Ultimo ponto seguro: um cancelamento pedido ate aqui ainda nao gravou nada.
            if (tracker_.cancel_requested()) { cancel_before_write(); return; }
            bool ok = false;
            const char* err = "";
            if (mode_ == Mode::ALONGSIDE) {
                dual_result_ = dualboot::install_alongside(opt_, on_progress, this, nvram_cb, this, dual_min_sectors_);
                ok = dual_result_.ok;
                err = dual_result_.error;
                outcome_.files_copied = (dual_result_.efi_written ? 1u : 0u) + (dual_result_.cfg_written ? 1u : 0u);
                outcome_.bytes_written = dual_result_.bytes_written;
                outcome_.sha256_verified = dual_result_.verified;
            } else {
                result_ = installer::install_to_disk(opt_, env_.fs, on_progress, this);
                ok = result_.ok;
                err = result_.error;
                outcome_.files_copied = result_.files_copied;
                outcome_.bytes_written = result_.bytes_written;
                outcome_.sha256_verified = result_.sha256_verified;
                kstd::strcpy_safe(outcome_.efi_sha256_hex, result_.efi_sha256_hex, sizeof(outcome_.efi_sha256_hex));
            }
            outcome_.ok = ok;
            kstd::strcpy_safe(outcome_.error, err, sizeof(outcome_.error));
            if (!ok) {
                tracker_.set_stage(installer_v21::Stage::FAILED, tracker_.pct(), err);
                add_log(err);
                if (have_snapshot_) {
                    char rb[128] = "";
                    installer_v21::DiskIo io = disk_io(target_device());
                    if (installer_v21::restore_snapshot(io, snapshot_, rb, sizeof(rb))) {
                        outcome_.rolled_back = true;
                        tracker_.set_stage(installer_v21::Stage::ROLLED_BACK, tracker_.pct(), "Tabela de partições anterior restaurada.");
                        add_log("Tabela de partições anterior restaurada a partir da cópia de segurança.");
                    } else {
                        outcome_.rollback_failed = true;
                        kstd::strcat_safe(outcome_.error, " ", sizeof(outcome_.error));
                        kstd::strcat_safe(outcome_.error, rb, sizeof(outcome_.error));
                    }
                }
            } else {
                tracker_.set_stage(installer_v21::Stage::DONE, 100, "Instalação concluída!");
                progress_pct_ = 100;
            }
            finish();
        }
    }

    // ------------------------------------------------------------ ganso
    uint32_t prand() { prng_ ^= prng_ << 13; prng_ ^= prng_ >> 17; prng_ ^= prng_ << 5; return prng_; }
    bool steal_allowed() const { return step_ == S_WELCOME || step_ == S_REGION || step_ == S_ACCOUNT; }

    void set_goose(bool on) {
        goose_on_ = on;
        goose_.set_enabled(on, body_.w > 0 ? body_ : Rect{0, 0, 800, 600});
        prank_ = Prank::NONE;
        if (on) { goose_.shout("QUÁ!"); next_prank_ms_ = now_ms_ + 6000; }
    }

    void release_button(const char* why) {
        prank_ = Prank::NONE;
        steal_v_ = 0;
        if (why) goose_.shout(why);
        next_prank_ms_ = now_ms_ + 9000 + prand() % 8000;
    }

    void start_prank() {
        static const char* const MEMES[] = {
            "Tem certeza que quer instalar? Eu moro nesse disco. QUÁ.",
            "Dica do Gaspar: senha com nome de time de futebol eu adivinho em 2 segundos.",
            "Fiz cópia de segurança do disco. Mentira, foi o instalador. Mas eu ajudei. Quá!",
            "Windows? Pode ficar, eu divido o disco sem apagar seus arquivos. Quá!",
            "Escolha ABNT2. Eu já testei o cedilha: ç ç ç. QUÁ.",
            "Fuso de Brasília sem horário de verão desde 2019. Até o ganso sabe.",
            "Se o botão fugir, não fui eu. Talvez tenha sido eu.",
            "Quer pão? Instala primeiro.",
        };
        uint32_t r = prand() % 10;
        if (steal_allowed() && r < 4 && next_btn_.w > 0) {
            prank_ = Prank::STEAL_WALK;
            prank_t0_ = now_ms_;
            goose_.walk_to(static_cast<float>(next_btn_.x + next_btn_.w / 2), static_cast<float>(next_btn_.bottom() + 6));
            goose_.shout("Que botão bonito…");
        } else if (step_ == S_ACCOUNT && f_[F_PW].len && r < 7) {
            prank_ = Prank::PEEK;
            prank_t0_ = now_ms_;
            goose_.walk_to(static_cast<float>(body_.x + body_.w / 2), static_cast<float>(body_.y + body_.h / 2));
        } else if (r < 8) {
            goose_.bring_note(MEMES[prand() % (sizeof(MEMES) / sizeof(MEMES[0]))]);
        } else {
            goose_.dance();
            goose_.shout("QUÁ QUÁ!");
        }
        ++pranks_done_;
        next_prank_ms_ = now_ms_ + 11000 + prand() % 9000;
    }

    void goose_tick(uint64_t now) {
        if (!goose_on_ || body_.w <= 0) return;
        if (!goose_.cfg.enabled) goose_.set_enabled(true, body_);
        Rect walk = body_.inset(ui_px(40), ui_px(60));
        if (busy()) {
            // Gravando: Gaspar dorme no canto e nao participa de nada.
            if (prank_ != Prank::NONE) { prank_ = Prank::NONE; steal_dx_ = 0; }
            goose_.nap_at(static_cast<float>(body_.right() - ui_px(70)), static_cast<float>(body_.bottom() - ui_px(70)));
            goose_.update(now, walk, 0, 0, 120000, 0, pct_);
            return;
        }
        if (!next_prank_ms_) next_prank_ms_ = now + 7000;
        // Troca de etapa sem permissao para roubar: devolve o botao na hora.
        if (!steal_allowed() && (prank_ == Prank::STEAL_WALK || prank_ == Prank::STEAL_DRAG || prank_ == Prank::STEAL_HOLD)) release_button(nullptr);
        const float maxd = -static_cast<float>(ui_px(170));
        switch (prank_) {
            case Prank::NONE:
                if (now >= next_prank_ms_ && goose_.notes_open() < 2) start_prank();
                break;
            case Prank::STEAL_WALK:
                if (goose_.at_target()) { prank_ = Prank::STEAL_DRAG; prank_t0_ = now; goose_.shout("Meu botão agora!"); }
                else if (now - prank_t0_ > 9000) release_button(nullptr);
                break;
            case Prank::STEAL_DRAG: {
                float t = static_cast<float>(now - prank_t0_) / 2200.0f;
                if (t > 1) t = 1;
                steal_dx_ = maxd * (t * t * (3 - 2 * t));            // smoothstep: arrasta com esforco
                goose_.hold_at(static_cast<float>(next_btn_.x + next_btn_.w / 2) + steal_dx_ - ui_px(8), static_cast<float>(next_btn_.bottom() + 6));
                if (t >= 1) { prank_ = Prank::STEAL_HOLD; prank_t0_ = now; goose_.shout("QUÁ! Vem pegar!"); }
                break;
            }
            case Prank::STEAL_HOLD:
                goose_.hold_at(static_cast<float>(next_btn_.x + next_btn_.w / 2) + steal_dx_ - ui_px(8), static_cast<float>(next_btn_.bottom() + 6));
                if (now - prank_t0_ > 3500) release_button("Tá, devolvo…");
                break;
            case Prank::PEEK:
                if (goose_.at_target() || now - prank_t0_ > 5000) {
                    goose_.shout(strength_.level <= instacc::Level::FRACA ? "Eu vi! Até eu adivinho!" : "Não vi nada… ***");
                    prank_ = Prank::NONE;
                }
                break;
        }
        // Mola amortecida devolvendo o botao (zeta ~0,5): x'' = -k x - c x'
        if (prank_ == Prank::NONE && (steal_dx_ != 0 || steal_v_ != 0)) {
            const float dt = 1.0f / 60.0f, k = 120.0f, c = 11.0f;
            for (int i = 0; i < 2; ++i) { float a = -k * steal_dx_ - c * steal_v_; steal_v_ += a * dt; steal_dx_ += steal_v_ * dt; }
            if (steal_dx_ > -0.5f && steal_dx_ < 0.5f && steal_v_ > -2 && steal_v_ < 2) { steal_dx_ = 0; steal_v_ = 0; }
        }
        goose_.update(now, walk, next_btn_.x, next_btn_.y, 0, 0, pct_);
    }
    int32_t ui_px(int32_t v) const { return v * pct_ / 100; }

    // ------------------------------------------------------------ App
    void tick(uint64_t now_ms) override {
        now_ms_ = now_ms;
        if (phase_ == Phase::PRECHECK || phase_ == Phase::SNAPSHOT || phase_ == Phase::WRITE) step_phase();
        if (step_ == S_PROGRESS && now_ms - slide_t0_ > 6000) { slide_ = (slide_ + 1) % 6; slide_t0_ = now_ms; }
        goose_tick(now_ms);
    }
    bool animating() const override {
        return phase_ == Phase::PRECHECK || phase_ == Phase::SNAPSHOT || phase_ == Phase::WRITE || goose_.active() ||
               steal_dx_ != 0 || goose_.notes_open() > 0;
    }
    bool busy() const { return phase_ == Phase::PRECHECK || phase_ == Phase::SNAPSHOT || phase_ == Phase::WRITE; }
    bool can_cancel() const { return phase_ == Phase::PRECHECK || phase_ == Phase::SNAPSHOT; }

    bool step_valid(Step s, const char** why = nullptr) {
        if (why) *why = nullptr;
        if (s == S_ACCOUNT) return account_ok(why);
        if (s == S_DISK) {
            if (selected_ < 0) { if (why) *why = "Escolha um disco."; return false; }
            if (mode_ == Mode::ALONGSIDE) {
                if (!dual_fresh_) analyze_dual();
                if (!dual_.possible()) { if (why) *why = dual_.why; return false; }
            }
        }
        return true;
    }

    void go_next() {
        if (busy()) return;
        if (!step_valid(step_)) return;
        switch (step_) {
            case S_WELCOME: step_ = S_REGION; break;
            case S_REGION:  step_ = S_ACCOUNT; focus_ = f_[F_NAME].len ? -1 : F_NAME; break;
            case S_ACCOUNT: refresh_disks(); if (mode_ == Mode::ALONGSIDE) analyze_dual(); step_ = S_DISK; focus_ = -1; break;
            case S_DISK:    compute_precheck(); confirm_erase_ = false; step_ = S_SUMMARY; break;
            default: break;
        }
        for (int i = 0; i < F_COUNT; ++i) f_[i].focus = (i == focus_);
    }
    void go_back() {
        if (busy()) return;
        if (step_ == S_REGION) step_ = S_WELCOME;
        else if (step_ == S_ACCOUNT) step_ = S_REGION;
        else if (step_ == S_DISK) step_ = S_ACCOUNT;
        else if (step_ == S_SUMMARY) step_ = S_DISK;
        else if (step_ == S_DONE) { step_ = S_WELCOME; phase_ = Phase::IDLE; refresh_disks(); celebrated_ = false; }
    }

    static bool kb_char_ok(uint32_t) { return true; }

    bool key(const InputEvent& ev) override {
        if (busy()) return false;
        if (step_ == S_WELCOME && kbtest_.focus) {
            int r = kbtest_.key(ev);
            if (r == 2 || r == 3) kbtest_.focus = false;
            if (r) { redraw(); return true; }
        }
        if (step_ == S_ACCOUNT) {
            if (ev.key == Key::TAB) {
                focus_ = (focus_ + ((ev.mods & Mod::SHIFT) ? F_COUNT - 1 : 1)) % F_COUNT;
                if (focus_ < 0) focus_ = 0;
                for (int i = 0; i < F_COUNT; ++i) f_[i].focus = (i == focus_);
                redraw();
                return true;
            }
            if (focus_ >= 0) {
                f_[focus_].focus = true;
                int r = f_[focus_].key(ev);
                if (r == 1) {
                    if (focus_ == F_NAME) sync_suggestions();
                    if (focus_ == F_USER) user_edited_ = true;
                    if (focus_ == F_HOST) host_edited_ = true;
                    update_strength();
                    react_to_password();
                }
                if (r == 2) { if (focus_ < F_COUNT - 1) { f_[focus_].focus = false; ++focus_; f_[focus_].focus = true; } else go_next(); }
                if (r == 3) { f_[focus_].focus = false; focus_ = -1; }
                if (r) { redraw(); return true; }
            }
        }
        if (step_ == S_DISK && ndisks_ > 0 && (ev.key == Key::LEFT || ev.key == Key::RIGHT || ev.key == Key::UP || ev.key == Key::DOWN)) {
            int d = (ev.key == Key::LEFT || ev.key == Key::UP) ? -1 : 1;
            click(C_DISK_BASE + (selected_ + d + ndisks_) % ndisks_, 0, 0);
            redraw();
            return true;
        }
        if (step_ == S_DISK && ev.key == Key::CHAR && (ev.cp == 'w' || ev.cp == 'W')) { click(C_INST_DUAL, 0, 0); redraw(); return true; }
        if (step_ == S_DISK && ev.key == Key::CHAR && (ev.cp == 'e' || ev.cp == 'E')) { click(C_INST_ERASE, 0, 0); redraw(); return true; }
        if (ev.key == Key::ENTER && step_ < S_SUMMARY) { go_next(); redraw(); return true; }
        if (ev.key == Key::ESC && step_ > S_WELCOME && step_ <= S_SUMMARY) { go_back(); redraw(); return true; }
        return false;
    }

    void react_to_password() {
        if (!goose_.active()) { last_level_ = strength_.level; return; }
        if (f_[F_PW].len >= 4 && strength_.level != last_level_) {
            if (strength_.level <= instacc::Level::FRACA) goose_.shout(strength_.dictionary ? "Essa é manjada! QUÁ" : "Senha fraca! QUÁ");
            else if (strength_.level == instacc::Level::MUITO_FORTE) goose_.shout("Uau. Respeito.");
        }
        last_level_ = strength_.level;
    }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        (void)mx; (void)my;
        if (busy()) {                       // durante a instalacao so o Cancelar (quando seguro) responde
            if (ctrl == C_CANCEL && can_cancel()) { tracker_.request_cancel(); set_msg(progress_pct_, "Cancelando com segurança…"); }
            else if (ctrl == C_LOG) log_open_ = !log_open_;
            else if (ctrl == C_SLIDE_PREV) { slide_ = (slide_ + 5) % 6; slide_t0_ = now_ms_; }
            else if (ctrl == C_SLIDE_NEXT) { slide_ = (slide_ + 1) % 6; slide_t0_ = now_ms_; }
            return;
        }
        if (ctrl != C_KBTEST) kbtest_.focus = false;
        if (ctrl == C_KB_ABNT2) { opt_.kb_layout = 0; hal::set_keyboard_layout(KbLayout::ABNT2); if (env_.settings) env_.settings->kb_layout = 0; }
        else if (ctrl == C_KB_US) { opt_.kb_layout = 1; hal::set_keyboard_layout(KbLayout::US); if (env_.settings) env_.settings->kb_layout = 1; }
        else if (ctrl == C_KBTEST) kbtest_.focus = true;
        else if (ctrl == C_MODE_AUTO) opt_.boot_mode = 0;
        else if (ctrl == C_MODE_NATIVO) opt_.boot_mode = 1;
        else if (ctrl == C_MODE_FW) opt_.boot_mode = 2;
        else if (ctrl == C_GOOSE_TOGGLE) set_goose(!goose_on_);
        else if (ctrl == C_GOOSE) {
            if (prank_ == Prank::STEAL_DRAG || prank_ == Prank::STEAL_HOLD || prank_ == Prank::STEAL_WALK) release_button("Ai! Tá bom, tá bom!");
            goose_.poke();
        } else if (ctrl >= C_NOTE_CLOSE && ctrl < C_NOTE_CLOSE + Companion::MAX_NOTES) goose_.close_note(ctrl - C_NOTE_CLOSE);
        else if (ctrl >= C_ZONE_BASE && ctrl < C_ZONE_BASE + 16) {
            int nz = 0; const instacc::Zone* z = instacc::zones(nz);
            int i = ctrl - C_ZONE_BASE;
            if (i < nz) { zone_ = i; if (env_.settings) env_.settings->tz_offset_min = z[i].off_min; }
        } else if (ctrl >= C_FIELD_BASE && ctrl < static_cast<int32_t>(C_FIELD_BASE) + static_cast<int32_t>(F_COUNT)) {
            focus_ = ctrl - C_FIELD_BASE;
            for (int i = 0; i < F_COUNT; ++i) f_[i].focus = (i == focus_);
        } else if (ctrl == C_SHOWPW) show_pw_ = !show_pw_;
        else if (ctrl == C_INST_ERASE) { mode_ = Mode::ERASE; precheck_fresh_ = false; }
        else if (ctrl == C_INST_DUAL) { mode_ = Mode::ALONGSIDE; analyze_dual(); precheck_fresh_ = false; }
        else if (ctrl == C_CONFIRM) confirm_erase_ = !confirm_erase_;
        else if (ctrl == C_COPY_USER) opt_.copy_user_files = !opt_.copy_user_files;
        else if (ctrl == C_VERIFY_SHA) opt_.verify_sha256 = !opt_.verify_sha256;
        else if (ctrl == C_RESCAN) { refresh_disks(); if (mode_ == Mode::ALONGSIDE) analyze_dual(); }
        else if (ctrl == C_LOG) log_open_ = !log_open_;
        else if (ctrl == C_REBOOT) { if (env_.info) hal::reboot(*env_.info); }
        else if (ctrl >= C_DISK_BASE && ctrl < C_DISK_BASE + 8) {
            int idx = ctrl - C_DISK_BASE;
            if (idx < ndisks_) { selected_ = idx; precheck_fresh_ = false; dual_fresh_ = false; if (mode_ == Mode::ALONGSIDE) analyze_dual(); }
        } else if (ctrl == C_BACK) go_back();
        else if (ctrl == C_NEXT) go_next();
        else if (ctrl == C_INSTALL_NOW) {
            if (step_ == S_SUMMARY) {
                compute_precheck();
                if (precheck_.ok && (mode_ == Mode::ALONGSIDE || confirm_erase_) && account_ok()) start_install();
            }
        }
        if (step_ == S_ACCOUNT) { update_strength(); }
        redraw();
    }

    // ------------------------------------------------------------ desenho
    static void size_text(char* out, size_t n, uint64_t mib) {
        if (mib >= 1024) {
            kstd::cat_u64(out, mib / 1024, n);
            uint64_t frac = (mib % 1024) * 10 / 1024;
            if (frac) { kstd::strcat_safe(out, ",", n); kstd::cat_u64(out, frac, n); }
            kstd::strcat_safe(out, " GiB", n);
        } else { kstd::cat_u64(out, mib, n); kstd::strcat_safe(out, " MiB", n); }
    }

    void check_row(Ui& ui, int32_t x, int32_t& y, int32_t w, bool ok, const char* label, const char* detail, bool warn = false) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        Color c = ok ? (warn ? t.orange : t.green) : t.red;
        int32_t s = ui.px(16);
        g.fill_circle(static_cast<float>(x + s / 2), static_cast<float>(y + ui.px(10)), static_cast<float>(s / 2 + ui.px(2)), with_alpha(c, 40));
        g.icon(x, y + ui.px(2), s, ok ? (warn ? gfont::ICON_WARN : gfont::ICON_CHECK) : gfont::ICON_CLOSE, c);
        g.text(x + ui.px(28), y + ui.px(2), label, t.text, ui.font(Type::body_med), ui.px(200));
        if (detail && *detail) g.text(x + ui.px(230), y + ui.px(3), detail, t.text2, ui.font(Type::caption), w - ui.px(234));
        y += ui.px(25);
    }

    void option_card(Ui& ui, Rect r, bool sel, uint16_t icon, const char* title, const char* sub, int32_t ctrl, bool enabled = true) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        ui.hot(r, Hit::APP, app_ctrl(WIN_INSTALLER, ctrl));
        g.fill_round(r, ui.px(12), sel ? t.accent_soft : t.card);
        g.stroke_round(r, ui.px(12), sel ? t.accent : t.border, sel ? 2.0f : 1.0f);
        Rect ic{r.x + ui.px(14), r.y + (r.h - ui.px(40)) / 2, ui.px(40), ui.px(40)};
        g.fill_round(ic, ui.px(10), sel ? t.accent : with_alpha(t.text3, 40));
        g.icon(ic.x + ui.px(10), ic.y + ui.px(10), ui.px(20), icon, sel ? Color{255, 255, 255, 255} : t.text2);
        g.text(r.x + ui.px(66), r.y + ui.px(12), title, enabled ? t.text : t.text3, ui.font(Type::body_bold), r.w - ui.px(76));
        g.text_wrapped({r.x + ui.px(66), r.y + ui.px(34), r.w - ui.px(78), r.h - ui.px(38)}, sub, t.text2, ui.font(Type::caption));
    }

    void field(Ui& ui, Rect r, int i, const char* label, const char* ph, bool secret, const char* hint = nullptr, bool bad = false) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.text(r.x, r.y, label, t.text2, ui.font(Type::caption), r.w);
        Rect fr{r.x, r.y + ui.px(18), r.w, ui.px(34)};
        ui.hot(fr, Hit::APP, app_ctrl(WIN_INSTALLER, C_FIELD_BASE + i));
        char mask[3 * 48 + 1] = "";
        if (secret && !show_pw_) {
            int n = 0;
            for (int k = 0; k < f_[i].len; ++k) if ((static_cast<uint8_t>(f_[i].buf[k]) & 0xC0) != 0x80) ++n;
            for (int k = 0; k < n && k < 40; ++k) kstd::strcat_safe(mask, "\xE2\x80\xA2", sizeof(mask));
        }
        ui.text_field(fr, secret && !show_pw_ ? mask : f_[i].buf, ph, focus_ == i, 0xFFFF, ((now_ms_ / 530) & 1) == 0);
        if (bad) g.stroke_round(fr, ui.px(7), t.red, 1.4f);
        if (hint) g.text(r.x, fr.bottom() + ui.px(3), hint, bad ? t.red : t.text3, ui.font(Type::caption), r.w);
    }

    void render_sidebar(Ui& ui, Rect side) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(side, t.sidebar);
        g.fill_rect({side.right() - 1, side.y, 1, side.h}, t.border);
        ui.logo(side.x + ui.px(20), side.y + ui.px(18), ui.px(42));
        g.text(side.x + ui.px(72), side.y + ui.px(22), "Instalador", t.text, ui.font(Type::body_bold));
        g.text(side.x + ui.px(72), side.y + ui.px(44), "GiraOS Elite 4.1", t.text3, ui.font(Type::caption));
        static constexpr const char* STEPS[STEP_COUNT] = { "Boas-vindas", "Região e fuso", "Sua conta", "Disco e modo", "Resumo", "Instalação", "Concluído" };
        int32_t sy = side.y + ui.px(84);
        const int cur_i = static_cast<int>(step_);
        // Trilho vertical animado: preenchimento proporcional ao avanco.
        int32_t rail_x = side.x + ui.px(30);
        g.fill_rect({rail_x - 1, sy + ui.px(17), 2, ui.px(38) * (STEP_COUNT - 1)}, t.border);
        g.fill_rect({rail_x - 1, sy + ui.px(17), 2, ui.px(38) * cur_i}, t.green);
        for (int i = 0; i < STEP_COUNT; ++i) {
            bool cur = cur_i == i, done = cur_i > i;
            Rect sr{side.x + ui.px(12), sy, side.w - ui.px(24), ui.px(34)};
            if (cur) g.fill_round(sr, ui.px(8), t.accent);
            float cx = static_cast<float>(sr.x + ui.px(18)), cy = static_cast<float>(sr.y + ui.px(17));
            Color dot = cur ? Color{255, 255, 255, 255} : (done ? t.green : t.border);
            g.fill_circle(cx, cy, static_cast<float>(ui.px(10)), dot);
            if (done) g.icon(sr.x + ui.px(11), sr.y + ui.px(10), ui.px(14), gfont::ICON_CHECK, Color{255, 255, 255, 255});
            else {
                char n[2] = {static_cast<char>('1' + i), 0};
                g.text(sr.x + ui.px(15), sr.y + ui.px(9), n, cur ? t.accent : t.text2, ui.font(Type::caption));
            }
            Color tc = cur ? Color{255, 255, 255, 255} : (done ? t.text : t.text2);
            g.text(sr.x + ui.px(38), sr.y + ui.px(9), STEPS[i], tc, ui.font(cur ? Type::body_bold : Type::body), sr.w - ui.px(42));
            sy += ui.px(38);
        }
        char arch[48] = "Alvo: ";
        kstd::strcat_safe(arch, installer::native_boot_file(), sizeof(arch));
        g.text(side.x + ui.px(20), side.bottom() - ui.px(66), arch, t.text3, ui.font(Type::caption), side.w - ui.px(28));
        g.text(side.x + ui.px(20), side.bottom() - ui.px(48), mode_ == Mode::ALONGSIDE ? "Ao lado do Windows" : "Instalação completa", t.text3, ui.font(Type::caption), side.w - ui.px(28));
        if (goose_on_) g.text(side.x + ui.px(20), side.bottom() - ui.px(30), busy() ? "Gaspar: dormindo (gravando)" : "Gaspar: acordado", t.text3, ui.font(Type::caption), side.w - ui.px(28));
    }

    void render_welcome(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = m.y;
        // v4.5 a11y: janela baixa (ex.: 150% em 1920x1080) -> heroi compacto e sem textos de apoio,
        // para o cartao do Gaspar nao invadir o rodape "Continuar" (auditoria de sobreposicao)
        const bool tight = m.h < ui.px(366);
        // Heroi animado: tres aneis girando em torno do logotipo.
        Rect hero{m.x, y, m.w, ui.px(tight ? 64 : 118)};
        g.fill_round_vgradient(hero, ui.px(14), with_alpha(t.accent, 70), with_alpha(t.accent, 18));
        float ph = static_cast<float>(now_ms_ % 6000) / 6000.0f * 6.2831853f;
        float hx = static_cast<float>(hero.x + ui.px(64)), hy = static_cast<float>(hero.y + hero.h / 2);
        for (int k = 0; k < (tight ? 0 : 3); ++k) {
            float a = ph * (k == 1 ? -1.3f : 1.0f) + static_cast<float>(k) * 2.1f;
            float rr = static_cast<float>(ui.px(30 + k * 6));
            g.fill_circle(hx + rr * static_cast<float>(kmath::cos(a)), hy + rr * static_cast<float>(kmath::sin(a)), static_cast<float>(ui.px(4 - k)), with_alpha(t.accent, 200 - k * 50));
        }
        ui.logo(hero.x + ui.px(tight ? 16 : 40), hero.y + hero.h / 2 - ui.px(tight ? 20 : 24), ui.px(tight ? 40 : 48));
        g.text(hero.x + ui.px(tight ? 72 : 120), hero.y + ui.px(tight ? 18 : 24), "Bem-vindo ao GiraOS Elite", t.text, ui.font(Type::title_lg), hero.w - ui.px(tight ? 82 : 130));
        if (!tight) g.text_wrapped({hero.x + ui.px(120), hero.y + ui.px(62), hero.w - ui.px(136), ui.px(48)},
                       "Instale sozinho ou ao lado do Windows. Nada é gravado antes da revisão final, com cópia de segurança automática.",
                       t.text2, ui.font(Type::body));
        y = hero.bottom() + ui.px(20);
        ui.section(m.x, y, "FORMATO DO TECLADO");
        y += ui.px(18);
        static constexpr const char* KB[2] = {"Português (ABNT2)", "Inglês (US)"};
        ui.segmented({m.x, y, ui.px(320), ui.px(34)}, KB, 2, opt_.kb_layout, Hit::APP, app_ctrl(WIN_INSTALLER, C_KB_ABNT2));
        Rect tf{m.x + ui.px(336), y, m.w - ui.px(336), ui.px(34)};
        ui.hot(tf, Hit::APP, app_ctrl(WIN_INSTALLER, C_KBTEST));
        ui.text_field(tf, kbtest_.buf, "Teste aqui: ç á ã õ ê ? / ;", kbtest_.focus, gfont::ICON_KEYBOARD, ((now_ms_ / 530) & 1) == 0);
        y += ui.px(52);
        ui.section(m.x, y, "MODO DE INICIALIZAÇÃO");
        y += ui.px(18);
        static constexpr const char* BM[3] = {"Automático", "Nativo", "Compatível (UEFI)"};
        ui.segmented({m.x, y, ui.px(420), ui.px(34)}, BM, 3, opt_.boot_mode, Hit::APP, app_ctrl(WIN_INSTALLER, C_MODE_AUTO));
        y += ui.px(40);
        if (!tight) g.text(m.x, y, opt_.boot_mode == 0 ? "Usa drivers nativos quando o hardware é reconhecido; caso contrário, usa o modo compatível."
                     : opt_.boot_mode == 1 ? "Usa drivers próprios de disco e entrada para máximo desempenho."
                                            : "Usa teclado, vídeo e disco do firmware: opção mais compatível.",
               t.text3, ui.font(Type::caption), m.w);
        if (!tight) y += ui.px(30);
        Rect gc{m.x, y, m.w, ui.px(62)};
        ui.card(gc);
        g.text(gc.x + ui.px(16), gc.y + ui.px(12), "Gaspar, o ganso travesso", t.text, ui.font(Type::body_bold), gc.w - ui.px(90));
        g.text(gc.x + ui.px(16), gc.y + ui.px(34), "Rouba botões, traz bilhetes e comenta sua senha. Dorme durante a gravação.", t.text2, ui.font(Type::caption), gc.w - ui.px(90));
        ui.toggle({gc.right() - ui.px(62), gc.y + ui.px(19), ui.px(44), ui.px(24)}, goose_on_, Hit::APP, app_ctrl(WIN_INSTALLER, C_GOOSE_TOGGLE), "Gaspar, o ganso travesso");
    }

    void render_region(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = m.y;
        g.text(m.x, y, "Região e fuso horário", t.text, ui.font(Type::title_lg), m.w);
        y += ui.px(36);
        g.text(m.x, y, "O Brasil não tem horário de verão desde 2019. O fuso escolhido já vale nesta sessão.", t.text2, ui.font(Type::body), m.w);
        y += ui.px(30);
        int nz = 0; const instacc::Zone* z = instacc::zones(nz);
        // Relogio ao vivo
        Rect clk{m.right() - ui.px(190), y, ui.px(190), ui.px(150)};
        ui.card(clk);
        int64_t ep = env_.info ? wallclock::boot_epoch(env_.info->boot_time) : 0;
        int64_t up = env_.stats ? static_cast<int64_t>(env_.stats->uptime_sec) : static_cast<int64_t>(now_ms_ / 1000);
        wallclock::DateTime dt = wallclock::from_epoch(ep + up + z[zone_].off_min * 60);
        char hm[16]; wallclock::format_hms(dt, hm, sizeof(hm), true);
        // mostrador analogico
        float cx = static_cast<float>(clk.x + clk.w / 2), cy = static_cast<float>(clk.y + ui.px(58)), R = static_cast<float>(ui.px(42));
        g.fill_circle(cx, cy, R, with_alpha(t.accent, 30));
        for (int k = 0; k < 12; ++k) { float a = static_cast<float>(k) * 0.5235988f; g.fill_circle(cx + (R - 5) * static_cast<float>(kmath::sin(a)), cy - (R - 5) * static_cast<float>(kmath::cos(a)), 1.6f, t.text3); }
        float am = static_cast<float>(dt.minute + dt.second / 60.0) * 0.10471976f, ah = static_cast<float>((dt.hour % 12) + dt.minute / 60.0) * 0.5235988f, as = static_cast<float>(dt.second) * 0.10471976f;
        g.line(cx, cy, cx + R * 0.5f * static_cast<float>(kmath::sin(ah)), cy - R * 0.5f * static_cast<float>(kmath::cos(ah)), 3.0f, t.text);
        g.line(cx, cy, cx + R * 0.78f * static_cast<float>(kmath::sin(am)), cy - R * 0.78f * static_cast<float>(kmath::cos(am)), 2.0f, t.text);
        g.line(cx, cy, cx + R * 0.85f * static_cast<float>(kmath::sin(as)), cy - R * 0.85f * static_cast<float>(kmath::cos(as)), 1.0f, t.red);
        g.text_center({clk.x, clk.y + ui.px(106), clk.w, ui.px(22)}, hm, t.text, ui.font(Type::body_bold));
        char off[24] = "UTC";
        int m_ = z[zone_].off_min;
        kstd::strcat_safe(off, m_ < 0 ? "-" : "+", sizeof(off));
        kstd::cat_u64(off, static_cast<uint64_t>((m_ < 0 ? -m_ : m_) / 60), sizeof(off));
        g.text_center({clk.x, clk.y + ui.px(126), clk.w, ui.px(18)}, off, t.text3, ui.font(Type::caption));
        // Lista de fusos
        int32_t lw = m.w - ui.px(206);
        for (int i = 0; i < nz; ++i) {
            Rect r{m.x, y, lw, ui.px(44)};
            bool sel = i == zone_;
            ui.hot(r, Hit::APP, app_ctrl(WIN_INSTALLER, C_ZONE_BASE + i));
            g.fill_round(r, ui.px(9), sel ? t.accent_soft : (i & 1 ? t.window : t.card));
            if (sel) g.stroke_round(r, ui.px(9), t.accent, 1.6f);
            g.icon(r.x + ui.px(12), r.y + ui.px(13), ui.px(18), i < 5 ? gfont::ICON_GLOBE : gfont::ICON_CLOCK, sel ? t.accent : t.text3);
            g.text(r.x + ui.px(40), r.y + ui.px(5), z[i].city, t.text, ui.font(Type::body_med), lw - ui.px(110));
            g.text(r.x + ui.px(40), r.y + ui.px(24), z[i].states, t.text3, ui.font(Type::caption), lw - ui.px(110));
            char o[16] = "UTC";
            int v = z[i].off_min;
            kstd::strcat_safe(o, v < 0 ? "-" : "+", sizeof(o));
            kstd::cat_u64(o, static_cast<uint64_t>((v < 0 ? -v : v) / 60), sizeof(o));
            g.text(r.right() - ui.px(64), r.y + ui.px(13), o, sel ? t.accent : t.text2, ui.font(Type::body_med));
            y += ui.px(48);
            if (y > m.bottom() - ui.px(44)) break;
        }
    }

    void render_account(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = m.y;
        g.text(m.x, y, "Crie sua conta", t.text, ui.font(Type::title_lg), m.w);
        y += ui.px(34);
        g.text(m.x, y, "Sua senha é protegida com criptografia forte e nunca é salva em texto puro.", t.text2, ui.font(Type::caption), m.w);
        y += ui.px(26);
        int32_t half = (m.w - ui.px(16)) / 2;
        field(ui, {m.x, y, m.w, ui.px(70)}, F_NAME, "Nome completo", "Ex.: Ana Souza", false);
        y += ui.px(64);
        bool ubad = f_[F_USER].len && !instacc::valid_username(f_[F_USER].buf);
        field(ui, {m.x, y, half, ui.px(70)}, F_USER, "Nome de usuário", "ana", false, ubad ? "minúsculas, dígitos, _ ou -" : "sugerido a partir do nome", ubad);
        bool hbad = !instacc::valid_hostname(f_[F_HOST].buf);
        field(ui, {m.x + half + ui.px(16), y, half, ui.px(70)}, F_HOST, "Nome do computador", "giraos-pc", false, hbad ? "letras, dígitos e hífen" : "visível na rede local", hbad);
        y += ui.px(76);
        field(ui, {m.x, y, half, ui.px(70)}, F_PW, "Senha", "opcional (sem senha = entra direto)", true);
        bool mism = f_[F_PW2].len && !pw_match();
        field(ui, {m.x + half + ui.px(16), y, half, ui.px(70)}, F_PW2, "Confirmar senha", "repita a senha", true, mism ? "as senhas não conferem" : nullptr, mism);
        ui.button({m.right() - ui.px(96), y - ui.px(4), ui.px(96), ui.px(22)}, show_pw_ ? "Ocultar" : "Mostrar", Hit::APP, app_ctrl(WIN_INSTALLER, C_SHOWPW), Ui::Btn::SECONDARY);
        y += ui.px(76);
        // Medidor de forca: 5 segmentos com cor por nivel.
        Rect meter{m.x, y, m.w, ui.px(84)};
        ui.card(meter);
        int lvl = static_cast<int>(strength_.level);
        Color lc = lvl <= 1 ? t.red : lvl == 2 ? t.orange : lvl == 3 ? Color{230, 190, 40, 255} : t.green;
        int32_t seg_w = (meter.w - ui.px(32) - ui.px(4) * 4) / 5;
        for (int k = 0; k < 5; ++k) {
            Rect s{meter.x + ui.px(16) + k * (seg_w + ui.px(4)), meter.y + ui.px(14), seg_w, ui.px(8)};
            g.fill_round(s, ui.px(4), k < lvl ? lc : with_alpha(t.text3, 50));
        }
        char line[128];
        kstd::strcpy_safe(line, instacc::level_name(strength_.level), sizeof(line));
        if (f_[F_PW].len) {
            kstd::strcat_safe(line, "  ·  ", sizeof(line));
            kstd::cat_u64(line, static_cast<uint64_t>(strength_.bits + 0.5), sizeof(line));
            kstd::strcat_safe(line, " bits de entropia", sizeof(line));
        }
        g.text(meter.x + ui.px(16), meter.y + ui.px(30), line, f_[F_PW].len ? lc : t.text2, ui.font(Type::body_bold), meter.w - ui.px(32));
        char tip[160] = "";
        if (!f_[F_PW].len) kstd::strcpy_safe(tip, "Sem senha, a tela de bloqueio abre com Enter. Recomendado apenas em computador pessoal.", sizeof(tip));
        else {
            char tm[48]; instacc::human_time(strength_.crack_s, tm, sizeof(tm));
            kstd::strcpy_safe(tip, "Resistência estimada da senha: ", sizeof(tip));
            kstd::strcat_safe(tip, tm, sizeof(tip));
            if (strength_.has_personal) kstd::strcat_safe(tip, "  ·  contém seu nome", sizeof(tip));
            else if (strength_.dictionary) kstd::strcat_safe(tip, "  ·  contém senha comum", sizeof(tip));
            else if (strength_.sequence) kstd::strcat_safe(tip, "  ·  contém sequência", sizeof(tip));
        }
        g.text(meter.x + ui.px(16), meter.y + ui.px(54), tip, t.text3, ui.font(Type::caption), meter.w - ui.px(32));
    }

    void disk_bar(Ui& ui, Rect bar) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_round(bar, ui.px(8), t.card);
        g.stroke_round(bar, ui.px(8), t.border);
        block::Device* dev = target_device();
        if (!dev) return;
        if (mode_ == Mode::ERASE) {
            installer::PartitionPlan plan = installer::compute_plan(*dev);
            int32_t esp_w = plan.data_mib > 0 ? kstd::max_i32(ui.px(130), bar.w / 5) : bar.w;
            g.fill_round({bar.x, bar.y, esp_w, bar.h}, ui.px(8), t.accent);
            char esp[48] = "EFI ";
            kstd::cat_u64(esp, plan.esp_mib, sizeof(esp));
            kstd::strcat_safe(esp, " MiB", sizeof(esp));
            g.text(bar.x + ui.px(10), bar.y + (bar.h - ui.px(14)) / 2, esp, Color{255, 255, 255, 255}, ui.font(Type::caption), esp_w - ui.px(14));
            if (plan.data_mib > 0) {
                g.fill_round({bar.x + esp_w + ui.px(3), bar.y, bar.w - esp_w - ui.px(3), bar.h}, ui.px(8), t.green);
                char dat[64] = "GiraOS /disco ";
                size_text(dat, sizeof(dat), plan.data_mib);
                g.text(bar.x + esp_w + ui.px(14), bar.y + (bar.h - ui.px(14)) / 2, dat, Color{20, 24, 28, 255}, ui.font(Type::caption), bar.w - esp_w - ui.px(20));
            }
            return;
        }
        // Dual boot: particoes existentes em cinza (proporcionais), espaco livre em verde.
        fat32::PartitionInfo parts[16]{};
        int n = fat32::read_partitions(*dev, parts, 16);
        const double total = static_cast<double>(dev->sector_count);
        auto xof = [&](uint64_t lba) { return bar.x + static_cast<int32_t>(static_cast<double>(bar.w) * static_cast<double>(lba) / total); };
        for (int i = 0; i < n; ++i) {
            int32_t x0 = xof(parts[i].start_lba), x1 = xof(parts[i].start_lba + parts[i].sector_count);
            if (x1 - x0 < 3) x1 = x0 + 3;
            Color c = parts[i].is_esp ? with_alpha(t.accent, 200) : with_alpha(t.text3, 120);
            g.fill_rect({x0, bar.y + ui.px(3), x1 - x0 - 1, bar.h - ui.px(6)}, c);
            if (x1 - x0 > ui.px(70)) g.text(x0 + ui.px(6), bar.y + (bar.h - ui.px(14)) / 2, parts[i].is_esp ? "EFI" : (parts[i].name[0] ? parts[i].name : "Windows"), Color{255, 255, 255, 255}, ui.font(Type::caption), x1 - x0 - ui.px(10));
        }
        if (dual_.gap.sectors) {
            int32_t x0 = xof(dual_.gap.start), x1 = xof(dual_.gap.start + dual_.gap.sectors);
            if (x1 - x0 < 4) x1 = x0 + 4;
            float pulse = 0.5f + 0.5f * static_cast<float>(kmath::sin(static_cast<double>(now_ms_ % 2000) / 2000.0 * 6.2831853));
            g.fill_rect({x0, bar.y + ui.px(3), x1 - x0, bar.h - ui.px(6)}, with_alpha(t.green, static_cast<uint8_t>(150 + 90 * pulse)));
            char s[48] = "GiraOS ";
            size_text(s, sizeof(s), dual_.gap.sectors / 2048);
            if (x1 - x0 > ui.px(80)) g.text(x0 + ui.px(6), bar.y + (bar.h - ui.px(14)) / 2, s, Color{20, 24, 28, 255}, ui.font(Type::caption), x1 - x0 - ui.px(10));
        }
    }

    void render_disk(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = m.y;
        g.text(m.x, y, "Disco e tipo de instalação", t.text, ui.font(Type::title_lg), m.w - ui.px(150));
        ui.button({m.right() - ui.px(130), y, ui.px(130), ui.px(30)}, "Redetectar", Hit::APP, app_ctrl(WIN_INSTALLER, C_RESCAN), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
        y += ui.px(42);
        int32_t half = (m.w - ui.px(12)) / 2;
        option_card(ui, {m.x, y, half, ui.px(84)}, mode_ == Mode::ERASE, gfont::ICON_DISK, "Apagar o disco inteiro",
                    "Substitui todo o conteúdo do disco por uma instalação limpa do GiraOS Elite.", C_INST_ERASE);
        option_card(ui, {m.x + half + ui.px(12), y, half, ui.px(84)}, mode_ == Mode::ALONGSIDE, gfont::ICON_SPLIT, "Ao lado do Windows",
                    "Usa o espaço livre do disco e mantém o Windows e seus arquivos intactos.", C_INST_DUAL);
        y += ui.px(98);
        if (ndisks_ == 0) {
            Rect box{m.x, y, m.w, ui.px(84)};
            ui.card(box);
            g.icon(box.x + ui.px(16), box.y + ui.px(18), ui.px(20), gfont::ICON_WARN, t.orange);
            g.text(box.x + ui.px(46), box.y + ui.px(16), "Nenhum disco gravável detectado.", t.orange, ui.font(Type::body_bold), box.w - ui.px(56));
            g.text(box.x + ui.px(46), box.y + ui.px(42), "O dispositivo em uso nunca é exibido. Conecte um SSD, HD ou pendrive e clique em Redetectar.", t.text2, ui.font(Type::caption), box.w - ui.px(56));
            return;
        }
        // v2.6: grade de 2 colunas quando ha mais de um disco (antes so cabia 1 cartao acima do
        // painel do dual boot e o 2o disco — o SSD com Windows — sumia da lista).
        const int cols = ndisks_ > 1 ? 2 : 1;
        const int32_t cw = cols == 2 ? (m.w - ui.px(10)) / 2 : m.w;
        const int32_t reserve = mode_ == Mode::ALONGSIDE ? ui.px(150) : ui.px(80);
        int shown = 0;
        const int32_t y0 = y;
        for (int i = 0; i < ndisks_; ++i) {
            const int32_t cy = y0 + (i / cols) * ui.px(60);
            if (cy + ui.px(54) > m.bottom() - reserve && i > 0) break;
            ++shown;
            const auto& d = disks_[i];
            Rect card{m.x + (i % cols) * (cw + ui.px(10)), cy, cw, ui.px(54)};
            bool sel = (i == selected_);
            ui.hot(card, Hit::APP, app_ctrl(WIN_INSTALLER, C_DISK_BASE + i));
            g.fill_round(card, ui.px(10), sel ? t.accent_soft : t.card);
            g.stroke_round(card, ui.px(10), sel ? t.accent : t.border, sel ? 2.0f : 1.0f);
            g.icon(card.x + ui.px(14), card.y + ui.px(15), ui.px(24), gfont::ICON_DISK, sel ? t.accent : t.text2);
            char title[96];
            kstd::strcpy_safe(title, d.name, sizeof(title));
            kstd::strcat_safe(title, "  ·  ", sizeof(title));
            kstd::strcat_safe(title, d.model[0] ? d.model : "Disco", sizeof(title));
            g.text(card.x + ui.px(52), card.y + ui.px(8), title, t.text, ui.font(Type::body_bold), card.w - ui.px(100));
            char sub[128] = "";
            kstd::strcat_safe(sub, d.bus_name, sizeof(sub));
            kstd::strcat_safe(sub, "  ·  ", sizeof(sub));
            size_text(sub, sizeof(sub), d.total_mib);
            kstd::strcat_safe(sub, d.has_gpt ? "  ·  GPT" : "  ·  sem GPT", sizeof(sub));
            if (d.has_esp) kstd::strcat_safe(sub, " com EFI", sizeof(sub));
            if (d.existing_parts) { kstd::strcat_safe(sub, ", ", sizeof(sub)); kstd::cat_u64(sub, static_cast<uint64_t>(d.existing_parts), sizeof(sub)); kstd::strcat_safe(sub, " partições", sizeof(sub)); }
            if (d.removable) kstd::strcat_safe(sub, "  ·  removível", sizeof(sub));
            g.text(card.x + ui.px(52), card.y + ui.px(30), sub, t.text2, ui.font(Type::caption), card.w - ui.px(100));
            if (sel) g.icon(card.right() - ui.px(32), card.y + ui.px(17), ui.px(20), gfont::ICON_CHECK, t.accent);
        }
        y = y0 + ((shown + cols - 1) / cols) * ui.px(60);
        if (shown < ndisks_) {
            char more[48] = "+"; kstd::cat_u64(more, static_cast<uint64_t>(ndisks_ - shown), sizeof(more)); kstd::strcat_safe(more, " disco(s) — use as setas", sizeof(more));
            g.text(m.right() - ui.px(200), y - ui.px(4), more, t.text3, ui.font(Type::caption), ui.px(200));
        }
        y += ui.px(4);
        disk_bar(ui, {m.x, y, m.w, ui.px(30)});
        y += ui.px(40);
        if (mode_ == Mode::ALONGSIDE) {
            if (!dual_fresh_) analyze_dual();
            Rect info{m.x, y, m.w, m.bottom() - y};
            if (info.h < ui.px(40)) return;
            ui.card(info);
            int32_t iy = info.y + ui.px(10);
            char espd[64] = "";
            size_text(espd, sizeof(espd), dual_.esp_free >> 20); kstd::strcat_safe(espd, " livres", sizeof(espd));
            char gapd[64] = "";
            size_text(gapd, sizeof(gapd), dual_.gap.sectors / 2048); kstd::strcat_safe(gapd, " livres (mínimo 2 GiB)", sizeof(gapd));
            check_row(ui, info.x + ui.px(14), iy, info.w - ui.px(28), dual_.has_esp && dual_.esp_mounts, "Partição de inicialização", dual_.esp_mounts ? espd : "não encontrada");
            check_row(ui, info.x + ui.px(14), iy, info.w - ui.px(28), true, "Windows detectado", dual_.has_windows ? "Sim (será preservado)" : "Não (apenas o GiraOS aparecerá ao ligar)", !dual_.has_windows);
            check_row(ui, info.x + ui.px(14), iy, info.w - ui.px(28), dual_.enough_space(), "Espaço livre", gapd);
            if (!dual_.enough_space() && iy < info.bottom() - ui.px(16))
                g.text_wrapped({info.x + ui.px(14), iy, info.w - ui.px(28), info.bottom() - iy - ui.px(4)},
                               "No Windows, abra Gerenciamento de Disco, clique com o botão direito em C:, escolha Diminuir volume (ex.: 60 GB) e deixe o espaço livre. Desative a Inicialização rápida.",
                               t.orange, ui.font(Type::caption));
        }
    }

    void render_summary(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = m.y;
        g.text(m.x, y, "Revise antes de instalar", t.text, ui.font(Type::title_lg), m.w);
        y += ui.px(38);
        block::Device* dev = target_device();
        if (!dev) return;
        if (!precheck_fresh_) compute_precheck();
        // Cartoes-resumo em grade 2x2
        int nz = 0; const instacc::Zone* z = instacc::zones(nz);
        struct Tile { uint16_t icon; const char* k; char v[64]; };
        Tile tiles[4] = {{gfont::ICON_USER, "Conta", ""}, {gfont::ICON_GLOBE, "Região", ""}, {gfont::ICON_DISK, "Destino", ""}, {gfont::ICON_SPLIT, "Modo", ""}};
        kstd::strcpy_safe(tiles[0].v, f_[F_NAME].buf, 64); kstd::strcat_safe(tiles[0].v, " (", 64); kstd::strcat_safe(tiles[0].v, f_[F_USER].buf, 64); kstd::strcat_safe(tiles[0].v, f_[F_PW].len ? ", com senha)" : ", sem senha)", 64);
        kstd::strcpy_safe(tiles[1].v, z[zone_].city, 64); kstd::strcat_safe(tiles[1].v, opt_.kb_layout ? " · US" : " · ABNT2", 64);
        kstd::strcpy_safe(tiles[2].v, disks_[selected_].name, 64); kstd::strcat_safe(tiles[2].v, " · ", 64); size_text(tiles[2].v, 64, disks_[selected_].total_mib);
        kstd::strcpy_safe(tiles[3].v, mode_ == Mode::ALONGSIDE ? "Ao lado do Windows" : "Apagar o disco inteiro", 64);
        int32_t tw = (m.w - ui.px(12)) / 2;
        for (int i = 0; i < 4; ++i) {
            Rect r{m.x + (i & 1) * (tw + ui.px(12)), y + (i / 2) * ui.px(58), tw, ui.px(50)};
            ui.card(r);
            g.icon(r.x + ui.px(12), r.y + ui.px(15), ui.px(20), tiles[i].icon, t.accent);
            g.text(r.x + ui.px(42), r.y + ui.px(6), tiles[i].k, t.text3, ui.font(Type::caption), r.w - ui.px(50));
            g.text(r.x + ui.px(42), r.y + ui.px(24), tiles[i].v, t.text, ui.font(Type::body_med), r.w - ui.px(50));
        }
        y += ui.px(122);
        disk_bar(ui, {m.x, y, m.w, ui.px(28)});
        y += ui.px(38);
        // Pre-checagem real
        block::Device* bootd = block::manager().boot_device();
        const installer::BootImage& img = installer::boot_image();
        bool pe_ok = installer::is_valid_efi_native(static_cast<const uint8_t*>(img.data), img.size);
        uint64_t need = installer_v21::required_mib_for(img.size);
        char d1[64] = "", d2[96] = "", d3[96] = "";
        size_text(d1, sizeof(d1), disks_[selected_].total_mib);
        kstd::strcat_safe(d1, " no disco, ", sizeof(d1));
        kstd::cat_u64(d1, need, sizeof(d1));
        kstd::strcat_safe(d1, " MiB necessários", sizeof(d1));
        kstd::strcpy_safe(d2, installer::native_boot_file(), sizeof(d2));
        kstd::strcat_safe(d2, ", ", sizeof(d2));
        kstd::cat_u64(d2, img.size / 1024, sizeof(d2));
        kstd::strcat_safe(d2, " KiB", sizeof(d2));
        power::Snapshot ps = power::manager().snapshot();
        if (!ps.has_battery) kstd::strcpy_safe(d3, "Sem bateria: alimentação pela tomada", sizeof(d3));
        else {
            kstd::strcpy_safe(d3, ps.ac_online ? "Carregador conectado" : "Na bateria", sizeof(d3));
            if (ps.pct >= 0) { kstd::strcat_safe(d3, ", ", sizeof(d3)); kstd::cat_u64(d3, static_cast<uint64_t>(ps.pct), sizeof(d3)); kstd::strcat_safe(d3, "%", sizeof(d3)); }
        }
        check_row(ui, m.x, y, m.w, dev->active && !dev->read_only, "Disco gravável", dev->read_only ? "somente leitura" : "leitura e escrita");
        check_row(ui, m.x, y, m.w, dev != bootd, "Disco de destino seguro", dev == bootd ? "este é o dispositivo em uso" : "dispositivo em uso protegido");
        check_row(ui, m.x, y, m.w, disks_[selected_].total_mib >= need, "Espaço suficiente", d1);
        check_row(ui, m.x, y, m.w, pe_ok, "Imagem do sistema válida", d2);
        check_row(ui, m.x, y, m.w, !precheck_.error[0] || precheck_.ok || !kstd::contains(precheck_.error, "Bateria"), "Energia", d3, precheck_.battery_warning);
        if (!precheck_.ok) { g.text(m.x, y, precheck_.error, t.red, ui.font(Type::caption), m.w); y += ui.px(20); }
        y += ui.px(4);
        Rect r2{m.x, y, m.w, ui.px(28)};
        g.text(r2.x, r2.y + ui.px(5), "Verificar integridade dos arquivos após gravar", t.text, ui.font(Type::body), r2.w - ui.px(60));
        ui.toggle({r2.right() - ui.px(48), r2.y + ui.px(2), ui.px(44), ui.px(24)}, opt_.verify_sha256, Hit::APP, app_ctrl(WIN_INSTALLER, C_VERIFY_SHA), "Verificar integridade após gravar");
        y += ui.px(32);
        if (mode_ == Mode::ERASE) {
            Rect r1{m.x, y, m.w, ui.px(28)};
            g.text(r1.x, r1.y + ui.px(5), "Copiar arquivos iniciais para o novo sistema", t.text, ui.font(Type::body), r1.w - ui.px(60));
            ui.toggle({r1.right() - ui.px(48), r1.y + ui.px(2), ui.px(44), ui.px(24)}, opt_.copy_user_files, Hit::APP, app_ctrl(WIN_INSTALLER, C_COPY_USER), "Copiar arquivos iniciais");
            y += ui.px(34);
            Rect cf{m.x, y, m.w, ui.px(36)};
            ui.hot(cf, Hit::APP, app_ctrl(WIN_INSTALLER, C_CONFIRM));
            g.fill_round(cf, ui.px(8), with_alpha(t.red, confirm_erase_ ? 40 : 22));
            g.stroke_round(cf, ui.px(8), with_alpha(t.red, 160));
            Rect box{cf.x + ui.px(10), cf.y + ui.px(9), ui.px(18), ui.px(18)};
            g.fill_round(box, ui.px(4), confirm_erase_ ? t.red : t.window);
            g.stroke_round(box, ui.px(4), t.red);
            if (confirm_erase_) g.icon(box.x + ui.px(2), box.y + ui.px(2), ui.px(14), gfont::ICON_CHECK, Color{255, 255, 255, 255});
            char cm[128] = "Entendo que TODOS os dados de ";
            kstd::strcat_safe(cm, disks_[selected_].name, sizeof(cm));
            kstd::strcat_safe(cm, " serão apagados.", sizeof(cm));
            g.text(cf.x + ui.px(38), cf.y + ui.px(9), cm, t.text, ui.font(Type::body_med), cf.w - ui.px(46));
        } else {
            g.icon(m.x, y + ui.px(1), ui.px(16), gfont::ICON_SHIELD, t.green);
            g.text(m.x + ui.px(24), y, "Windows preservado: apenas o espaço livre será utilizado.", t.green, ui.font(Type::caption), m.w - ui.px(24));
        }
    }

    void render_progress(Ui& ui, Rect m) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        bool done = step_ == S_DONE;
        int32_t y = m.y;
        const char* title = !done ? "Instalando o GiraOS Elite…"
                          : outcome_.ok ? "Tudo pronto!"
                          : outcome_.cancelled ? "Instalação cancelada" : "A instalação falhou";
        Color tc = !done ? t.text : outcome_.ok ? t.green : outcome_.cancelled ? t.orange : t.red;
        g.text(m.x, y, title, tc, ui.font(Type::title_lg), m.w);
        y += ui.px(40);
        // Barra com brilho deslizante (shimmer) enquanto grava.
        Rect pb{m.x, y, m.w, ui.px(12)};
        g.fill_round(pb, ui.px(6), t.card);
        int32_t pct = done && outcome_.ok ? 100 : kstd::clamp_i32(progress_pct_, 0, 100);
        int32_t fw = (pb.w * pct) / 100;
        Color bc = done && !outcome_.ok ? (outcome_.cancelled ? t.orange : t.red) : (done ? t.green : t.accent);
        if (fw > 0) {
            g.fill_round({pb.x, pb.y, fw, pb.h}, ui.px(6), bc);
            if (!done) {
                int32_t sx = pb.x + static_cast<int32_t>((now_ms_ % 1600) * static_cast<uint64_t>(fw) / 1600);
                g.fill_round({sx, pb.y, kstd::min_i32(ui.px(40), pb.x + fw - sx), pb.h}, ui.px(6), Color{255, 255, 255, 70});
            }
        }
        y += ui.px(20);
        char pc[48] = "";
        kstd::cat_u64(pc, static_cast<uint64_t>(pct), sizeof(pc));
        kstd::strcat_safe(pc, "%", sizeof(pc));
        if (!done && pct > 5 && pct < 100) {
            uint64_t el = clock_ms() - started_ms_;
            uint64_t eta = el * static_cast<uint64_t>(100 - pct) / static_cast<uint64_t>(pct) / 1000;
            kstd::strcat_safe(pc, " · ~", sizeof(pc)); kstd::cat_u64(pc, eta + 1, sizeof(pc)); kstd::strcat_safe(pc, " s", sizeof(pc));
        }
        g.text(m.x, y, progress_msg_, t.text2, ui.font(Type::body), m.w - ui.px(130));
        g.text(m.right() - g.text_width(pc, ui.font(Type::body_bold)), y, pc, t.text, ui.font(Type::body_bold));
        y += ui.px(30);
        if (!done) {
            // Apresentacao de recursos
            static const struct { uint16_t icon; const char* title; const char* text; } SL[6] = {
                {gfont::ICON_WEATHER, "Clima com alertas oficiais", "Previsão detalhada em tempo real com alertas oficiais do INMET por município."},
                {gfont::ICON_MESSAGE, "Mensagens e telefone integrados", "Envie mensagens, sincronize sua agenda de contatos e faça chamadas direto do sistema."},
                {gfont::ICON_HOTSPOT, "Compartilhamento de internet", "Compartilhe sua conexão por USB, Bluetooth ou Wi-Fi com outros dispositivos."},
                {gfont::ICON_IMAGE, "Editor de fotos avançado", "Ajuste automático de contraste, balanço de branco natural e retoque inteligente."},
                {gfont::ICON_FILM, "Revela: vídeo com estabilização", "Detecção automática de cenas e estabilização suave do movimento da câmera."},
                {gfont::ICON_SHIELD, "Seguro por padrão", "Criptografia forte de senha, cofre protegido e restauração automática em caso de falha."},
            };
            Rect sl{m.x, y, m.w, ui.px(150)};
            g.fill_round_vgradient(sl, ui.px(14), with_alpha(t.accent, 55), with_alpha(t.accent, 12));
            g.icon(sl.x + ui.px(22), sl.y + ui.px(24), ui.px(40), SL[slide_].icon, t.accent);
            g.text(sl.x + ui.px(80), sl.y + ui.px(24), SL[slide_].title, t.text, ui.font(Type::subtitle), sl.w - ui.px(140));
            g.text_wrapped({sl.x + ui.px(80), sl.y + ui.px(56), sl.w - ui.px(140), ui.px(60)}, SL[slide_].text, t.text2, ui.font(Type::body));
            ui.icon_button({sl.right() - ui.px(74), sl.bottom() - ui.px(36), ui.px(28), ui.px(28)}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_INSTALLER, C_SLIDE_PREV));
            ui.icon_button({sl.right() - ui.px(40), sl.bottom() - ui.px(36), ui.px(28), ui.px(28)}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_INSTALLER, C_SLIDE_NEXT));
            for (int k = 0; k < 6; ++k)
                g.fill_circle(static_cast<float>(sl.x + ui.px(84) + k * ui.px(14)), static_cast<float>(sl.bottom() - ui.px(20)), static_cast<float>(ui.px(k == slide_ ? 4 : 3)), k == slide_ ? t.accent : with_alpha(t.text3, 90));
            y = sl.bottom() + ui.px(12);
            g.text(m.x, y, can_cancel() ? "Nada foi gravado ainda: é seguro cancelar." : "Gravando no disco: não desligue o computador.",
                   can_cancel() ? t.text3 : t.orange, ui.font(Type::caption), m.w);
            y += ui.px(24);
        }
        // Historico de etapas (ProgressTracker) ou registro detalhado
        ui.button({m.x, y, ui.px(170), ui.px(26)}, log_open_ ? "Ver etapas" : "Ver registro detalhado", Hit::APP, app_ctrl(WIN_INSTALLER, C_LOG), Ui::Btn::SECONDARY, gfont::ICON_LIST);
        y += ui.px(34);
        if (log_open_) {
            Rect lg{m.x, y, m.w, m.bottom() - y};
            if (lg.h > ui.px(30)) {
                g.fill_round(lg, ui.px(8), t.dark ? Color{12, 14, 18, 255} : Color{244, 246, 250, 255});
                int32_t ly = lg.y + ui.px(8);
                int first = nlog_;
                int cap = (lg.h - ui.px(12)) / ui.px(18);
                first = nlog_ > cap ? nlog_ - cap : 0;
                for (int i = first; i < nlog_; ++i) {
                    char ts[16] = "+";
                    kstd::cat_u64(ts, log_[i].ms, sizeof(ts)); kstd::strcat_safe(ts, " ms", sizeof(ts));
                    g.text(lg.x + ui.px(10), ly, ts, t.text3, ui.font(Type::caption), ui.px(70));
                    g.text(lg.x + ui.px(84), ly, log_[i].text, t.text, ui.font(Type::caption), lg.w - ui.px(94));
                    ly += ui.px(18);
                }
            }
            return;
        }
        if (!done) {
            for (int i = 0; i < tracker_.history_count() && y < m.bottom() - ui.px(20); ++i) {
                installer_v21::Stage s = tracker_.history(i);
                bool last = i == tracker_.history_count() - 1;
                bool bad = s == installer_v21::Stage::FAILED || s == installer_v21::Stage::CANCELLED;
                bool ok = !bad && !last;
                Color c = bad ? t.red : (ok ? t.green : t.accent);
                g.icon(m.x, y + ui.px(2), ui.px(14), bad ? gfont::ICON_CLOSE : (ok ? gfont::ICON_CHECK : gfont::ICON_CHEV_RIGHT), c);
                g.text(m.x + ui.px(24), y, installer_v21::stage_name(s), ok || bad ? t.text : t.accent, ui.font(Type::body), m.w - ui.px(24));
                y += ui.px(22);
            }
            return;
        }
        Rect sum{m.x, y, m.w, m.bottom() - y};
        if (sum.h > ui.px(40)) {
            ui.card(sum);
            int32_t ly = sum.y + ui.px(10);
            const char* p = summary_buf_;
            while (*p && ly < sum.bottom() - ui.px(18)) {
                char line[160]; size_t n = 0;
                while (*p && *p != '\n' && n < sizeof(line) - 1) line[n++] = *p++;
                line[n] = 0;
                if (*p == '\n') ++p;
                bool hex = kstd::contains(line, "SHA-256");
                g.text(sum.x + ui.px(14), ly, line, hex ? t.text2 : t.text, ui.font(hex ? Type::caption : Type::body), sum.w - ui.px(28));
                ly += ui.px(hex ? 20 : 22);
            }
        }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        init_once();
        if (!scanned_) refresh_disks();
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        pct_ = ui.px(100);
        body_ = b;
        g.fill_rect(b, t.window);
        int32_t side_w = ui.px(210);
        render_sidebar(ui, {b.x, b.y, side_w, b.h});

        // Transicao entre etapas: conteudo desliza 24 px e aparece (ease-out cubico, 260 ms).
        static uint8_t last_step = 255;
        static uint64_t step_t0 = 0;
        if (last_step != static_cast<uint8_t>(step_)) { last_step = static_cast<uint8_t>(step_); step_t0 = now_ms_; }
        float tt = static_cast<float>(now_ms_ - step_t0) / 260.0f;
        if (tt > 1) tt = 1;
        float e = 1 - (1 - tt) * (1 - tt) * (1 - tt);
        int32_t slide = static_cast<int32_t>((1 - e) * static_cast<float>(ui.px(24)));

        Rect main{side_w + b.x + ui.px(28) + slide, b.y + ui.px(22), b.w - side_w - ui.px(56), b.h - ui.px(96)};
        switch (step_) {
            case S_WELCOME:  render_welcome(ui, main); break;
            case S_REGION:   render_region(ui, main); break;
            case S_ACCOUNT:  render_account(ui, main); break;
            case S_DISK:     render_disk(ui, main); break;
            case S_SUMMARY:  render_summary(ui, main); break;
            default:         render_progress(ui, main); break;
        }

        // Rodape de navegacao
        Rect foot{b.x + side_w, b.bottom() - ui.px(58), b.w - side_w, ui.px(58)};
        g.fill_rect({foot.x, foot.y, foot.w, 1}, t.border);
        int32_t by = foot.y + ui.px(13);
        if (step_ > S_WELCOME && step_ <= S_SUMMARY) ui.button({foot.x + ui.px(24), by, ui.px(110), ui.px(32)}, "Voltar", Hit::APP, app_ctrl(WIN_INSTALLER, C_BACK), Ui::Btn::SECONDARY, gfont::ICON_CHEV_LEFT);
        if (step_ == S_DONE) ui.button({foot.x + ui.px(24), by, ui.px(110), ui.px(32)}, "Início", Hit::APP, app_ctrl(WIN_INSTALLER, C_BACK), Ui::Btn::SECONDARY);
        Rect right{foot.right() - ui.px(184) + static_cast<int32_t>(steal_dx_), by, ui.px(160), ui.px(32)};
        const char* why = nullptr;
        if (step_ < S_SUMMARY) {
            bool ok = step_valid(step_, &why);
            next_btn_ = right;
            next_btn_.x -= static_cast<int32_t>(steal_dx_);   // posicao de repouso (o ganso arrasta a partir dela)
            ui.button(right, "Continuar", Hit::APP, app_ctrl(WIN_INSTALLER, C_NEXT), Ui::Btn::PRIMARY, gfont::ICON_CHEV_RIGHT, ok);
            if (!ok && why) g.text(foot.x + ui.px(150), by + ui.px(8), why, t.orange, ui.font(Type::caption), right.x - foot.x - ui.px(160));
        } else if (step_ == S_SUMMARY) {
            next_btn_ = Rect{0, 0, 0, 0};
            bool ok = precheck_.ok && (mode_ == Mode::ALONGSIDE || confirm_erase_) && account_ok();
            ui.button({foot.right() - ui.px(184), by, ui.px(160), ui.px(32)}, "Instalar agora", Hit::APP, app_ctrl(WIN_INSTALLER, C_INSTALL_NOW),
                      mode_ == Mode::ERASE ? Ui::Btn::DANGER : Ui::Btn::PRIMARY, gfont::ICON_DOWNLOAD, ok);
        } else if (step_ == S_PROGRESS && can_cancel()) {
            ui.button({foot.right() - ui.px(184), by, ui.px(160), ui.px(32)}, "Cancelar", Hit::APP, app_ctrl(WIN_INSTALLER, C_CANCEL), Ui::Btn::SECONDARY);
        } else if (step_ == S_DONE && outcome_.ok) {
            ui.button({foot.right() - ui.px(184), by, ui.px(160), ui.px(32)}, "Reiniciar agora", Hit::APP, app_ctrl(WIN_INSTALLER, C_REBOOT), Ui::Btn::PRIMARY, gfont::ICON_POWER);
            g.text(foot.x + ui.px(150), by + ui.px(8), mode_ == Mode::ALONGSIDE ? "Ao ligar, escolha GiraOS ou Windows no menu." : "Remova o pendrive antes de reiniciar.", t.text2, ui.font(Type::caption), foot.w - ui.px(350));
        }
        if (step_ >= S_SUMMARY) next_btn_ = Rect{0, 0, 0, 0};

        // Ganso por cima de tudo (dentro da janela). Clique so quando nao esta gravando.
        if (goose_on_ && goose_.cfg.enabled) {
            Rect saved = g.clip();
            g.set_clip(b.intersect(saved));
            goose_.render(g, t, pct_, ui.font(Type::caption), ui.font(Type::body));
            if (!busy()) {
                int32_t s = ui.px(30);
                // v4.5 a11y: mascote flutuante por cima do layout (de proposito) — nomeado e fora da auditoria de sobreposicao
                ui.next_label = "Gaspar, o ganso"; ui.next_state = HSTATE_FLOATING;
                ui.hot({static_cast<int32_t>(goose_.x) - s, static_cast<int32_t>(goose_.y) - 2 * s, 2 * s, 2 * s}, Hit::APP, app_ctrl(WIN_INSTALLER, C_GOOSE));
                for (int i = 0; i < Companion::MAX_NOTES; ++i)
                    if (goose_.notes[i].on) {
                        ui.next_label = "Fechar bilhete do Gaspar"; ui.next_state = HSTATE_FLOATING;
                        ui.hot(goose_.note_close(i, pct_), Hit::APP, app_ctrl(WIN_INSTALLER, C_NOTE_CLOSE + i));
                    }
            }
            g.set_clip(saved);
        }
    }
};

// Nome mantido por compatibilidade com o desktop e os testes (v2.3/v2.4).
using InstallerAppV21 = InstallerApp;
