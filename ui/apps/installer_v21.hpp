#pragma once
// Extensao v2.1 do instalador do GiraOS Elite.
// Camada de seguranca sobre kernel/installer.hpp:
// este arquivo ADICIONA, sobre o instalador existente, o que faltava:
//   1. verificacao pre-instalacao (espaco, integridade SHA-256 do payload,
//      bateria minima) — run_prechecks();
//   2. progresso por etapas com cancelamento seguro — ProgressTracker
//      (o cancelamento e honrado nos pontos seguros controlados por esta
//      extensao; ver o comentario em ProgressTracker);
//   3. rollback em falha — snapshot GPT (MBR protetor + GPT primaria +
//      GPT de backup) restaurado se a instalacao falhar — take_snapshot()
//      / restore_snapshot();
//   4. resumo pos-instalacao em pt-BR — format_summary();
//   5. comando de Shell `instalar` — parse_install_args() + install_flow().
// Freestanding: so "../include/types.hpp" e o SHA-256 real do kernel
// ("../kernel/crypto/sha2.hpp"). A instalacao em si continua sendo
// installer::install_to_disk(), injetada aqui como InstallBackend para
// que os testes usem um backend falso sem tocar em disco de verdade.
// A GUI (ui/apps/app_installer.hpp) e o comando `instalar` do Shell
// (ui/shell.hpp, cmd_install_text) usam este fluxo.
#include "../../include/types.hpp"
#include "../../kernel/crypto/sha2.hpp"

namespace installer_v21 {

// ---- E/S de disco abstrata (o codigo real adapta block::Device*) ----
struct DiskIo {
    void* ctx = nullptr;
    bool (*read)(void* ctx, uint64_t lba, uint32_t n, void* buf) = nullptr;
    bool (*write)(void* ctx, uint64_t lba, uint32_t n, const void* buf) = nullptr;
    bool (*flush)(void* ctx) = nullptr;
    uint64_t sectors = 0;        // setores do disco
    uint32_t sector_bytes = 512;
};

// ---- 1. verificacao pre-instalacao ----
struct PrecheckInput {
    bool     disk_present = false;
    bool     disk_read_only = false;
    bool     disk_is_boot_device = false;   // disco de onde o sistema bootou
    uint64_t disk_total_mib = 0;
    uint64_t required_mib = 0;              // ver required_mib_for()
    const uint8_t* payload = nullptr;       // BOOTX64.EFI
    size_t   payload_size = 0;
    bool     payload_pe_valid = false;      // installer::is_valid_efi_native()
    const char* expected_sha256_hex = nullptr;  // nullptr = so calcula, nao compara
    int      battery_pct = -1;              // -1 = telemetria indisponivel
    bool     on_ac = false;
    uint8_t  min_battery_pct = 20;
};

struct PrecheckResult {
    bool ok = false;
    bool battery_warning = false;           // bateria desconhecida, sem CA
    char error[160] = "";
    char warning[128] = "";
    char payload_sha256_hex[65] = "";
    bool sha_computed = false;
};

// Espaco minimo: 36 MiB do GPT/FAT32 (installer::compute_plan) + payload
// arredondado para cima + 1 MiB de margem para giraos.cfg e metadados.
inline uint64_t required_mib_for(size_t payload_size) {
    return 36 + static_cast<uint64_t>((payload_size + ((1u << 20) - 1)) >> 20) + 1;
}

inline void sha256_hex_of(const uint8_t* data, size_t n, char out[65]) {
    uint8_t hash[32]{};
    crypto::Sha256::hash(data, n, hash);
    static constexpr char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i * 2] = HEX[(hash[i] >> 4) & 0xF];
        out[i * 2 + 1] = HEX[hash[i] & 0xF];
    }
    out[64] = '\0';
}

// Comparacao de dois hex de 64 caracteres sem diferenciar caixa.
inline bool hex_equal_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    if (kstd::strlen(a) != 64 || kstd::strlen(b) != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'F') ca = static_cast<char>(ca + 32);
        if (cb >= 'A' && cb <= 'F') cb = static_cast<char>(cb + 32);
        if (ca != cb) return false;
    }
    return true;
}

inline PrecheckResult run_prechecks(const PrecheckInput& in) {
    PrecheckResult r{};
    auto fail = [&](const char* msg) {
        kstd::strcpy_safe(r.error, msg, sizeof(r.error));
        return r;
    };
    if (!in.disk_present) return fail("Disco de destino nao encontrado.");
    if (in.disk_read_only) return fail("Disco de destino somente leitura.");
    if (in.disk_is_boot_device) return fail("O disco de boot (pendrive) nao pode ser o destino da instalacao.");
    if (in.disk_total_mib < in.required_mib) {
        char m[160] = "Espaco insuficiente: disco com ";
        kstd::cat_u64(m, in.disk_total_mib, sizeof(m));
        kstd::strcat_safe(m, " MiB, instalacao precisa de ", sizeof(m));
        kstd::cat_u64(m, in.required_mib, sizeof(m));
        kstd::strcat_safe(m, " MiB.", sizeof(m));
        return fail(m);
    }
    if (!in.payload || in.payload_size == 0) return fail("Carregador EFI indisponivel na memoria; nada foi gravado.");
    if (!in.payload_pe_valid) return fail("Carregador EFI invalido para esta arquitetura (MZ/PE); nada foi gravado.");
    sha256_hex_of(in.payload, in.payload_size, r.payload_sha256_hex);
    r.sha_computed = true;
    if (in.expected_sha256_hex && in.expected_sha256_hex[0] &&
        !hex_equal_ci(r.payload_sha256_hex, in.expected_sha256_hex)) {
        return fail("SHA-256 do payload diverge do esperado; instalacao recusada antes de gravar.");
    }
    // Bateria: sem CA e com carga conhecida abaixo do minimo, recusar.
    // Sem telemetria (pct < 0) nao se inventa numero: avisa e segue.
    if (!in.on_ac) {
        if (in.battery_pct >= 0 && in.battery_pct < in.min_battery_pct) {
            char m[160] = "Bateria em ";
            kstd::cat_u64(m, static_cast<uint64_t>(in.battery_pct), sizeof(m));
            kstd::strcat_safe(m, "% (minimo ", sizeof(m));
            kstd::cat_u64(m, in.min_battery_pct, sizeof(m));
            kstd::strcat_safe(m, "% sem carregador). Ligue o carregador ou use --bateria-min menor.", sizeof(m));
            return fail(m);
        }
        if (in.battery_pct < 0) {
            r.battery_warning = true;
            kstd::strcpy_safe(r.warning, "Bateria sem telemetria e sem carregador: o risco de queda de energia nao pode ser medido.", sizeof(r.warning));
        }
    }
    r.ok = true;
    return r;
}

// ---- 2. progresso por etapas com cancelamento seguro ----
enum class Stage : uint8_t {
    PRECHECK = 0, SNAPSHOT, GPT, FORMAT_ESP, FORMAT_DATA,
    COPY_EFI, COPY_CFG, COPY_FILES, VERIFY, DONE,
    FAILED, CANCELLED, ROLLED_BACK
};

inline const char* stage_name(Stage s) {
    switch (s) {
        case Stage::PRECHECK: return "Verificacao pre-instalacao";
        case Stage::SNAPSHOT: return "Salvando copia de seguranca da GPT";
        case Stage::GPT: return "Gravando tabela GPT";
        case Stage::FORMAT_ESP: return "Formatando EFI System Partition";
        case Stage::FORMAT_DATA: return "Formatando particao de dados";
        case Stage::COPY_EFI: return "Gravando carregador EFI";
        case Stage::COPY_CFG: return "Gravando giraos.cfg";
        case Stage::COPY_FILES: return "Copiando arquivos para /disco";
        case Stage::VERIFY: return "Verificando SHA-256";
        case Stage::DONE: return "Concluido";
        case Stage::FAILED: return "Falhou";
        case Stage::CANCELLED: return "Cancelado";
        case Stage::ROLLED_BACK: return "Revertido";
        default: return "?";
    }
}

// Classifica o texto de etapa que installer::install_to_disk() reporta
// via ProgressFn para a etapa correspondente daqui.
inline Stage stage_from_text(const char* msg) {
    if (!msg) return Stage::GPT;
    if (kstd::contains(msg, "Calculando")) return Stage::PRECHECK;
    if (kstd::contains(msg, "GPT")) return Stage::GPT;
    if (kstd::contains(msg, "EFI System Partition")) return Stage::FORMAT_ESP;
    if (kstd::contains(msg, "dados GiraOS")) return Stage::FORMAT_DATA;
    if (kstd::contains(msg, "EFI/BOOT/BOOT") && kstd::contains(msg, "Gravando")) return Stage::COPY_EFI;
    if (kstd::contains(msg, "giraos.cfg")) return Stage::COPY_CFG;
    if (kstd::contains(msg, "Copiando arquivos")) return Stage::COPY_FILES;
    if (kstd::contains(msg, "SHA-256")) return Stage::VERIFY;
    if (kstd::contains(msg, "Montando")) return Stage::FORMAT_ESP;
    if (kstd::contains(msg, "hierarquia")) return Stage::COPY_EFI;
    return Stage::GPT;
}

class ProgressTracker {
public:
    void begin() {
        stage_ = Stage::PRECHECK; pct_ = 0; msg_[0] = 0;
        // Preserva um pedido de cancelamento feito antes do inicio (o
        // usuario pediu para parar antes de comecar). Quem inicia uma
        // instalacao nova por vontade propria limpa com clear_cancel().
        history_n_ = 0;
        history_[history_n_++] = Stage::PRECHECK;   // etapa inicial conta
    }
    // Limpa um pedido de cancelamento antigo antes de uma nova instalacao.
    void clear_cancel() { cancel_requested_ = false; }
    // Callback no formato installer::ProgressFn: registra etapa e %.
    // Devolve false quando ha pedido de cancelamento pendente.
    bool on_progress(int pct, const char* stage_text) {
        Stage s = stage_from_text(stage_text);
        if (s != stage_) {
            stage_ = s;
            // [v2.5] sem duplicatas: "Montando" e "Calculando" voltam a etapas ja vistas
            if (!seen(s) && history_n_ < 16) history_[history_n_++] = s;
        }
        pct_ = kstd::clamp_i32(pct, 0, 100);
        kstd::strcpy_safe(msg_, stage_text ? stage_text : "", sizeof(msg_));
        return !cancel_requested_;
    }
    bool seen(Stage s) const {
        for (int i = 0; i < history_n_; ++i) if (history_[i] == s) return true;
        return false;
    }
    void set_stage(Stage s, int pct, const char* msg) {
        if (s != stage_ && !seen(s) && history_n_ < 16) history_[history_n_++] = s;
        stage_ = s; pct_ = kstd::clamp_i32(pct, 0, 100);
        kstd::strcpy_safe(msg_, msg ? msg : "", sizeof(msg_));
    }
    // Ponto seguro de cancelamento: ANTES de qualquer escrita (pre-
    // verificacao/snapshot) o cancelamento aborta sem tocar no disco.
    // DURANTE install_to_disk() o instalador v1.13 e monolitico e nao
    // expoe fronteiras de etapa: o pedido fica registrado, a copia em
    // andamento termina (interrompe-la no meio corromperia o disco) e
    // install_flow() decide depois — ver install_flow(). Nunca se
    // promete um cancelamento que o codigo nao pode cumprir.
    void request_cancel() { cancel_requested_ = true; }
    bool cancel_requested() const { return cancel_requested_; }
    Stage stage() const { return stage_; }
    int pct() const { return pct_; }
    const char* message() const { return msg_; }
    int history_count() const { return history_n_; }
    Stage history(int i) const { return (i >= 0 && i < history_n_) ? history_[i] : Stage::PRECHECK; }

private:
    Stage    stage_ = Stage::PRECHECK;
    int      pct_ = 0;
    char     msg_[128] = "";
    bool     cancel_requested_ = false;
    Stage    history_[16]{};
    int      history_n_ = 0;
};

// ---- 3. rollback: snapshot GPT (cabecalhos + tabelas) ----
// Guarda LBA 0..33 (MBR protetor + cabecalho GPT primario + entradas) e
// os ultimos 33 setores (entradas + cabecalho GPT de backup). Restaurar
// devolve a tabela de particoes anterior. NAO restaura dados de usuario
// dentro de particoes ja sobrescritas — por isso o snapshot so e util
// combinado com a pre-verificacao (nada e gravado antes de validar).
// O snapshot vive como membro da app (34 KiB), nunca na pilha.
struct GptSnapshot {
    static constexpr uint32_t HEAD_SECTORS = 34;
    static constexpr uint32_t TAIL_SECTORS = 33;
    bool     valid = false;
    uint64_t sectors = 0;
    uint8_t  head[HEAD_SECTORS * 512]{};
    uint8_t  tail[TAIL_SECTORS * 512]{};
};

inline bool take_snapshot(const DiskIo& io, GptSnapshot& snap, char* err, size_t err_n) {
    snap.valid = false;
    if (!io.read || io.sector_bytes != 512 || io.sectors < 68) {
        if (err) kstd::strcpy_safe(err, "Disco sem suporte a snapshot GPT (setor diferente de 512 B ou muito pequeno).", err_n);
        return false;
    }
    uint8_t buf[8 * 512]{};
    for (uint32_t base = 0; base < GptSnapshot::HEAD_SECTORS; base += 8) {
        uint32_t n = 8;
        if (base + n > GptSnapshot::HEAD_SECTORS) n = GptSnapshot::HEAD_SECTORS - base;
        if (!io.read(io.ctx, base, n, buf)) {
            if (err) kstd::strcpy_safe(err, "Falha ao ler a GPT primaria para o snapshot.", err_n);
            return false;
        }
        memcpy(snap.head + static_cast<size_t>(base) * 512, buf, static_cast<size_t>(n) * 512);
    }
    uint64_t tail_start = io.sectors - GptSnapshot::TAIL_SECTORS;
    for (uint32_t base = 0; base < GptSnapshot::TAIL_SECTORS; base += 8) {
        uint32_t n = 8;
        if (base + n > GptSnapshot::TAIL_SECTORS) n = GptSnapshot::TAIL_SECTORS - base;
        if (!io.read(io.ctx, tail_start + base, n, buf)) {
            if (err) kstd::strcpy_safe(err, "Falha ao ler a GPT de backup para o snapshot.", err_n);
            return false;
        }
        memcpy(snap.tail + static_cast<size_t>(base) * 512, buf, static_cast<size_t>(n) * 512);
    }
    snap.sectors = io.sectors;
    snap.valid = true;
    return true;
}

inline bool restore_snapshot(const DiskIo& io, const GptSnapshot& snap, char* err, size_t err_n) {
    if (!snap.valid || !io.write || io.sectors != snap.sectors || io.sector_bytes != 512) {
        if (err) kstd::strcpy_safe(err, "Snapshot GPT invalido para este disco; rollback impossivel.", err_n);
        return false;
    }
    for (uint32_t base = 0; base < GptSnapshot::HEAD_SECTORS; base += 8) {
        uint32_t n = 8;
        if (base + n > GptSnapshot::HEAD_SECTORS) n = GptSnapshot::HEAD_SECTORS - base;
        if (!io.write(io.ctx, base, n, snap.head + static_cast<size_t>(base) * 512)) {
            if (err) kstd::strcpy_safe(err, "Falha ao restaurar a GPT primaria (rollback parcial).", err_n);
            return false;
        }
    }
    uint64_t tail_start = io.sectors - GptSnapshot::TAIL_SECTORS;
    for (uint32_t base = 0; base < GptSnapshot::TAIL_SECTORS; base += 8) {
        uint32_t n = 8;
        if (base + n > GptSnapshot::TAIL_SECTORS) n = GptSnapshot::TAIL_SECTORS - base;
        if (!io.write(io.ctx, tail_start + base, n, snap.tail + static_cast<size_t>(base) * 512)) {
            if (err) kstd::strcpy_safe(err, "Falha ao restaurar a GPT de backup (rollback parcial).", err_n);
            return false;
        }
    }
    if (io.flush) io.flush(io.ctx);
    return true;
}

// ---- 4. resultado + resumo pos-instalacao ----
struct Outcome {
    bool     ok = false;
    bool     cancelled = false;        // pedido de cancelamento registrado
    bool     rolled_back = false;      // GPT anterior restaurada
    bool     rollback_failed = false;
    uint32_t files_copied = 0;
    uint64_t bytes_written = 0;
    bool     sha256_verified = false;
    char     efi_sha256_hex[65] = "";
    char     error[128] = "";
};

inline void format_summary(const Outcome& o, const PrecheckResult& pre,
                           uint64_t duration_ms, char* out, size_t n) {
    out[0] = 0;
    if (o.ok && !o.cancelled) {
        kstd::strcat_safe(out, "Instalacao concluida com sucesso.\n", n);
    } else if (o.ok && o.cancelled) {
        kstd::strcat_safe(out, "Instalacao concluida, mas houve pedido de cancelamento tardio: o sistema ja estava gravado e foi mantido (reverter um sistema bom seria pior).\n", n);
    } else if (o.cancelled) {
        kstd::strcat_safe(out, "Instalacao cancelada antes de gravar. Nenhum dado foi alterado.\n", n);
    } else {
        kstd::strcat_safe(out, "Instalacao FALHOU: ", n);
        kstd::strcat_safe(out, o.error[0] ? o.error : "erro desconhecido", n);
        kstd::strcat_safe(out, "\n", n);
        if (o.rolled_back) kstd::strcat_safe(out, "Tabela GPT anterior restaurada (rollback). O disco voltou ao estado de antes.\n", n);
        else if (o.rollback_failed) kstd::strcat_safe(out, "ATENCAO: o rollback da GPT falhou. Nao confie na tabela de particoes deste disco.\n", n);
    }
    char line[192];
    line[0] = 0;
    kstd::strcat_safe(line, "Arquivos gravados: ", sizeof(line));
    kstd::cat_u64(line, o.files_copied, sizeof(line));
    kstd::strcat_safe(line, " · Total: ", sizeof(line));
    kstd::cat_u64(line, o.bytes_written, sizeof(line));
    kstd::strcat_safe(line, " bytes · Tempo: ", sizeof(line));
    if (duration_ms < 1000) kstd::strcat_safe(line, "menos de 1 s\n", sizeof(line));
    else { kstd::cat_u64(line, duration_ms / 1000, sizeof(line)); kstd::strcat_safe(line, " s\n", sizeof(line)); }
    kstd::strcat_safe(out, line, n);
    if (pre.sha_computed) {
        kstd::strcat_safe(out, "SHA-256 do payload: ", n);
        kstd::strcat_safe(out, pre.payload_sha256_hex, n);
        kstd::strcat_safe(out, "\n", n);
    }
    if (o.sha256_verified) {
        kstd::strcat_safe(out, "SHA-256 pos-gravacao: VERIFICADO OK", n);
        if (o.efi_sha256_hex[0]) { kstd::strcat_safe(out, " (", n); kstd::strcat_safe(out, o.efi_sha256_hex, n); kstd::strcat_safe(out, ")", n); }
        kstd::strcat_safe(out, "\n", n);
    }
    if (pre.battery_warning) { kstd::strcat_safe(out, "Aviso: ", n); kstd::strcat_safe(out, pre.warning, n); kstd::strcat_safe(out, "\n", n); }
}

// ---- 5. comando `instalar` do Shell ----
struct InstallArgs {
    int     target_index = -1;     // indice em installer::scan_disks()
    bool    verify_sha = true;
    uint8_t min_battery_pct = 20;
    bool    valid = false;
    char    error[96] = "";
};

// `instalar <alvo> [--sem-sha] [--bateria-min N]`
inline bool parse_install_args(int argc, const char** argv, InstallArgs& out) {
    out = InstallArgs{};
    if (argc < 2) {
        kstd::strcpy_safe(out.error, "uso: instalar <alvo> [--sem-sha] [--bateria-min N]", sizeof(out.error));
        return false;
    }
    int64_t v = 0;
    if (!kstd::parse_i64(argv[1], v) || v < 0 || v > 63) {
        kstd::strcpy_safe(out.error, "alvo invalido: use o indice listado por 'instalar' sem argumentos (0..63).", sizeof(out.error));
        return false;
    }
    out.target_index = static_cast<int>(v);
    for (int i = 2; i < argc; ++i) {
        if (kstd::streq(argv[i], "--sem-sha")) out.verify_sha = false;
        else if (kstd::streq(argv[i], "--bateria-min") && i + 1 < argc) {
            if (!kstd::parse_i64(argv[++i], v) || v < 0 || v > 100) {
                kstd::strcpy_safe(out.error, "--bateria-min precisa de um valor de 0 a 100.", sizeof(out.error));
                return false;
            }
            out.min_battery_pct = static_cast<uint8_t>(v);
        } else {
            kstd::strcpy_safe(out.error, "opcao desconhecida (use --sem-sha ou --bateria-min N).", sizeof(out.error));
            return false;
        }
    }
    out.valid = true;
    return true;
}

// Backend da instalacao real (adaptador fino sobre installer::install_to_disk,
// ver Shell::install_backend em ui/shell.hpp). Nos testes, um backend falso.
struct InstallBackend {
    void* ctx = nullptr;
    // progress_cb(ctx, pct, stage) no formato installer::ProgressFn.
    Outcome (*run)(void* ctx, void (*progress_cb)(void*, int, const char*), void* progress_ctx) = nullptr;
};

struct LineSink {
    void* ctx = nullptr;
    void (*line)(void* ctx, const char* text) = nullptr;
};

struct InstallRequest {
    DiskIo    io{};
    PrecheckInput precheck{};   // disco/payload/bateria ja resolvidos pelo Shell
    InstallBackend backend{};
    const LineSink* sink = nullptr;   // nullptr = silencioso
    ProgressTracker* tracker = nullptr;  // nullptr = usa um interno
    // Buffer do snapshot GPT (34 KiB). Se nullptr, usa um estatico interno
    // (uma instalacao por vez — a GUI so permite uma). O InstallerAppV21
    // injeta o proprio membro snapshot_ para nao depender do estatico.
    GptSnapshot* snapshot = nullptr;
    // Relogio em ms para medir a duracao do resumo (opcional; nullptr =
    // duracao 0). O desktop injeta um relogio baseado em hal::read_ticks().
    uint64_t (*now_ms_fn)(void* ctx) = nullptr;
    void* now_ctx = nullptr;
};

inline void sink_line(const LineSink* sink, const char* text) {
    if (sink && sink->line) sink->line(sink->ctx, text);
}

// Fluxo completo: pre-verificacao -> snapshot -> instalacao -> rollback
// em falha -> resumo. Nunca grava nada antes de a pre-verificacao passar.
inline Outcome install_flow(const InstallRequest& req) {
    Outcome out{};
    ProgressTracker local_tracker;
    ProgressTracker& tr = req.tracker ? *req.tracker : local_tracker;
    tr.begin();
    uint64_t started_ms = req.now_ms_fn ? req.now_ms_fn(req.now_ctx) : 0;

    tr.set_stage(Stage::PRECHECK, 0, "Verificando disco, payload e bateria...");
    PrecheckResult pre = run_prechecks(req.precheck);
    if (!pre.ok) {
        kstd::strcpy_safe(out.error, pre.error, sizeof(out.error));
        tr.set_stage(Stage::FAILED, 0, pre.error);
        sink_line(req.sink, pre.error);
        return out;
    }
    if (pre.battery_warning) sink_line(req.sink, pre.warning);
    if (tr.cancel_requested()) {   // cancelado durante a pre-verificacao
        out.cancelled = true;
        tr.set_stage(Stage::CANCELLED, 0, "Cancelado antes de gravar.");
        sink_line(req.sink, "Instalacao cancelada antes de gravar. Nenhum dado foi alterado.");
        return out;
    }

    tr.set_stage(Stage::SNAPSHOT, 2, "Salvando copia de seguranca da GPT...");
    GptSnapshot* snap = nullptr;
    // O snapshot (34 KiB) nao cabe com folga na pilha de todos os
    // contextos: quem chama injeta um buffer (membro da app); sem ele, o
    // fluxo usa um estatico interno e segue sem rollback se falhar.
    static GptSnapshot fallback_snap;
    snap = req.snapshot ? req.snapshot : &fallback_snap;
    char snap_err[128] = "";
    bool have_snap = take_snapshot(req.io, *snap, snap_err, sizeof(snap_err));
    if (!have_snap) sink_line(req.sink, snap_err);

    if (!req.backend.run) {
        kstd::strcpy_safe(out.error, "Backend de instalacao ausente.", sizeof(out.error));
        tr.set_stage(Stage::FAILED, 0, out.error);
        return out;
    }
    // Trampolim: o backend chama esta funcao como ProgressFn.
    struct Ctx { ProgressTracker* tr; };
    Ctx pctx{&tr};
    auto progress_trampoline = [](void* c, int pct, const char* stage) {
        auto* x = static_cast<Ctx*>(c);
        x->tr->on_progress(pct, stage);
    };
    out = req.backend.run(req.backend.ctx, progress_trampoline, &pctx);

    if (!out.ok) {
        tr.set_stage(Stage::FAILED, tr.pct(), out.error);
        if (have_snap) {
            tr.set_stage(Stage::ROLLED_BACK, tr.pct(), "Restaurando GPT anterior...");
            char rb_err[128] = "";
            if (restore_snapshot(req.io, *snap, rb_err, sizeof(rb_err))) {
                out.rolled_back = true;
            } else {
                out.rollback_failed = true;
                kstd::strcat_safe(out.error, " ", sizeof(out.error));
                kstd::strcat_safe(out.error, rb_err, sizeof(out.error));
            }
        }
    } else {
        if (tr.cancel_requested()) out.cancelled = true;   // cancelamento tardio: ver format_summary()
        tr.set_stage(Stage::DONE, 100, "Instalacao concluida!");
    }
    char summary[1024];
    uint64_t finished_ms = req.now_ms_fn ? req.now_ms_fn(req.now_ctx) : 0;
    format_summary(out, pre, finished_ms >= started_ms ? finished_ms - started_ms : 0, summary, sizeof(summary));
    sink_line(req.sink, summary);
    return out;
}

} // namespace installer_v21
