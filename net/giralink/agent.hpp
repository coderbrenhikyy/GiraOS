#pragma once
// GiraLink L1 — GiraAgent como servico do kernel (passos 1, 5, 6, 11).
//
// DIVERGENCIA REGISTRADA (decisao do coordenador, analise L1-ANALISE.md 2):
// o agente roda como servico do kernel, mesmo padrao do GiraShell
// (kernel/sched.hpp:182-187), e NAO como ELF Ring 3. O dispatcher de
// syscalls so tem WRITE/EXIT/YIELD/CLOCK_MS (kernel/process.hpp:342-389),
// WRITE trunca em 256 bytes e create_from_elf64 so e chamado por testes —
// um ELF Ring 3 nao conseguiria abrir socket, falar TLS/HTTP, ler/escrever
// a FAT nem ler o framebuffer. O Ring 3 fica para a L2, com a ABI unificada
// da Fase 2. Isso diverge da promessa "nunca no kernel" do PLUG-AND-PLAY.md;
// o que a L1 promete de verdade: sem listen, sem shell, whitelist fechada,
// tudo assinado, kill switch. Protocolo, whitelist, HMAC e sealed box sao
// identicos — so muda onde o codigo roda.
//
// O agente e dirigido por step() (uma bomba por tick, 250 ms), nunca
// bloqueia: o transporte e assincrono (MailboxTransport::poll). Tick base
// 250 ms; poll de jobs 3 s ativo / 10 s ocioso; backoff 1/2/4/8/16/32/60 s.
// In-flight = 1; timeout de job 30 s APLICADO pelo agente (H2: expiracao
// auditada como job_timeout; upload de resultado em timeout ainda marca o
// job e, se for agent.off, desliga localmente — F22).
// file.patch e RECUSADO com error/op_denied (sem A/B, sem patch ao vivo).
// Correcoes L1 (2026-12-08, L1-CORRECOES.md): PUT com sha (F1), sessao
// verificada no dispatcher + cancelamento em voo (F2), job malformado com
// resultado bad_job (F3), seq com janela e sem avanco em recusa (F4),
// log.read sem OOB (F5), listagem por git/trees (F6), Date: ligado ao
// relogio via AgentClock::refine_epoch (F7), sessao NAO restaurada apos
// reboot (F9, especificacao).
#include "../../include/types.hpp"
#include "../../kernel/heap.hpp"
#include "../../kernel/json.hpp"
#include "audit.hpp"
#include "identity.hpp"
#include "json_min.hpp"
#include "mailbox_client.hpp"
#include "screenshot.hpp"
#include "sealed.hpp"
#include "sig.hpp"
#include "status.hpp"

namespace giralink {

// ---------------------------------------------------------------- interfaces
// Relogio: now_ms() = epoch em ms (para expiracao de sessao/codigo e para o
// TLS, que exige now != 0). uptime_ms() = ms desde o boot (para ping/status).
struct AgentClock {
protected:
    // Borrowed interface: Agent never owns/deletes this backend. A protected
    // non-virtual destructor prevents delete-through-base and avoids emitting
    // a freestanding deleting-destructor dependency on global operator delete.
    ~AgentClock() = default;
public:
    virtual uint64_t now_ms() const = 0;
    virtual uint64_t uptime_ms() const = 0;
    // F7: refinamento do relogio a partir do Date: da ultima resposta TLS
    // validada (epoch ms). A implementacao de producao so anda para frente
    // e so como refinamento do RTC — nunca como unica fonte e nunca para
    // tras. O padrao nao faz nada (testes que nao modelam relogio).
    virtual void refine_epoch(int64_t /*date_epoch_ms*/) {}
};

// Rede vista pelo agente (em producao: net::Stack).
struct AgentNet {
protected:
    ~AgentNet() = default; // borrowed backend; ownership stays with the caller
public:
    virtual bool link_up() const = 0;   // Ethernet ou ancoragem USB
    virtual bool has_ip() const = 0;    // DHCP ok
    virtual void ip_str(char* out, size_t cap) const = 0;
    virtual const char* net_name() const = 0;  // "ethernet" | "usb-tethering" | "none"
    virtual uint32_t procs() const = 0;
};

// Persistencia (em producao: FAT32, fora do slot de boot).
struct AgentStore {
protected:
    ~AgentStore() = default; // borrowed backend; ownership stays with the caller
public:
    virtual bool read(const char* path, void* buf, size_t cap, size_t& len) = 0;
    virtual bool write(const char* path, const void* data, size_t len) = 0;
    virtual bool append(const char* path, const void* data, size_t len) = 0;
    virtual bool exists(const char* path) = 0;
    // Apaga um arquivo (kill switch inverso). Sem ele, o flag /gira/link_off
    // sobreviveria ao religar e o proximo boot desligaria o agente de novo.
    virtual bool remove(const char* path) = 0;
    // Renomeia um arquivo (mesmo volume). O padrao nao suporta.
    virtual bool rename(const char* /*from*/, const char* /*to*/) { return false; }
    // Escrita atomica (F13): grava em temporario e renomeia por cima do
    // destino, para um torn write nao deixar o arquivo rasgado. O padrao
    // e o write() direto (sem atomicidade); a producao sobrescreve com
    // temp+rename+backup (ver kernel/main.cpp GlStore).
    virtual bool write_atomic(const char* path, const void* data, size_t len) {
        return write(path, data, len);
    }
};

// Fonte de pixels (em producao: backbuffer do compositor / framebuffer GOP).
struct AgentShot {
protected:
    ~AgentShot() = default; // borrowed backend; ownership stays with the caller
public:
    virtual bool pixels(const uint32_t*& px, int32_t& w, int32_t& h) = 0;
};

// ---------------------------------------------------------------- constantes
inline constexpr const char* IDENTITY_PATH = "/gira/identity.bin";
inline constexpr const char* PAT_PATH = "/gira/pat.sealed";
inline constexpr const char* IDS_PATH = "/gira/processed_ids.txt";
inline constexpr const char* AUDIT_PATH = "/gira/logs/gira-link-audit.log";
inline constexpr const char* LINK_OFF_FLAG = "/gira/link_off";
inline constexpr const char* DEVICE_ID_PATH = "/gira/device_id.txt";
inline constexpr const char* MAILBOX_REPO_PATH = "/gira/mailbox_repo.txt";
inline constexpr const char* GIRALINK_VERSION = "gira-link/1.0";
inline constexpr uint64_t POLL_ACTIVE_MS = 3000;
inline constexpr uint64_t POLL_IDLE_MS = 10000;
inline constexpr uint64_t ACTIVITY_WINDOW_MS = 5ULL * 60 * 1000;
inline constexpr uint64_t HEARTBEAT_MS = 60 * 1000;
inline constexpr uint64_t JOB_TIMEOUT_MS = 30 * 1000;
inline constexpr uint64_t MIN_EPOCH_MS = 1577836800000ULL;  // 2020-01-01 (R3)
// F4: janela de seq aceita para download. O operador atribui seq +1 por
// job, entao 1024 e folga enorme; um seq fora da janela (ex. 999999 com
// last_seq_=2) nunca e baixado — nao envenena last_seq_.
inline constexpr uint32_t SEQ_WINDOW = 1024;
// F10: idempotencia por id (antes 64). Um job re-entregue com id dentro da
// janela nao re-executa; alem de 256 ids o mais antigo sai (documentado —
// a garantia de mailbox.md §2 e "dentro da janela", nao infinita).
inline constexpr size_t IDS_MAX = 256;
// F19: rotacao do log de auditoria — ~4096 linhas x ~120 B ~= 500 KiB.
inline constexpr uint64_t AUDIT_ROTATE_LINES = 4096;
// F11: lockout de pareamento — 5 tentativas ruins seguidas travam o
// pareamento por 60 s (com auditoria).
inline constexpr int PAIR_BAD_MAX = 5;
inline constexpr uint64_t PAIR_LOCKOUT_MS = 60 * 1000;
// F8: DENIED nao e terminal — apos 10 min o agente recarrega o PAT selado
// (um PAT novo instalado localmente recupera o acesso) e tenta de novo.
inline constexpr uint64_t DENIED_RETRY_MS = 10ULL * 60 * 1000;

// PAT selado em disco (AAD = device_id). PAT fine-grained tem ~93 bytes,
// maior que o SealedKeyBlob (64 B) — por isso o formato proprio aqui.
struct PatDisk {
    uint8_t nonce[12]{};
    uint8_t ct[128]{};
    uint8_t tag[16]{};
    uint16_t len = 0;
};

inline bool pat_seal(const uint8_t vault[32], const char* device_id, EntropyFill fill,
                     const char* pat, PatDisk& out) {
    size_t n = kstd::strlen(pat);
    if (!vault || !device_id || !fill || !pat || n == 0 || n > sizeof(out.ct)) return false;
    out = PatDisk{};
    if (!fill(out.nonce, sizeof(out.nonce))) return false;
    uint8_t tmp[128 + 16]{};
    if (!crypto::AesGcm::seal(vault, 32, out.nonce,
                              reinterpret_cast<const uint8_t*>(device_id), kstd::strlen(device_id),
                              reinterpret_cast<const uint8_t*>(pat), n, tmp)) return false;
    memcpy(out.ct, tmp, n);
    memcpy(out.tag, tmp + n, 16);
    out.len = static_cast<uint16_t>(n);
    crypto::wipe(tmp, sizeof(tmp));
    return true;
}

inline bool pat_unseal(const uint8_t vault[32], const char* device_id,
                       const PatDisk& in, char* pat_out, size_t cap) {
    if (!vault || !device_id || !in.len || in.len >= cap) return false;
    uint8_t tmp[128 + 16]{};
    memcpy(tmp, in.ct, in.len);
    memcpy(tmp + in.len, in.tag, 16);
    bool ok = crypto::AesGcm::open(vault, 32, in.nonce,
                                   reinterpret_cast<const uint8_t*>(device_id), kstd::strlen(device_id),
                                   tmp, static_cast<size_t>(in.len) + 16,
                                   reinterpret_cast<uint8_t*>(pat_out));
    crypto::wipe(tmp, sizeof(tmp));
    if (!ok) return false;
    pat_out[in.len] = 0;
    return true;
}

// ---------------------------------------------------------------- helpers
namespace detail {
// Busca de substring (o kstd nao tem strstr). Retorna ponteiro ou nullptr.
inline const char* find_sub(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return nullptr;
    size_t nl = kstd::strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nl && p[i] == needle[i]) ++i;
        if (i == nl) return p;
    }
    return nullptr;
}
inline bool contains(const char* hay, const char* needle) { return find_sub(hay, needle) != nullptr; }
// Extrai o objeto JSON cru de `"key":{...}` (span com chaves balanceadas,
// respeitando strings/escapes). O operador emite args em canonico, entao o
// span cru == canonico — e sobre ele que o sha256 e conferido.
inline bool extract_object_raw(const char* text, const char* key, char* out, size_t cap) {
    char pat[64];
    pat[0] = '"';
    size_t kl = kstd::strlen(key);
    if (kl + 2 > sizeof(pat)) return false;
    for (size_t i = 0; i < kl; ++i) pat[1 + i] = key[i];
    pat[1 + kl] = '"';
    pat[2 + kl] = 0;
    const char* p = text;
    while ((p = find_sub(p, pat)) != nullptr) {
        p += 2 + kl;
        while (*p == ' ' || *p == '\t' || *p == ':') ++p;
        if (*p != '{') continue;
        const char* start = p;
        int depth = 0;
        bool in_str = false, esc = false;
        for (; *p; ++p) {
            char c = *p;
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
                continue;
            }
            if (c == '"') in_str = true;
            else if (c == '{') ++depth;
            else if (c == '}') {
                if (--depth == 0) {
                    size_t n = static_cast<size_t>(p - start) + 1;
                    if (n + 1 > cap) return false;
                    memcpy(out, start, n);
                    out[n] = 0;
                    return true;
                }
            }
        }
        return false;
    }
    return false;
}

// "000001-job-1a2b3c4d.json" -> seq=1, id="job-1a2b3c4d".
inline bool parse_job_name(const char* name, uint32_t& seq, char* id_out, size_t id_cap) {
    if (!name) return false;
    uint32_t s = 0;
    int i = 0;
    while (name[i] >= '0' && name[i] <= '9' && i < 6) { s = s * 10 + static_cast<uint32_t>(name[i] - '0'); ++i; }
    if (i != 6 || name[i] != '-') return false;
    const char* id = name + i + 1;
    size_t nl = kstd::strlen(id);
    if (nl < 5 || !contains(id, ".json")) return false;
    // id = ate ".json"
    size_t il = 0;
    while (id[il] && !(id[il] == '.' && kstd::streq(id + il, ".json"))) ++il;
    if (il + 1 > id_cap) return false;
    for (size_t k = 0; k < il; ++k) id_out[k] = id[k];
    id_out[il] = 0;
    seq = s;
    return true;
}

// Backoff exponencial 1/2/4/8/16/32/60 s (autostart_spec.md 3). Zera a cada sucesso.
inline uint64_t backoff_delay_s(int fails) {
    static constexpr uint64_t T[7] = {1, 2, 4, 8, 16, 32, 60};
    if (fails < 0) fails = 0;
    if (fails > 6) fails = 6;
    return T[fails];
}
} // namespace detail

// ---------------------------------------------------------------- agente
class Agent {
public:
    Agent(AgentClock* clock, AgentNet* net, AgentStore* store,
          MailboxTransport* transport, AgentShot* shot, EntropyFill fill,
          const char* device_id)
        : clock_(clock), net_(net), store_(store), shot_(shot), fill_(fill),
          mailbox_(transport, device_id), audit_{nullptr, nullptr, 0} {
        kstd::strcpy_safe(device_id_, device_id ? device_id : "", sizeof(device_id_));
        status_.device_id[0] = 0;
        kstd::strcpy_safe(status_.device_id, device_id_, sizeof(status_.device_id));
    }

    // Carrega a identidade (ou gera + salva) e o PAT selado. Sem rede aqui.
    // Retorna false so se nao conseguir gerar nem carregar identidade.
    bool init() {
        audit_.ctx = this;
        audit_.append = &Agent::audit_append_thunk;
        load_device_id_override();
        load_repo_config();
        if (!load_identity()) {
            if (!identity_generate(fill_, device_id_, id_)) return false;
            if (!save_identity()) return false;
        }
        load_processed_ids();
        load_pat();
        if (store_ && store_->exists(LINK_OFF_FLAG)) enabled_ = false;
        status_.enabled = enabled_;
        sync_status_session();
        set_state(id_.has_session ? LinkState::PAIRED : LinkState::UNPAIRED);
        return true;
    }
    // H3: a pilula le status_.session_expires_ms — copiar da identidade
    // em todo ponto que muda a sessao (pareamento, init, expiracao, kill).
    void sync_status_session() {
        status_.session_expires_ms = id_.has_session ? id_.session_expires_ms : 0;
    }
    bool repo_configured() const { return repo_ok_; }

    void step() {
        uint64_t now = clock_->now_ms();
        if (!enabled_) { set_state(LinkState::OFF); return; }
        if (now < next_tick_ms_) return;
        next_tick_ms_ = now + 250;
        // R3: sem relogio valido, o TLS recusa tudo — nao tenta em loop.
        if (now < MIN_EPOCH_MS) {
            set_state(LinkState::BACKOFF);
            status_.backoff_wait_s = 60;
            next_tick_ms_ = now + 5000;
            return;
        }
        // Sem repo configurado (o instalador grava /gira/mailbox_repo.txt
        // com "owner/repo"): nao tenta rede nenhuma.
        if (!repo_ok_) {
            set_state(LinkState::BACKOFF);
            status_.backoff_wait_s = 60;
            next_tick_ms_ = now + 5000;
            return;
        }
        // Sessao expirada -> apaga a chave e volta ao pareamento.
        if (id_.has_session && now >= id_.session_expires_ms) {
            cancel_pending();  // F2: nada em voo sobrevive a expiracao
            identity_clear_session(id_);
            save_identity();
            sync_status_session();
            audit_write(now, "device->operator", "event", "", "session_expired", -1);
            set_state(LinkState::SESSION_EXPIRED);
            new_code(now);
            set_state(LinkState::UNPAIRED);
        }
        // F7: Date: da ultima resposta TLS validada refina o relogio (so
        // para frente, so como refinamento — ver GlClock::refine_epoch).
        // Sem RTC valido e sem Date: valido, o agente fica em BACKOFF (R3,
        // fail-closed documentado: RTC errado sem rede = sem GiraLink).
        {
            int64_t d = mailbox_.last_date_epoch();
            if (d > 0) clock_->refine_epoch(d * 1000);
        }
        // F22: agent.off e efetivo localmente mesmo sem o upload do
        // resultado — 5 s depois de pedido, desliga com ou sem resultado.
        if (kill_after_upload_ && kill_local_at_ms_ && now >= kill_local_at_ms_) {
            kill_after_upload_ = false;
            kill_switch();
            return;
        }
        // H2: timeout de job de 30 s, de verdade.
        if (pend_ != Pend::NONE && job_started_ms_ &&
            (pend_ == Pend::DOWNLOAD_JOB || pend_ == Pend::UPLOAD_RESULT ||
             pend_ == Pend::UPLOAD_CHUNK || pend_ == Pend::UPLOAD_MANIFEST) &&
            now - job_started_ms_ > JOB_TIMEOUT_MS) {
            handle_job_timeout(now);
            return;
        }
        // Rede, por camada (autostart_spec.md 3: backoff por camada).
        if (!net_->link_up()) { note_fail(now, LinkState::NO_NET); return; }
        if (!net_->has_ip()) { note_fail(now, LinkState::NO_DHCP); return; }
        // Operacao pendente em andamento: uma bomba e volta.
        if (pend_ != Pend::NONE) {
            if (now - pend_started_ms_ > 40000) {  // guarda: transporte travado
                // Sem cancelar, o transporte ficava busy_ para sempre e
                // nenhuma operacao seguinte comecava (achado pelo teste de
                // correcoes H2: um salto de relogio com uma lista em voo
                // travava o agente). Cancela o transporte e o cliente.
                cancel_pending();
                note_fail(now, LinkState::BACKOFF);
                return;
            }
            drive_pending(now);
            return;
        }
        switch (state_) {
            case LinkState::UNPAIRED:
            case LinkState::SESSION_EXPIRED:
                do_unpaired(now);
                break;
            case LinkState::PAIRED:
            case LinkState::POLLING:
                do_poll(now);
                break;
            case LinkState::NO_NET:
            case LinkState::NO_DHCP:
            case LinkState::BACKOFF:
                // Estado de falha e transitorio: com rede de volta, retoma
                // o fluxo (pareamento sem sessao, poll com sessao). Sem
                // isto o agente ficava preso no estado de falha para sempre
                // (achado pelo teste do passo 1: apos NO_DHCP, link+IP nao
                // publicava mais device.json).
                if (id_.has_session) do_poll(now);
                else do_unpaired(now);
                break;
            case LinkState::DENIED:
                // F8: DENIED nao e terminal. Apos DENIED_RETRY_MS o agente
                // recarrega o PAT selado (rotação instalada localmente pelo
                // instalador recupera o acesso sem reboot) e tenta de novo.
                // Sem PAT novo, volta a DENIED — nunca adivinha token.
                if (denied_retry_ms_ && now >= denied_retry_ms_) {
                    denied_retry_ms_ = 0;
                    load_pat();
                    audit_write(now, "device->operator", "event", "", "denied_retry", -1);
                    set_state(id_.has_session ? LinkState::PAIRED : LinkState::UNPAIRED);
                }
                return;
            default:
                break;
        }
        maybe_heartbeat(now);
    }

    // Kill switch (tela ou op agent.off): encerra o agente, apaga a
    // session_key da memoria e grava o flag para o proximo boot. Religar so
    // por toque na tela — nunca por comando remoto.
    void kill_switch() {
        cancel_pending();  // F2: download em voo nao completa apos o kill
        identity_clear_session(id_);
        save_identity();
        sync_status_session();
        status_.screenshot_in_progress = false;
        if (mailbox_.transport()) mailbox_.transport()->wipe_pat();  // F17
        has_pat_ = false;
        kill_after_upload_ = false;
        kill_local_at_ms_ = 0;
        enabled_ = false;
        status_.enabled = false;
        if (store_) {
            const char off[] = "1";
            store_->write(LINK_OFF_FLAG, off, 1);
        }
        set_state(LinkState::OFF);
    }
    // F2: descarta a operacao pendente e cancela o transporte.
    void cancel_pending() {
        if (pend_ == Pend::NONE) return;
        mailbox_.cancel_active();
        pend_ = Pend::NONE;
        job_started_ms_ = 0;  // H2: nada em voo, sem relogio velho
    }
    // H2: timeout de job. Download em timeout: o job NAO foi executado —
    // nao marca nada e tenta de novo no proximo poll. Upload em timeout: o
    // resultado ja foi gerado — marca como processado (com avanco de seq
    // so se a assinatura tinha sido validada) e, se for agent.off, desliga.
    void handle_job_timeout(uint64_t now) {
        bool was_upload = (pend_ == Pend::UPLOAD_RESULT || pend_ == Pend::UPLOAD_CHUNK ||
                           pend_ == Pend::UPLOAD_MANIFEST);
        cancel_pending();
        audit_write(now, "device->operator", "job", cur_job_id_, "job_timeout", 0);
        job_started_ms_ = 0;
        if (was_upload) {
            if (cur_job_id_[0]) {
                if (cur_job_advance_seq_) mark_processed(cur_job_id_, cur_job_seq_);
                else mark_seen_only(cur_job_id_, cur_job_seq_);
            }
            ++status_.jobs_done;
            note_success(now);
            if (kill_after_upload_) {
                kill_after_upload_ = false;
                kill_switch();
            }
        } else {
            note_fail(now, LinkState::BACKOFF);
        }
    }

    void set_enabled(bool on) {
        enabled_ = on;
        status_.enabled = on;
        if (on) {
            // Religar apaga o flag: senao o proximo boot desligaria de novo.
            if (store_) store_->remove(LINK_OFF_FLAG);
            set_state(id_.has_session ? LinkState::PAIRED : LinkState::UNPAIRED);
            next_tick_ms_ = 0;
        } else set_state(LinkState::OFF);
    }
    bool enabled() const { return enabled_; }
    const AgentStatus& status() const { return status_; }
    const Identity& identity() const { return id_; }
    uint32_t last_seq() const { return last_seq_; }

    // Exposto para o teste do passo 6 (dispatcher puro, sem rede).
    // Monta o resultado de `job_raw` em `result_out` (kbuf). Retorna false
    // se o job deve ser ignorado sem resultado (device_id errado).
    bool process_job_for_test(const char* job_raw, size_t len, kbuf& result_out) {
        return process_job(job_raw, len, result_out);
    }
    bool is_processed_for_test(const char* id) const { return is_processed(id); }
    void mark_processed_for_test(const char* id, uint32_t seq) { mark_processed(id, seq); }

private:
    // ------------------------------------------------------------ estado
    enum class Pend : uint8_t {
        NONE = 0, PUBLISH_DEVICE, LIST_PAIR, DOWNLOAD_PAIR,
        LIST_JOBS, DOWNLOAD_JOB, UPLOAD_RESULT, UPLOAD_HEARTBEAT,
        UPLOAD_CHUNK, UPLOAD_MANIFEST, LIST_SHA,
    };
    // Alvo de uma busca de sha (F1): antes de um PUT em caminho que pode
    // existir, o agente lista o diretorio-pai e guarda o sha atual.
    enum class ShaTarget : uint8_t { NONE = 0, PUBLISH_DEVICE, HEARTBEAT, RESULT, CHUNK, MANIFEST };
    enum class ListMode : uint8_t { TREE = 0, CONTENTS = 1 };

    void set_state(LinkState s) {
        state_ = s;
        status_.state = s;
        if (s == LinkState::UNPAIRED) {
            status_.code_active = identity_code_valid(id_, clock_->now_ms());
            status_.pairing_code = id_.pairing_code;
        } else {
            status_.code_active = false;
        }
    }

    void note_fail(uint64_t now, LinkState s) {
        set_state(s);
        uint64_t d = detail::backoff_delay_s(fails_);
        status_.backoff_wait_s = d;
        next_tick_ms_ = now + d * 1000;
        ++fails_;
    }
    void note_success(uint64_t now) {
        fails_ = 0;
        status_.backoff_wait_s = 0;
        status_.last_sync_ms = now;
        last_activity_ms_ = now;
    }

    void new_code(uint64_t now) {
        if (identity_new_code(fill_, now, id_)) {
            status_.pairing_code = id_.pairing_code;
            status_.code_active = true;
        }
    }

    // ------------------------------------------------------------ persistencia
    // device_id: o padrao do construtor (ex. "gira-5558-01") vale ate o
    // instalador gravar /gira/device_id.txt com outro id ([a-z0-9-], <= 32).
    void load_device_id_override() {
        if (!store_) return;
        char buf[64];
        size_t len = 0;
        if (!store_->read(DEVICE_ID_PATH, buf, sizeof(buf) - 1, len)) return;
        buf[len] = 0;
        size_t n = 0;
        while (buf[n] && buf[n] != '\n' && buf[n] != '\r') ++n;
        buf[n] = 0;
        if (n == 0 || n > 32) return;
        for (size_t i = 0; i < n; ++i) {
            char c = buf[i];
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return;
        }
        kstd::strcpy_safe(device_id_, buf, sizeof(device_id_));
        mailbox_.set_device_id(device_id_);
        kstd::strcpy_safe(status_.device_id, device_id_, sizeof(status_.device_id));
    }
    // Repo da caixa de correio: /gira/mailbox_repo.txt com "owner/repo".
    // O nome do repo privado nao existe em nenhuma especificacao — nao e
    // inventado aqui; o instalador o grava. Sem ele, sem rede (BACKOFF).
    void load_repo_config() {
        repo_ok_ = false;
        if (!store_) return;
        char buf[128];
        size_t len = 0;
        if (!store_->read(MAILBOX_REPO_PATH, buf, sizeof(buf) - 1, len)) return;
        buf[len] = 0;
        size_t n = 0;
        while (buf[n] && buf[n] != '\n' && buf[n] != '\r') ++n;
        buf[n] = 0;
        char* slash = nullptr;
        for (size_t i = 0; i < n; ++i) if (buf[i] == '/') { slash = buf + i; break; }
        if (!slash || slash == buf || slash[1] == 0) return;
        *slash = 0;
        if (mailbox_.transport()) mailbox_.transport()->set_repo(buf, slash + 1);
        repo_ok_ = true;
    }
    bool load_identity() {
        if (!store_) return false;
        IdentityDisk disk{};
        size_t len = 0;
        if (store_->read(IDENTITY_PATH, &disk, sizeof(disk), len) && len == sizeof(disk))
            return identity_load(disk, id_);
        // F13: se o arquivo principal estiver rasgado (torn write), tenta
        // o backup deixado pela escrita atomica antes de gerar identidade
        // nova (que invalidaria pubkey, sessao e PAT selado).
        char bak[64];
        bak[0] = 0;
        kstd::strcpy_safe(bak, IDENTITY_PATH, sizeof(bak));
        kstd::strcat_safe(bak, ".bak", sizeof(bak));
        len = 0;
        if (store_->read(bak, &disk, sizeof(disk), len) && len == sizeof(disk))
            return identity_load(disk, id_);
        return false;
    }
    bool save_identity() {
        if (!store_) return false;
        IdentityDisk disk{};
        if (!identity_save(id_, fill_, disk)) return false;
        // F13: escrita atomica (temp+rename+backup) em vez de reescrever o
        // arquivo inteiro por cima.
        return store_->write_atomic(IDENTITY_PATH, &disk, sizeof(disk));
    }
    void load_processed_ids() {
        n_ids_ = 0;
        last_seq_ = 0;
        if (!store_) return;
        char buf[8192];
        size_t len = 0;
        if (!store_->read(IDS_PATH, buf, sizeof(buf) - 1, len)) return;
        buf[len] = 0;
        // Linhas "<seq> <id> [adv]". `adv` (0/1, opcional — arquivos
        // antigos nao tem) diz se a entrada avancou last_seq_ (F4: recusa
        // por bad_signature/bad_checksum registra o id SEM avancar o seq).
        const char* p = buf;
        while (*p && n_ids_ < IDS_MAX) {
            uint32_t s = 0;
            while (*p >= '0' && *p <= '9') { s = s * 10 + static_cast<uint32_t>(*p - '0'); ++p; }
            if (*p != ' ') break;
            ++p;
            char id[16];
            size_t il = 0;
            while (*p && *p != '\n' && *p != ' ' && il + 1 < sizeof(id)) id[il++] = *p++;
            id[il] = 0;
            bool adv = true;
            if (*p == ' ') {
                ++p;
                adv = (*p != '0');
                while (*p && *p != '\n') ++p;
            }
            if (*p == '\n') ++p;
            if (!id[0]) break;
            if (adv && s > last_seq_) last_seq_ = s;
            kstd::strcpy_safe(ids_[n_ids_], id, sizeof(ids_[n_ids_]));
            seqs_[n_ids_] = s;
            adv_[n_ids_] = adv;
            ++n_ids_;
        }
    }
    void save_processed_ids() {
        if (!store_) return;
        char buf[8192];
        buf[0] = 0;
        for (size_t i = 0; i < n_ids_; ++i) {
            kstd::cat_u64(buf, seqs_[i], sizeof(buf));
            kstd::strcat_safe(buf, " ", sizeof(buf));
            kstd::strcat_safe(buf, ids_[i], sizeof(buf));
            kstd::strcat_safe(buf, adv_[i] ? " 1\n" : " 0\n", sizeof(buf));
        }
        store_->write(IDS_PATH, buf, kstd::strlen(buf));
    }
    bool is_processed(const char* id) const {
        for (size_t i = 0; i < n_ids_; ++i) if (kstd::streq(ids_[i], id)) return true;
        return false;
    }
    // F4: `advance=true` (padrao) avanca last_seq_; recusas de
    // assinatura/checksum registram o id SEM avancar o seq, para um job
    // envenenado nao bloquear os jobs legitimos seguintes.
    void mark_processed(const char* id, uint32_t seq, bool advance = true) {
        if (!id || !id[0]) return;
        if (is_processed(id)) return;
        if (n_ids_ == IDS_MAX) {  // FIFO: descarta o mais antigo (F10: 256)
            for (size_t i = 1; i < IDS_MAX; ++i) {
                kstd::strcpy_safe(ids_[i - 1], ids_[i], sizeof(ids_[i - 1]));
                seqs_[i - 1] = seqs_[i];
                adv_[i - 1] = adv_[i];
            }
            --n_ids_;
        }
        kstd::strcpy_safe(ids_[n_ids_], id, sizeof(ids_[n_ids_]));
        seqs_[n_ids_] = seq;
        adv_[n_ids_] = advance;
        ++n_ids_;
        if (advance && seq > last_seq_) last_seq_ = seq;
        save_processed_ids();
    }
    // Registra o id como visto sem avancar last_seq_ (F3/F4).
    void mark_seen_only(const char* id, uint32_t seq) { mark_processed(id, seq, false); }
    void load_pat() {
        if (!store_) return;
        PatDisk disk{};
        size_t len = 0;
        if (!store_->read(PAT_PATH, &disk, sizeof(disk), len)) return;
        if (len != sizeof(disk) || !disk.len) return;
        uint8_t vault[32]{};
        vault_key_from(id_.device_key, vault);
        char pat[128];
        if (pat_unseal(vault, id_.device_id, disk, pat, sizeof(pat))) {
            if (mailbox_.transport()) mailbox_.transport()->set_pat(pat, kstd::strlen(pat));
            has_pat_ = true;
        } else {
            // F17: o PAT selado nao abre (device_id trocado pelo instalador
            // ou arquivo corrompido) — antes era silencio e depois 401 ->
            // DENIED sem diagnostico. Sem o PAT, nada de rede autenticada.
            has_pat_ = false;
            audit_write(clock_->now_ms(), "device->operator", "event", "", "pat_unseal_failed", 0);
        }
        crypto::wipe(vault, sizeof(vault));
        crypto::wipe(pat, sizeof(pat));
    }

    static bool audit_append_thunk(void* ctx, const char* data, size_t n) {
        auto* self = static_cast<Agent*>(ctx);
        if (!self || !self->store_) return false;
        return self->store_->append(AUDIT_PATH, data, n);
    }
    void audit_write(uint64_t now_ms, const char* dir, const char* type,
                     const char* job_id, const char* op, int ok) {
        // F19: rotacao do log de auditoria. Sem teto, um job malformado em
        // loop (F3) enchia a FAT e o log >= 512 KiB armava o OOB de F5.
        // Ao atingir o teto, o arquivo e truncado (write com 0 bytes) e
        // uma linha marcadora abre o novo segmento — o historico antigo se
        // perde, mas o arquivo nunca cresce sem limite.
        if (audit_.lines >= AUDIT_ROTATE_LINES && store_) {
            store_->write(AUDIT_PATH, "", 0);
            audit_.lines = 0;
            audit_.write(now_ms, dir, device_id_, "event", "", "audit_rotated", -1);
        }
        audit_.write(now_ms, dir, device_id_, type, job_id, op, ok);
    }

    // ------------------------------------------------------------ pareamento
    void do_unpaired(uint64_t now) {
        if (!identity_code_valid(id_, now)) new_code(now);
        set_state(LinkState::UNPAIRED);
        if (!device_json_done_) {
            if (!start_publish_device(now)) return;
            return;
        }
        if (now < next_poll_ms_) return;
        next_poll_ms_ = now + POLL_ACTIVE_MS;
        list_mode_ = ListMode::TREE;
        list_fallback_tried_ = false;
        if (!mailbox_.begin_list_tree("pair", pair_etag_)) return;
        pend_ = Pend::LIST_PAIR;
        pend_started_ms_ = now;
    }

    // F1: busca o sha atual de `name` em `parent_rel` ("" = diretorio do
    // dispositivo) antes de um PUT de update. O resultado chega em
    // on_list_sha_done, que despacha para `target`.
    bool fetch_sha(const char* parent_rel, const char* name, ShaTarget target, uint64_t now) {
        sha_target_ = target;
        sha_parent_[0] = 0;
        kstd::strcpy_safe(sha_parent_, parent_rel ? parent_rel : "", sizeof(sha_parent_));
        sha_name_[0] = 0;
        kstd::strcpy_safe(sha_name_, name ? name : "", sizeof(sha_name_));
        sha_value_[0] = 0;
        if (!mailbox_.begin_list(parent_rel, "")) { sha_target_ = ShaTarget::NONE; return false; }
        pend_ = Pend::LIST_SHA;
        pend_started_ms_ = now;
        return true;
    }
    void on_list_sha_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        ShaTarget target = sha_target_;
        sha_target_ = ShaTarget::NONE;
        if (r != OpResult::OK) {
            // Sem sha nao ha update: falha com backoff. Jobs em retry
            // voltam a ser baixados no proximo poll (nao marcados).
            note_fail(now, LinkState::BACKOFF);
            return;
        }
        sha_value_[0] = 0;
        for (size_t i = 0; i < list_count_; ++i) {
            if (kstd::streq(list_names_[i], sha_name_)) {
                kstd::strcpy_safe(sha_value_, list_shas_[i], sizeof(sha_value_));
                break;
            }
        }
        // Arquivo inexistente -> sha vazio = criacao (201). Arquivo
        // existente sem sha na listagem -> nao tenta update as cegas.
        switch (target) {
            case ShaTarget::PUBLISH_DEVICE:
                kstd::strcpy_safe(device_sha_, sha_value_, sizeof(device_sha_));
                device_sha_fetched_ = true;
                start_publish_device(now);
                break;
            case ShaTarget::HEARTBEAT:
                kstd::strcpy_safe(heartbeat_sha_, sha_value_, sizeof(heartbeat_sha_));
                heartbeat_sha_ready_ = true;
                do_heartbeat_upload(now);
                break;
            case ShaTarget::RESULT:
                kstd::strcpy_safe(result_sha_, sha_value_, sizeof(result_sha_));
                sha_retry_done_ = true;
                upload_result(now);
                break;
            case ShaTarget::CHUNK:
                kstd::strcpy_safe(chunk_sha_, sha_value_, sizeof(chunk_sha_));
                sha_retry_done_ = true;
                upload_next_chunk(now);
                break;
            case ShaTarget::MANIFEST:
                kstd::strcpy_safe(manifest_sha_, sha_value_, sizeof(manifest_sha_));
                sha_retry_done_ = true;
                upload_manifest(now);
                break;
            default:
                break;
        }
    }

    bool start_publish_device(uint64_t now) {
        char pub_b64[48];
        b64_encode(id_.pub, 32, pub_b64, sizeof(pub_b64));
        char pub_j[64];
        json_str(pub_b64, pub_j, sizeof(pub_j));
        char dev_j[64], now_j[24], vs[64];
        json_str(device_id_, dev_j, sizeof(dev_j));
        json_num_u64(now, now_j, sizeof(now_j));
        json_str(GIRALINK_VERSION, vs, sizeof(vs));
        JsonPair p[4] = {
            {"created_ms", now_j}, {"device_id", dev_j}, {"pubkey_b64", pub_j}, {"v", vs},
        };
        char doc[512];
        if (!json_object(p, 4, doc, sizeof(doc))) return false;
        char content_b64[700];
        if (!b64_encode(reinterpret_cast<const uint8_t*>(doc), kstd::strlen(doc), content_b64, sizeof(content_b64))) return false;
        // F1: PUT sem sha num arquivo existente da 422 — o recurso
        // morria apos a primeira sessao. Busca o sha antes do PUT.
        if (!device_sha_fetched_) {
            fetch_sha("", "device.json", ShaTarget::PUBLISH_DEVICE, now);
            return false;
        }
        char put[1024];
        if (!MailboxClient::put_body("GiraLink: publica device.json", content_b64, device_sha_, put, sizeof(put))) return false;
        if (!mailbox_.begin_upload("device.json", put, kstd::strlen(put))) return false;
        pend_ = Pend::PUBLISH_DEVICE;
        pend_started_ms_ = now;
        return true;
    }

    void on_publish_device_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r == OpResult::OK) {
            device_json_done_ = true;
            note_success(now);
        } else if (mailbox_.last_status() == 422 && !sha_retry_done_) {
            // F1: sha desatualizado (o arquivo mudou fora do agente) —
            // busca o sha atual e tenta de novo, uma vez.
            sha_retry_done_ = true;
            device_sha_fetched_ = false;
            fetch_sha("", "device.json", ShaTarget::PUBLISH_DEVICE, now);
        } else {
            note_fail(now, LinkState::BACKOFF);
        }
    }

    void on_list_pair_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r == OpResult::NOT_MODIFIED) { note_success(now); return; }
        if (r != OpResult::OK) {
            if (mailbox_.last_status() == 401) {
                denied_retry_ms_ = now + DENIED_RETRY_MS;  // F8
                set_state(LinkState::DENIED);
                return;
            }
            note_fail(now, LinkState::BACKOFF);
            return;
        }
        note_success(now);
        // F11: lockout de pareamento — apos 5 recusas seguidas, ignora a
        // lista por 60 s (sem baixar nada) e audita.
        if (now < pair_lockout_until_ms_) return;
        // F11: flood — 16 nomes (o teto da lista) sem nenhum valido ainda
        // e suspeito; audita no maximo 1x/min, sem travar o pareamento.
        if (pair_count_ >= 16 && now - last_flood_audit_ms_ > 60000) {
            last_flood_audit_ms_ = now;
            audit_write(now, "operator->device", "event", "", "pair_flood_suspected", -1);
        }
        // Procura um pair novo (ordem alfabetica == cronologica: pair-<epoch>).
        for (size_t i = 0; i < pair_count_; ++i) {
            if (kstd::streq(pair_names_[i], last_pair_name_)) continue;
            bool tried = false;
            for (size_t k = 0; k < tried_pair_count_; ++k)
                if (kstd::streq(pair_names_[i], tried_pair_names_[k])) { tried = true; break; }
            if (tried) continue;
            // F11: o nome SO e marcado como visto DEPOIS do download
            // (on_download_pair_done). Uma falha de download nao descarta
            // o arquivo — ele e tentado de novo no proximo poll.
            kstd::strcpy_safe(cur_pair_name_, pair_names_[i], sizeof(cur_pair_name_));
            char rel[128];
            rel[0] = 0;
            kstd::strcpy_safe(rel, "pair/", sizeof(rel));
            kstd::strcat_safe(rel, pair_names_[i], sizeof(rel));
            if (mailbox_.begin_download(rel)) {
                pend_ = Pend::DOWNLOAD_PAIR;
                pend_started_ms_ = now;
            }
            return;  // um por vez
        }
    }
    void note_pair_tried(const char* name) {
        if (!name || !name[0]) return;
        kstd::strcpy_safe(last_pair_name_, name, sizeof(last_pair_name_));
        for (size_t k = 0; k < tried_pair_count_; ++k)
            if (kstd::streq(tried_pair_names_[k], name)) return;
        if (tried_pair_count_ == 8) {
            for (size_t k = 1; k < 8; ++k)
                kstd::strcpy_safe(tried_pair_names_[k - 1], tried_pair_names_[k], sizeof(tried_pair_names_[k - 1]));
            --tried_pair_count_;
        }
        kstd::strcpy_safe(tried_pair_names_[tried_pair_count_], name, sizeof(tried_pair_names_[tried_pair_count_]));
        ++tried_pair_count_;
    }
    void note_pair_bad(uint64_t now) {
        if (++pair_bad_count_ >= PAIR_BAD_MAX) {
            pair_bad_count_ = 0;
            pair_lockout_until_ms_ = now + PAIR_LOCKOUT_MS;
            audit_write(now, "operator->device", "event", "", "pair_lockout", 0);
        }
    }

    void on_download_pair_done(OpResult r, char* body, size_t len, uint64_t now) {
        pend_ = Pend::NONE;
        // F11: falha de download NAO marca o arquivo como visto — o
        // pareamento e tentado de novo no proximo poll com o mesmo arquivo.
        if (r != OpResult::OK) { note_fail(now, LinkState::BACKOFF); return; }
        // Download concluido (qualquer desfecho a partir daqui e definitivo
        // para este arquivo): marca como visto antes de avaliar o selo.
        note_pair_tried(cur_pair_name_);
        // {"v","device_id","operator_pubkey_b64","sealed_b64"}
        // `body` e download_.data (kbuf proprio); termina em NUL com folga.
        if (len >= download_.cap) return;
        body[len] = 0;
        json::Doc doc;
        if (!doc.parse(body, len)) return;
        int32_t sb = doc.path("sealed_b64");
        if (sb < 0) return;
        const char* sealed_b64 = doc.str(sb);
        uint8_t sealed[256];
        size_t sealed_len = b64_decode(sealed_b64, kstd::strlen(sealed_b64), sealed, sizeof(sealed));
        if (!sealed_len) return;
        uint8_t plain[64];
        size_t plain_len = 0;
        // F12 (documentado): `operator_pubkey_b64` NAO e lido nem validado —
        // o sealed box e anonimo e a unica autenticacao do pareamento e o
        // codigo de 6 digitos dentro do selo. O campo existe no arquivo
        // por compatibilidade com o driver do operador (que o preenche com
        // o eph_pub do proprio sealed box) e nao deve ser interpretado
        // como identidade do operador.
        if (!sealed_open(id_.priv, sealed, sealed_len,
                         reinterpret_cast<const uint8_t*>(device_id_), kstd::strlen(device_id_),
                         plain, sizeof(plain), plain_len)) {
            audit_write(now, "operator->device", "event", "", "pair_bad_seal", 0);
            note_pair_bad(now);
            return;  // selo invalido: ignora o arquivo (nao pareia)
        }
        if (plain_len != 36) return;  // session_key[32] || codigo u32 LE
        uint32_t code = static_cast<uint32_t>(plain[32]) | (static_cast<uint32_t>(plain[33]) << 8) |
                        (static_cast<uint32_t>(plain[34]) << 16) | (static_cast<uint32_t>(plain[35]) << 24);
        if (!identity_code_matches(id_, code, now)) {
            crypto::wipe(plain, sizeof(plain));
            audit_write(now, "operator->device", "event", "", "pair_bad_code", 0);
            note_pair_bad(now);
            return;  // codigo divergente: impostor ou codigo expirado
        }
        memcpy(id_.session_key, plain, 32);
        crypto::wipe(plain, sizeof(plain));
        id_.session_expires_ms = now + SESSION_TTL_MS;
        id_.has_session = true;
        id_.paired = true;
        id_.code_expires_ms = 0;  // codigo de uso unico: expirou
        save_identity();
        sync_status_session();  // H3
        pair_bad_count_ = 0;
        audit_write(now, "operator->device", "event", "", "paired", 1);
        note_success(now);
        set_state(LinkState::PAIRED);
    }

    // ------------------------------------------------------------ poll de jobs
    void do_poll(uint64_t now) {
        set_state(LinkState::POLLING);
        if (now < next_poll_ms_) return;
        uint64_t interval = (now - last_activity_ms_ < ACTIVITY_WINDOW_MS) ? POLL_ACTIVE_MS : POLL_IDLE_MS;
        next_poll_ms_ = now + interval;
        // F6: listagem por git/trees (compacta); se falhar, o drive_pending
        // cai para a listagem contents.
        list_mode_ = ListMode::TREE;
        list_fallback_tried_ = false;
        if (!mailbox_.begin_list_tree("jobs", jobs_etag_)) return;
        pend_ = Pend::LIST_JOBS;
        pend_started_ms_ = now;
    }

    void on_list_jobs_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r == OpResult::NOT_MODIFIED) { note_success(now); return; }
        if (r != OpResult::OK) {
            if (mailbox_.last_status() == 401) {
                denied_retry_ms_ = now + DENIED_RETRY_MS;  // F8
                set_state(LinkState::DENIED);
                return;
            }
            if (mailbox_.last_status() == 429 && mailbox_.last_retry_after_s() > 0) {
                next_poll_ms_ = now + static_cast<uint64_t>(mailbox_.last_retry_after_s()) * 1000;
            }
            note_fail(now, LinkState::BACKOFF);
            return;
        }
        note_success(now);
        // Ordem crescente de seq; ignora seq <= last_processed_seq.
        for (size_t i = 0; i < jobs_count_; ++i) {
            uint32_t seq = 0;
            char jid[16];
            if (!detail::parse_job_name(jobs_names_[i], seq, jid, sizeof(jid))) {
                // Nome fora do formato (ex. id > 15 chars: os buffers de id
                // tem 16 B, o mesmo limite do gerador de ids do mailbox.py):
                // registra na auditoria em vez de ignorar em silencio
                // (achado pelo teste de integracao do passo 11: um id de
                // 16 chars fazia o job ser pulado para sempre, sem rastro).
                audit_write(now, "operator->device", "job", jobs_names_[i], "job_name_bad", -1);
                continue;
            }
            if (seq <= last_seq_) continue;
            // F4: seq fora da janela nunca e baixado — um arquivo com seq
            // 999999 nao envenena last_seq_ nem trava a fila.
            if (seq > last_seq_ + SEQ_WINDOW) {
                audit_write(now, "operator->device", "job", jid, "seq_out_of_window", -1);
                continue;
            }
            if (is_processed(jid)) continue;
            char rel[128];
            rel[0] = 0;
            kstd::strcpy_safe(rel, "jobs/", sizeof(rel));
            kstd::strcat_safe(rel, jobs_names_[i], sizeof(rel));
            if (mailbox_.begin_download(rel)) {
                pend_ = Pend::DOWNLOAD_JOB;
                pend_started_ms_ = now;
                // H2 (corrigido): o timeout de 30 s mede o job inteiro, do
                // inicio do download ao upload do resultado. Antes ele so
                // era setado no fim do download e nunca limpo no sucesso —
                // um download iniciado > 30 s apos o job anterior sofria
                // timeout espurio com job_started_ms_ velho.
                job_started_ms_ = now;
                cur_job_seq_ = seq;
                // F3: o id do arquivo e conhecido ANTES do parse — o
                // resultado bad_job e a auditoria usam o id certo (F23).
                kstd::strcpy_safe(cur_job_id_, jid, sizeof(cur_job_id_));
                kstd::strcpy_safe(cur_job_name_, jobs_names_[i], sizeof(cur_job_name_));
            }
            return;  // in-flight = 1
        }
    }

    void on_download_job_done(OpResult r, const char* body, size_t len, uint64_t now) {
        pend_ = Pend::NONE;
        if (r != OpResult::OK) { note_fail(now, LinkState::BACKOFF); return; }
        if (!process_job(body, len, result_)) {
            // F2/F3: sem sessao valida, device_id errado ou falha interna —
            // nao executa nada e nao ha resultado para postar. Marca o job
            // como visto PELO SEQ DO ARQUIVO (sem avancar last_seq_) para
            // nao baixar de novo a cada poll, com o id certo na auditoria.
            if (cur_job_id_[0]) mark_seen_only(cur_job_id_, cur_job_seq_);
            audit_write(now, "operator->device", "job", cur_job_id_, last_refusal_, -1);
            job_started_ms_ = 0;  // H2: job encerrado (recusa), sem relogio velho
            return;
        }
        if (shot_staged_) {  // screenshot rgb565: sobe chunks antes do resultado
            start_chunk_upload(now);
            return;
        }
        result_sha_[0] = 0;
        sha_retry_done_ = false;
        upload_result(now);
    }

    // "000001-job-xxx.json" -> "000001-job-xxx.result.json".
    void result_file_name(char* out, size_t cap) const {
        out[0] = 0;
        size_t nl = kstd::strlen(cur_job_name_);
        if (nl < 5) return;
        for (size_t i = 0; i < nl - 5; ++i) {
            if (i + 1 >= cap) return;
            out[i] = cur_job_name_[i];
        }
        out[nl - 5] = 0;
        kstd::strcat_safe(out, ".result.json", cap);
    }
    void upload_result(uint64_t now) {
        char rel[128];
        rel[0] = 0;
        kstd::strcpy_safe(rel, "results/", sizeof(rel));
        char fname[64];
        result_file_name(fname, sizeof(fname));
        kstd::strcat_safe(rel, fname, sizeof(rel));
        // Conteudo do resultado em base64 (API contents).
        if (!result_b64_.reserve(result_.size / 3 * 4 + 8)) return;
        char* b64 = result_b64_.data;
        if (!b64_encode(reinterpret_cast<const uint8_t*>(result_.data), result_.size, b64, result_b64_.cap)) return;
        // PUT body grande nao cabe em 1 KiB se o resultado for grande: usa kbuf.
        // F1: re-upload (resposta perdida, retry) inclui o sha do arquivo.
        put_.clear();
        put_.append("{\"content\":\"");
        put_.append(b64, kstd::strlen(b64));
        put_.append("\",\"message\":\"GiraLink: resultado ");
        put_.append(cur_job_id_, kstd::strlen(cur_job_id_));
        if (result_sha_[0]) {
            put_.append("\",\"sha\":\"");
            put_.append(result_sha_, kstd::strlen(result_sha_));
            put_.append("\"");
        }
        put_.append("\"}");
        if (!mailbox_.begin_upload(rel, put_.data, put_.size)) return;
        pend_ = Pend::UPLOAD_RESULT;
        pend_started_ms_ = now;
    }

    void on_upload_result_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r == OpResult::OK) {
            // F4: so avanca last_seq_ se a assinatura tinha sido validada.
            // Recusas (bad_signature/bad_checksum/missing_sha256/bad_job)
            // registram o id sem avancar o seq.
            if (cur_job_advance_seq_) mark_processed(cur_job_id_, cur_job_seq_);
            else mark_seen_only(cur_job_id_, cur_job_seq_);
            // H4: a auditoria distingue recusa (ok=false) de execucao.
            audit_write(now, "device->operator", "result", cur_job_id_, cur_job_op_,
                        cur_job_result_ok_ ? 1 : 0);
            note_success(now);
            ++status_.jobs_done;
            job_started_ms_ = 0;  // H2: job encerrado com sucesso
            status_.screenshot_in_progress = false;
            if (kill_after_upload_) {
                kill_after_upload_ = false;
                kill_switch();
            }
        } else if (mailbox_.last_status() == 422 && !sha_retry_done_) {
            // F1: o resultado ja existe (re-upload) — busca o sha e tenta
            // de novo, uma vez.
            char fname[64];
            result_file_name(fname, sizeof(fname));
            fetch_sha("results", fname, ShaTarget::RESULT, now);
        } else {
            job_started_ms_ = 0;  // H2: job encerrado (upload falhou)
            note_fail(now, LinkState::BACKOFF);
            // F22: o kill nao depende do upload — se o resultado nao subiu,
            // o agente desliga assim mesmo (best-effort).
            if (kill_after_upload_) {
                kill_after_upload_ = false;
                kill_switch();
            }
        }
    }

    void maybe_heartbeat(uint64_t now) {
        if (!id_.has_session || pend_ != Pend::NONE) return;
        if (now - last_heartbeat_ms_ < HEARTBEAT_MS) return;
        // F1: heartbeat.json e reescrito a cada 60 s — o sha muda a cada
        // commit, entao ele e buscado antes de cada upload.
        if (!heartbeat_sha_ready_) {
            sha_retry_done_ = false;
            fetch_sha("", "heartbeat.json", ShaTarget::HEARTBEAT, now);
            return;
        }
        do_heartbeat_upload(now);
    }
    void do_heartbeat_upload(uint64_t now) {
        char up[24], seq[24];
        json_num_u64(clock_->uptime_ms() / 1000, up, sizeof(up));
        json_num_u64(last_seq_, seq, sizeof(seq));
        char slot_j[16], agent_j[16];
        json_str("A", slot_j, sizeof(slot_j));
        json_str("on", agent_j, sizeof(agent_j));
        JsonPair p[4] = {
            {"agent", agent_j}, {"last_seq", seq}, {"slot", slot_j}, {"uptime_s", up},
        };
        char doc[256];
        if (!json_object(p, 4, doc, sizeof(doc))) return;
        char content_b64[400];
        if (!b64_encode(reinterpret_cast<const uint8_t*>(doc), kstd::strlen(doc), content_b64, sizeof(content_b64))) return;
        char put[768];
        if (!MailboxClient::put_body("GiraLink: heartbeat", content_b64, heartbeat_sha_, put, sizeof(put))) return;
        if (!mailbox_.begin_upload("heartbeat.json", put, kstd::strlen(put))) return;
        pend_ = Pend::UPLOAD_HEARTBEAT;
        pend_started_ms_ = now;
        last_heartbeat_ms_ = now;
    }

    void on_upload_heartbeat_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        heartbeat_sha_ready_ = false;  // o proximo heartbeat busca o sha novo
        if (r == OpResult::OK) { ++heartbeat_seq_; note_success(now); }
        else if (mailbox_.last_status() == 422 && !sha_retry_done_) {
            sha_retry_done_ = true;
            fetch_sha("", "heartbeat.json", ShaTarget::HEARTBEAT, now);
        }
        else note_fail(now, LinkState::BACKOFF);
    }

    // ------------------------------------------------------------ chunks (passo 8)
    void start_chunk_upload(uint64_t now) {
        chunk_idx_ = 0;
        chunk_total_ = MailboxClient::chunk_count(shot_bytes_);
        chunk_sha_[0] = 0;
        sha_retry_done_ = false;
        upload_next_chunk(now);
    }
    void upload_next_chunk(uint64_t now) {
        // Parte = 3072 bytes crus -> 4096 chars base64 (o arquivo .part).
        size_t off = chunk_idx_ * 3072;
        size_t n = shot_bytes_ - off < 3072 ? shot_bytes_ - off : 3072;
        char part_b64[4096 + 8];
        if (!b64_encode(reinterpret_cast<const uint8_t*>(shot_rgb_.data) + off, n, part_b64, sizeof(part_b64))) return;
        char content_b64[5500];
        if (!b64_encode(reinterpret_cast<const uint8_t*>(part_b64), kstd::strlen(part_b64), content_b64, sizeof(content_b64))) return;
        char put[6200];
        if (!MailboxClient::put_body("GiraLink: chunk screenshot", content_b64, chunk_sha_, put, sizeof(put))) return;
        char rel[128];
        MailboxClient::chunk_name(cur_job_id_, chunk_idx_, rel, sizeof(rel));
        if (!mailbox_.begin_upload(rel, put, kstd::strlen(put))) return;
        pend_ = Pend::UPLOAD_CHUNK;
        pend_started_ms_ = now;
    }
    void on_upload_chunk_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r != OpResult::OK) {
            if (mailbox_.last_status() == 422 && !sha_retry_done_) {
                // F1: chunk ja existe (re-upload) — busca o sha e tenta de novo.
                char cname[128];
                MailboxClient::chunk_name(cur_job_id_, chunk_idx_, cname, sizeof(cname));
                char parent[64], base[64];
                parent[0] = 0; base[0] = 0;
                kstd::strcpy_safe(parent, "chunks/", sizeof(parent));
                kstd::strcat_safe(parent, cur_job_id_, sizeof(parent));
                const char* slash = nullptr;
                for (const char* q = cname; *q; ++q) if (*q == '/') slash = q;
                if (slash) kstd::strcpy_safe(base, slash + 1, sizeof(base));
                fetch_sha(parent, base, ShaTarget::CHUNK, now);
                return;
            }
            job_started_ms_ = 0;  // H2: job encerrado (chunk falhou)
            note_fail(now, LinkState::BACKOFF);
            return;
        }
        ++chunk_idx_;
        if (chunk_idx_ < chunk_total_) { upload_next_chunk(now); return; }
        // Manifest por ultimo.
        manifest_sha_[0] = 0;
        sha_retry_done_ = false;
        upload_manifest(now);
    }
    void upload_manifest(uint64_t now) {
        char sha[65];
        sha256_hex(shot_rgb_.data, shot_bytes_, sha);
        char man[512];
        if (!MailboxClient::manifest_json(cur_job_id_, chunk_total_, sha, "rgb565",
                                          static_cast<uint32_t>(shot_w_), static_cast<uint32_t>(shot_h_),
                                          man, sizeof(man))) return;
        char content_b64[700];
        if (!b64_encode(reinterpret_cast<const uint8_t*>(man), kstd::strlen(man), content_b64, sizeof(content_b64))) return;
        char put[1024];
        if (!MailboxClient::put_body("GiraLink: manifest screenshot", content_b64, manifest_sha_, put, sizeof(put))) return;
        char rel[128];
        rel[0] = 0;
        kstd::strcpy_safe(rel, "chunks/", sizeof(rel));
        kstd::strcat_safe(rel, cur_job_id_, sizeof(rel));
        kstd::strcat_safe(rel, "/manifest.json", sizeof(rel));
        if (!mailbox_.begin_upload(rel, put, kstd::strlen(put))) return;
        pend_ = Pend::UPLOAD_MANIFEST;
        pend_started_ms_ = now;
    }
    void on_upload_manifest_done(OpResult r, uint64_t now) {
        pend_ = Pend::NONE;
        if (r != OpResult::OK) {
            if (mailbox_.last_status() == 422 && !sha_retry_done_) {
                char parent[64];
                parent[0] = 0;
                kstd::strcpy_safe(parent, "chunks/", sizeof(parent));
                kstd::strcat_safe(parent, cur_job_id_, sizeof(parent));
                fetch_sha(parent, "manifest.json", ShaTarget::MANIFEST, now);
                return;
            }
            job_started_ms_ = 0;  // H2: job encerrado (manifest falhou)
            note_fail(now, LinkState::BACKOFF);
            return;
        }
        // Resultado final: data referencia os chunks.
        if (!build_chunked_shot_result()) return;
        result_sha_[0] = 0;
        sha_retry_done_ = false;
        upload_result(now);
    }

    // ------------------------------------------------------------ drive_pending
    void drive_pending(uint64_t now) {
        switch (pend_) {
            case Pend::PUBLISH_DEVICE: {
                OpResult r = mailbox_.poll_upload();
                if (r == OpResult::IN_PROGRESS) return;
                on_publish_device_done(r, now);
                break;
            }
            case Pend::LIST_PAIR: {
                // F6: arvore primeiro, contents como fallback (uma vez).
                OpResult r;
                if (list_mode_ == ListMode::TREE) {
                    size_t count = 0;
                    char etag[128] = "";
                    r = mailbox_.poll_list_tree(pair_names_, nullptr, 16, count, etag, sizeof(etag));
                    if (r == OpResult::IN_PROGRESS) return;
                    if (r == OpResult::OK) {
                        pair_count_ = count;
                        kstd::strcpy_safe(pair_etag_, etag, sizeof(pair_etag_));
                    } else if (!list_fallback_tried_) {
                        list_fallback_tried_ = true;
                        list_mode_ = ListMode::CONTENTS;
                        if (mailbox_.begin_list("pair", pair_etag_)) return;
                        on_list_pair_done(r, now);
                        break;
                    }
                } else {
                    size_t count = 0;
                    char etag[128] = "";
                    r = mailbox_.poll_list(pair_names_, 16, count, etag, sizeof(etag));
                    if (r == OpResult::IN_PROGRESS) return;
                    if (r == OpResult::OK) {
                        pair_count_ = count;
                        kstd::strcpy_safe(pair_etag_, etag, sizeof(pair_etag_));
                    }
                }
                on_list_pair_done(r, now);
                break;
            }
            case Pend::LIST_SHA: {
                size_t count = 0;
                char etag[128] = "";
                OpResult r = mailbox_.poll_list_sha(list_names_, list_shas_, 64, count, etag, sizeof(etag));
                if (r == OpResult::IN_PROGRESS) return;
                if (r == OpResult::OK) list_count_ = count;
                else list_count_ = 0;
                on_list_sha_done(r, now);
                break;
            }
            case Pend::DOWNLOAD_PAIR: {
                if (!download_.reserve(MAILBOX_RESP_MAX)) { pend_ = Pend::NONE; note_fail(now, LinkState::BACKOFF); return; }
                size_t len = 0;
                OpResult r = mailbox_.poll_download(download_.data, download_.cap, len);
                if (r == OpResult::IN_PROGRESS) return;
                if (r == OpResult::OK) on_download_pair_done(r, download_.data, len, now);
                else { pend_ = Pend::NONE; note_fail(now, LinkState::BACKOFF); }
                break;
            }
            case Pend::LIST_JOBS: {
                // F6: arvore primeiro, contents como fallback (uma vez).
                OpResult r;
                if (list_mode_ == ListMode::TREE) {
                    size_t count = 0;
                    char etag[128] = "";
                    r = mailbox_.poll_list_tree(jobs_names_, jobs_shas_, 64, count, etag, sizeof(etag));
                    if (r == OpResult::IN_PROGRESS) return;
                    if (r == OpResult::OK) {
                        jobs_count_ = count;
                        kstd::strcpy_safe(jobs_etag_, etag, sizeof(jobs_etag_));
                    } else if (!list_fallback_tried_) {
                        list_fallback_tried_ = true;
                        list_mode_ = ListMode::CONTENTS;
                        if (mailbox_.begin_list("jobs", jobs_etag_)) return;
                        on_list_jobs_done(r, now);
                        break;
                    }
                } else {
                    size_t count = 0;
                    char etag[128] = "";
                    r = mailbox_.poll_list_sha(jobs_names_, jobs_shas_, 64, count, etag, sizeof(etag));
                    if (r == OpResult::IN_PROGRESS) return;
                    if (r == OpResult::OK) {
                        jobs_count_ = count;
                        kstd::strcpy_safe(jobs_etag_, etag, sizeof(jobs_etag_));
                    }
                }
                if (r == OpResult::OK) {
                    // Ordena por seq crescente (selecao simples; <= 64 nomes).
                    for (size_t i = 0; i < jobs_count_; ++i) {
                        size_t best = i;
                        uint32_t bs = 0, cs = 0;
                        char bid[16], cid[16];
                        detail::parse_job_name(jobs_names_[best], bs, bid, sizeof(bid));
                        for (size_t j = i + 1; j < jobs_count_; ++j) {
                            if (!detail::parse_job_name(jobs_names_[j], cs, cid, sizeof(cid))) continue;
                            if (cs < bs) { best = j; bs = cs; }
                        }
                        if (best != i) {
                            char tmp[64];
                            kstd::strcpy_safe(tmp, jobs_names_[i], sizeof(tmp));
                            kstd::strcpy_safe(jobs_names_[i], jobs_names_[best], sizeof(jobs_names_[i]));
                            kstd::strcpy_safe(jobs_names_[best], tmp, sizeof(jobs_names_[best]));
                            char tsh[41];
                            kstd::strcpy_safe(tsh, jobs_shas_[i], sizeof(tsh));
                            kstd::strcpy_safe(jobs_shas_[i], jobs_shas_[best], sizeof(jobs_shas_[i]));
                            kstd::strcpy_safe(jobs_shas_[best], tsh, sizeof(jobs_shas_[best]));
                        }
                    }
                }
                on_list_jobs_done(r, now);
                break;
            }
            case Pend::DOWNLOAD_JOB: {
                if (!download_.reserve(MAILBOX_RESP_MAX)) { pend_ = Pend::NONE; note_fail(now, LinkState::BACKOFF); return; }
                size_t len = 0;
                OpResult r = mailbox_.poll_download(download_.data, download_.cap, len);
                if (r == OpResult::IN_PROGRESS) return;
                if (r == OpResult::OK) on_download_job_done(r, download_.data, len, now);
                else { pend_ = Pend::NONE; note_fail(now, LinkState::BACKOFF); }
                break;
            }
            case Pend::UPLOAD_RESULT: {
                OpResult r = mailbox_.poll_upload();
                if (r == OpResult::IN_PROGRESS) return;
                on_upload_result_done(r, now);
                break;
            }
            case Pend::UPLOAD_HEARTBEAT: {
                OpResult r = mailbox_.poll_upload();
                if (r == OpResult::IN_PROGRESS) return;
                on_upload_heartbeat_done(r, now);
                break;
            }
            case Pend::UPLOAD_CHUNK: {
                OpResult r = mailbox_.poll_upload();
                if (r == OpResult::IN_PROGRESS) return;
                on_upload_chunk_done(r, now);
                break;
            }
            case Pend::UPLOAD_MANIFEST: {
                OpResult r = mailbox_.poll_upload();
                if (r == OpResult::IN_PROGRESS) return;
                on_upload_manifest_done(r, now);
                break;
            }
            default:
                pend_ = Pend::NONE;
                break;
        }
    }

    // ------------------------------------------------------------ jobs (passo 6)
    // Monta o resultado em `result_out`. Retorna false se ignorar sem
    // resultado (device_id errado). `shot_staged_` indica screenshot rgb565
    // aguardando upload de chunks (o resultado final vem depois).
    bool process_job(const char* job_raw, size_t len, kbuf& result_out) {
        return process_job_at(job_raw, len, result_out, clock_->now_ms());
    }
    // F2: o dispatcher SO executa com sessao valida (identity_session_valid
    // no inicio). Sem sessao — ou com sessao vencida — o job e descartado
    // sem resultado (return false): a assinatura com a chave-zero nao basta.
    // F3/F8: job malformado ou sem campos obrigatorios gera resultado
    // ok:false (bad_job / missing_sha256) em vez de travar a fila em
    // silencio; o id/seq vem do nome do arquivo (cur_job_*) quando o corpo
    // nao pode ser lido. Recusas por bad_checksum/bad_signature NAO avancam
    // last_seq_ (F4) — cur_job_advance_seq_ so e true apos a sig validar.
    bool process_job_at(const char* job_raw, size_t len, kbuf& result_out, uint64_t now) {
        shot_staged_ = false;
        kill_after_upload_ = false;
        kill_local_at_ms_ = 0;
        cur_job_advance_seq_ = false;
        cur_job_result_ok_ = false;
        last_refusal_[0] = 0;
        kstd::strcpy_safe(last_refusal_, "ignored", sizeof(last_refusal_));
        result_out.clear();
        if (!identity_session_valid(id_, now)) {
            kstd::strcpy_safe(last_refusal_, "no_session", sizeof(last_refusal_));
            return false;
        }
        char seq_fallback[24];
        json_num_u64(cur_job_seq_, seq_fallback, sizeof(seq_fallback));
        const char* fb_id = cur_job_id_[0] ? cur_job_id_ : "job-unknown";
        if (len >= MAILBOX_RESP_MAX) {
            // F3: job maior que 8 KiB — resultado bad_job, nunca livelock.
            build_refusal(fb_id, seq_fallback, "bad_job", "job maior que 8 KiB", result_out);
            audit_write(now, "operator->device", "job", fb_id, "bad_job", 0);
            ++status_.jobs_refused;
            return true;
        }
        // Copia para kbuf proprio (nunca 8 KiB na pilha do kernel).
        if (!job_.reserve(len + 1)) {
            kstd::strcpy_safe(last_refusal_, "internal", sizeof(last_refusal_));
            return false;
        }
        memcpy(job_.data, job_raw, len);
        job_.data[len] = 0;
        job_.size = len;
        json::Doc doc;
        if (!doc.parse(job_.data, len)) {
            build_refusal(fb_id, seq_fallback, "bad_job", "job com JSON invalido", result_out);
            audit_write(now, "operator->device", "job", fb_id, "bad_job", 0);
            ++status_.jobs_refused;
            return true;
        }
        int32_t v = doc.path("v"), ty = doc.path("type"), id = doc.path("id"),
                sq = doc.path("seq"), dv = doc.path("device_id"), op = doc.path("op"),
                sh = doc.path("sha256"), sg = doc.path("sig");
        // Campos obrigatorios: sem id/seq usa o nome do arquivo; sem
        // sha256/sig, o resultado e missing_sha256 (mailbox.md 4.4, H8).
        char id_buf[16];
        const char* job_id = fb_id;
        if (id >= 0) {
            kstd::strcpy_safe(id_buf, doc.str(id), sizeof(id_buf));
            job_id = id_buf;
        }
        char seq_num[24];
        if (sq >= 0) json_num_u64(static_cast<uint64_t>(doc.num(sq, 0)), seq_num, sizeof(seq_num));
        else kstd::strcpy_safe(seq_num, seq_fallback, sizeof(seq_num));
        if (v < 0 || ty < 0 || op < 0 || dv < 0) {
            build_refusal(job_id, seq_num, "bad_job", "job sem campos obrigatorios", result_out);
            audit_write(now, "operator->device", "job", job_id, "bad_job", 0);
            ++status_.jobs_refused;
            return true;
        }
        if (!kstd::streq(doc.str(v), GIRALINK_VERSION) || !kstd::streq(doc.str(ty), "job")) {
            build_refusal(job_id, seq_num, "bad_job", "job com v/type invalidos", result_out);
            audit_write(now, "operator->device", "job", job_id, "bad_job", 0);
            ++status_.jobs_refused;
            return true;
        }
        const char* op_str = doc.str(op);
        kstd::strcpy_safe(cur_job_id_, job_id, sizeof(cur_job_id_));
        kstd::strcpy_safe(cur_job_op_, op_str, sizeof(cur_job_op_));
        if (!kstd::streq(doc.str(dv), device_id_)) {
            kstd::strcpy_safe(last_refusal_, "wrong_device", sizeof(last_refusal_));
            return false;  // nao e para este aparelho: sem resultado
        }
        if (sh < 0) {
            build_refusal(job_id, seq_num, "missing_sha256", "job sem sha256", result_out);
            audit_write(now, "operator->device", "job", job_id, "missing_sha256", 0);
            ++status_.jobs_refused;
            return true;
        }
        if (sg < 0) {
            build_refusal(job_id, seq_num, "bad_signature", "job sem sig", result_out);
            audit_write(now, "operator->device", "job", job_id, "bad_signature", 0);
            ++status_.jobs_refused;
            return true;
        }
        const char* sha_str = doc.str(sh);
        const char* sig_str = doc.str(sg);
        // args em canonico (span cru) — o operador emite canonico.
        if (!args_.reserve(MAILBOX_RESP_MAX)) {
            kstd::strcpy_safe(last_refusal_, "internal", sizeof(last_refusal_));
            return false;
        }
        if (!detail::extract_object_raw(job_.data, "args", args_.data, args_.cap)) {
            build_refusal(job_id, seq_num, "missing_sha256", "job sem args", result_out);
            audit_write(now, "operator->device", "job", job_id, "missing_sha256", 0);
            ++status_.jobs_refused;
            return true;
        }
        const char* args_raw = args_.data;
        // 1. sha256 dos args, antes de executar qualquer coisa.
        char want_sha[65];
        args_sha256_hex(args_raw, want_sha);
        if (!kstd::streq(want_sha, sha_str)) {
            build_refusal(job_id, seq_num, "bad_checksum", "sha256 dos args divergente", result_out);
            audit_write(now, "operator->device", "job", job_id, "bad_checksum", 0);
            ++status_.jobs_refused;
            return true;
        }
        // 2. sig HMAC com a session_key.
        char want_sig[65];
        sign_job(id_.session_key, GIRALINK_VERSION, "job", job_id, seq_num, device_id_,
                 op_str, args_raw, sha_str, want_sig);
        if (!hmac_hex_equal(want_sig, sig_str)) {
            build_refusal(job_id, seq_num, "bad_signature", "sig HMAC divergente", result_out);
            audit_write(now, "operator->device", "job", job_id, "bad_signature", 0);
            ++status_.jobs_refused;
            return true;
        }
        // Assinatura validada: a partir daqui o job pode avancar last_seq_.
        cur_job_advance_seq_ = true;
        // 3. whitelist L1: ping, status, log.read, screenshot, agent.off.
        //    file.patch e RECUSADO (sem A/B); o resto, op_denied.
        if (kstd::streq(op_str, "ping")) return exec_ping(job_id, seq_num, result_out);
        if (kstd::streq(op_str, "status")) return exec_status(job_id, seq_num, result_out);
        if (kstd::streq(op_str, "log.read")) return exec_log_read(args_raw, job_id, seq_num, result_out);
        if (kstd::streq(op_str, "screenshot")) return exec_screenshot(args_raw, job_id, seq_num, result_out);
        if (kstd::streq(op_str, "agent.off")) {
            kill_after_upload_ = true;
            kill_local_at_ms_ = clock_->now_ms() + 5000;  // F22: kill local em 5 s
            return build_result(job_id, seq_num, true, "null", "{\"agent\":\"off\"}", "agent.off executado", result_out);
        }
        if (kstd::streq(op_str, "file.patch")) {
            build_refusal(job_id, seq_num, "op_denied", "file.patch recusado na L1: sem A/B nem watchdog", result_out);
            ++status_.jobs_refused;
            return true;
        }
        build_refusal(job_id, seq_num, "op_denied", "op fora da whitelist L1", result_out);
        ++status_.jobs_refused;
        return true;
    }

    void build_refusal(const char* job_id, const char* seq_num, const char* code,
                       const char* message, kbuf& out) {
        cur_job_result_ok_ = false;
        char code_j[64], msg_j[256];
        json_str(code, code_j, sizeof(code_j));
        json_str(message, msg_j, sizeof(msg_j));
        JsonPair p[2] = {{"code", code_j}, {"message", msg_j}};
        char err[384];
        json_object(p, 2, err, sizeof(err));
        build_result(job_id, seq_num, false, err, "{}", "job recusado", out);
    }

    // Monta o resultado assinado em `out`. `error_json` = objeto ou "null".
    bool build_result(const char* job_id, const char* seq_num, bool ok,
                      const char* error_json, const char* data_json,
                      const char* log, kbuf& out) {
        cur_job_result_ok_ = ok;  // H4: a auditoria do upload usa este flag
        char sig[65];
        sign_result(id_.session_key, GIRALINK_VERSION, "result", job_id, seq_num, device_id_,
                    ok ? "true" : "false", error_json, data_json, sig);
        char id_j[64], dev_j[64], sig_j[128], log_j[512], vs[64], ts[64];
        json_str(job_id, id_j, sizeof(id_j));
        json_str(device_id_, dev_j, sizeof(dev_j));
        json_str(sig, sig_j, sizeof(sig_j));
        json_str(log, log_j, sizeof(log_j));
        json_str(GIRALINK_VERSION, vs, sizeof(vs));
        json_str("result", ts, sizeof(ts));
        out.clear();
        out.append("{\"data\":");
        out.append(data_json, kstd::strlen(data_json));
        out.append(",\"device_id\":");
        out.append(dev_j, kstd::strlen(dev_j));
        out.append(",\"error\":");
        out.append(error_json, kstd::strlen(error_json));
        out.append(",\"id\":");
        out.append(id_j, kstd::strlen(id_j));
        out.append(",\"log\":");
        out.append(log_j, kstd::strlen(log_j));
        out.append(",\"ok\":");
        out.append(ok ? "true" : "false");
        out.append(",\"seq\":");
        out.append(seq_num, kstd::strlen(seq_num));
        out.append(",\"sig\":");
        out.append(sig_j, kstd::strlen(sig_j));
        out.append(",\"type\":");
        out.append(ts, kstd::strlen(ts));
        out.append(",\"v\":");
        out.append(vs, kstd::strlen(vs));
        out.append("}");
        return out.size > 0;
    }

    bool exec_ping(const char* job_id, const char* seq_num, kbuf& out) {
        char up[24];
        json_num_u64(clock_->uptime_ms() / 1000, up, sizeof(up));
        char slot_j[16];
        json_str("A", slot_j, sizeof(slot_j));
        JsonPair p[3] = {{"pong", "true"}, {"slot", slot_j}, {"uptime_s", up}};
        char data[256];
        if (!json_object(p, 3, data, sizeof(data))) return false;
        return build_result(job_id, seq_num, true, "null", data, "ping ok", out);
    }

    bool exec_status(const char* job_id, const char* seq_num, kbuf& out) {
        char up[24], hb[24], pr[24];
        json_num_u64(clock_->uptime_ms() / 1000, up, sizeof(up));
        json_num_u64(heartbeat_seq_, hb, sizeof(hb));
        json_num_u64(net_->procs(), pr, sizeof(pr));
        char slot_j[16], agent_j[16], net_j[32], ip_j[64];
        json_str("A", slot_j, sizeof(slot_j));
        json_str("on", agent_j, sizeof(agent_j));
        json_str(net_->net_name(), net_j, sizeof(net_j));
        char ip[64];
        net_->ip_str(ip, sizeof(ip));
        json_str(ip, ip_j, sizeof(ip_j));
        JsonPair p[7] = {
            {"agent", agent_j}, {"heartbeat_seq", hb}, {"ip", ip_j},
            {"net", net_j}, {"procs", pr}, {"slot", slot_j}, {"uptime_s", up},
        };
        char data[512];
        if (!json_object(p, 7, data, sizeof(data))) return false;
        return build_result(job_id, seq_num, true, "null", data, "status ok", out);
    }

    bool exec_log_read(const char* args_raw, const char* job_id, const char* seq_num, kbuf& out) {
        json::Doc doc;
        if (!doc.parse(args_raw, kstd::strlen(args_raw))) {
            build_refusal(job_id, seq_num, "bad_args", "args invalidos", out);
            return true;
        }
        int32_t path_i = doc.path("path"), lines_i = doc.path("lines"), off_i = doc.path("offset");
        if (path_i < 0 || lines_i < 0) {
            build_refusal(job_id, seq_num, "bad_args", "log.read precisa de path e lines", out);
            return true;
        }
        const char* path = doc.str(path_i);
        int lines = static_cast<int>(doc.num(lines_i, 0));
        int offset = off_i >= 0 ? static_cast<int>(doc.num(off_i, 0)) : 0;
        if (lines <= 0 || lines > 200 || offset < 0) {
            build_refusal(job_id, seq_num, "bad_args", "lines deve ser 1..200", out);
            return true;
        }
        // So /gira/logs/ (PROTOCOL.md 3), sem "..".
        if (!kstd::starts_with(path, "/gira/logs/") || detail::contains(path, "..")) {
            build_refusal(job_id, seq_num, "op_denied", "log.read so em /gira/logs/", out);
            return true;
        }
        if (!store_ || !log_buf_.reserve(256 * 1024)) {
            build_refusal(job_id, seq_num, "io_error", "sem acesso ao log", out);
            return true;
        }
        size_t len = 0;
        // F5: ler no maximo cap-1 e so terminar em NUL com len < cap — o
        // codigo antigo lia cap bytes e escrevia data[cap] (1 byte alem do
        // heap) quando o log tinha >= 512 KiB.
        if (!store_->read(path, log_buf_.data, log_buf_.cap - 1, len)) {
            build_refusal(job_id, seq_num, "not_found", "arquivo de log nao encontrado", out);
            return true;
        }
        if (len >= log_buf_.cap) {
            build_refusal(job_id, seq_num, "io_error", "log maior que o buffer", out);
            return true;
        }
        log_buf_.size = len;
        log_buf_.data[len] = 0;
        // Conta linhas e extrai [offset, offset+lines).
        uint32_t total = 0;
        for (size_t i = 0; i < len; ++i) if (log_buf_.data[i] == '\n') ++total;
        if (len && log_buf_.data[len - 1] != '\n') ++total;
        data_.clear();
        data_.append("{\"lines\":[");
        uint32_t idx = 0;
        bool first = true;
        const char* p = log_buf_.data;
        const char* end = p + len;
        while (p < end) {
            const char* e = p;
            while (e < end && *e != '\n') ++e;
            if (idx >= static_cast<uint32_t>(offset) && idx < static_cast<uint32_t>(offset + lines)) {
                if (!first) data_.append(",");
                first = false;
                char line[512];
                size_t ll = static_cast<size_t>(e - p) < sizeof(line) - 1 ? static_cast<size_t>(e - p) : sizeof(line) - 1;
                memcpy(line, p, ll);
                line[ll] = 0;
                char lj[1024];
                if (!json_str(line, lj, sizeof(lj))) break;
                data_.append(lj, kstd::strlen(lj));
            }
            ++idx;
            p = e + 1;
        }
        data_.append("],\"total\":");
        char tb[24];
        json_num_u64(total, tb, sizeof(tb));
        data_.append(tb, kstd::strlen(tb));
        data_.append("}");
        return build_result(job_id, seq_num, true, "null", data_.data, "log.read ok", out);
    }

    bool exec_screenshot(const char* args_raw, const char* job_id, const char* seq_num, kbuf& out) {
        int quality = 80;
        {
            json::Doc doc;
            if (doc.parse(args_raw, kstd::strlen(args_raw))) {
                int32_t q = doc.path("quality");
                if (q >= 0) {
                    int v = static_cast<int>(doc.num(q, 80));
                    if (v >= 1 && v <= 90) quality = v;
                }
            }
        }
        if (!shot_) {
            build_refusal(job_id, seq_num, "no_framebuffer", "sem fonte de pixels", out);
            return true;
        }
        const uint32_t* px = nullptr;
        int32_t w = 0, h = 0;
        if (!shot_->pixels(px, w, h) || !px || w <= 0 || h <= 0) {
            build_refusal(job_id, seq_num, "no_framebuffer", "framebuffer indisponivel", out);
            return true;
        }
        if (!jpeg_.reserve(SCREENSHOT_MAX + 1024)) return false;
        size_t rgb_need = static_cast<size_t>(w) * static_cast<size_t>(h) * 2;
        if (!shot_rgb_.reserve(rgb_need + 16)) return false;
        // F20: a captura fica visivel na pilula (em andamento + 10 s).
        status_.screenshot_in_progress = true;
        status_.screenshot_ms = clock_->now_ms();
        audit_write(clock_->now_ms(), "operator->device", "job", job_id, "screenshot", -1);
        // JPEG com a qualidade pedida (limitada a 90 pelo protocolo); se
        // estourar 512 KiB, capture_shot cai para q50 e depois rgb565.
        ShotResult r = capture_shot(px, w, h, quality, jpeg_, reinterpret_cast<uint8_t*>(shot_rgb_.data), shot_rgb_.cap);
        if (!r.ok) {
            build_refusal(job_id, seq_num, "shot_failed", "falha ao capturar a tela", out);
            return true;
        }
        if (r.format == ShotFormat::JPEG) {
            // image_b64 inline (<= 512 KiB -> b64 <= ~683 KiB, em kbuf).
            // O base64 vai para um kbuf PROPRIO (img_b64_): antes ele era
            // escrito em data_.data e o append do JSON sobrescrevia o
            // inicio dele (aliasing — achado pelo teste de integracao do
            // passo 11: o image_b64 vinha com o prefixo do JSON dentro e
            // o resultado saia com JSON invalido).
            if (!img_b64_.reserve(jpeg_.size / 3 * 4 + 8)) return false;
            size_t bl = b64_encode(reinterpret_cast<const uint8_t*>(jpeg_.data), jpeg_.size,
                                   img_b64_.data, img_b64_.cap);
            if (!bl) return false;
            if (!data_.reserve(bl + 128)) return false;
            data_.clear();
            data_.append("{\"format\":\"jpeg\",\"height\":");
            char hb[24], wb[24];
            json_num_u64(static_cast<uint64_t>(h), hb, sizeof(hb));
            json_num_u64(static_cast<uint64_t>(w), wb, sizeof(wb));
            data_.append(hb, kstd::strlen(hb));
            data_.append(",\"image_b64\":\"");
            data_.append(img_b64_.data, bl);
            data_.append("\",\"width\":");
            data_.append(wb, kstd::strlen(wb));
            data_.append("}");
            return build_result(job_id, seq_num, true, "null", data_.data, "screenshot ok (jpeg)", out);
        }
        // rgb565: 2 MiB em 1366x768 — fragmentado (passo 8). O resultado
        // final e montado depois dos chunks (build_chunked_shot_result).
        shot_staged_ = true;
        shot_bytes_ = r.bytes;
        shot_w_ = w;
        shot_h_ = h;
        shot_job_id_[0] = 0;
        kstd::strcpy_safe(shot_job_id_, job_id, sizeof(shot_job_id_));
        kstd::strcpy_safe(shot_seq_, seq_num, sizeof(shot_seq_));
        return true;  // resultado ainda nao pronto; out fica vazio
    }

    bool build_chunked_shot_result() {
        char sha[65];
        sha256_hex(shot_rgb_.data, shot_bytes_, sha);
        char sha_j[128], fmt_j[32], man_j[128], tp[24];
        json_str(sha, sha_j, sizeof(sha_j));
        json_str("rgb565", fmt_j, sizeof(fmt_j));
        char man_rel[128];
        man_rel[0] = 0;
        kstd::strcpy_safe(man_rel, "chunks/", sizeof(man_rel));
        kstd::strcat_safe(man_rel, shot_job_id_, sizeof(man_rel));
        kstd::strcat_safe(man_rel, "/manifest.json", sizeof(man_rel));
        json_str(man_rel, man_j, sizeof(man_j));
        json_num_u64(chunk_total_, tp, sizeof(tp));
        char hb[24], wb[24], sb[24];
        json_num_u64(static_cast<uint64_t>(shot_h_), hb, sizeof(hb));
        json_num_u64(static_cast<uint64_t>(shot_w_), wb, sizeof(wb));
        json_num_u64(shot_w_ * 2, sb, sizeof(sb));
        data_.clear();
        data_.append("{\"chunks\":");
        data_.append(tp, kstd::strlen(tp));
        data_.append(",\"format\":");
        data_.append(fmt_j, kstd::strlen(fmt_j));
        data_.append(",\"height\":");
        data_.append(hb, kstd::strlen(hb));
        data_.append(",\"manifest\":");
        data_.append(man_j, kstd::strlen(man_j));
        data_.append(",\"sha256_total\":");
        data_.append(sha_j, kstd::strlen(sha_j));
        data_.append(",\"stride\":");
        data_.append(sb, kstd::strlen(sb));
        data_.append(",\"width\":");
        data_.append(wb, kstd::strlen(wb));
        data_.append("}");
        return build_result(shot_job_id_, shot_seq_, true, "null", data_.data,
                            "screenshot ok (rgb565 fragmentado)", result_);
    }

    // ------------------------------------------------------------ membros
    AgentClock* clock_ = nullptr;
    AgentNet* net_ = nullptr;
    AgentStore* store_ = nullptr;
    AgentShot* shot_ = nullptr;
    EntropyFill fill_ = nullptr;
    MailboxClient mailbox_;
    AuditLog audit_{};
    Identity id_{};
    AgentStatus status_{};
    char device_id_[33] = "";
    LinkState state_ = LinkState::OFF;
    bool enabled_ = true;
    bool has_pat_ = false;
    bool repo_ok_ = false;
    bool device_json_done_ = false;
    int fails_ = 0;
    uint64_t next_tick_ms_ = 0;
    uint64_t next_poll_ms_ = 0;
    uint64_t last_activity_ms_ = 0;
    uint64_t last_heartbeat_ms_ = 0;
    uint64_t heartbeat_seq_ = 0;
    uint64_t pend_started_ms_ = 0;
    uint64_t job_started_ms_ = 0;
    Pend pend_ = Pend::NONE;
    char jobs_etag_[128] = "";
    char pair_etag_[128] = "";
    char last_pair_name_[64] = "";
    char pair_names_[16][64]{};
    size_t pair_count_ = 0;
    char jobs_names_[64][64]{};   // F6: ate 64 nomes (a arvore cabe ~70)
    char jobs_shas_[64][41]{};
    size_t jobs_count_ = 0;
    char list_names_[64][64]{};   // buffer da listagem corrente (sha fetch)
    char list_shas_[64][41]{};
    size_t list_count_ = 0;
    ListMode list_mode_ = ListMode::TREE;
    bool list_fallback_tried_ = false;
    char cur_job_name_[64] = "";
    char cur_job_id_[16] = "";
    char cur_job_op_[32] = "";
    uint32_t cur_job_seq_ = 0;
    bool cur_job_advance_seq_ = false;  // F4: so avanca se a sig foi validada
    bool cur_job_result_ok_ = false;    // H4: auditoria do resultado
    char last_refusal_[32] = "";        // F3: motivo do ultimo descarte sem resultado
    uint32_t last_seq_ = 0;
    char ids_[IDS_MAX][16]{};
    uint32_t seqs_[IDS_MAX]{};
    bool adv_[IDS_MAX]{};
    size_t n_ids_ = 0;
    bool kill_after_upload_ = false;
    uint64_t kill_local_at_ms_ = 0;  // F22: deadline do kill local
    uint64_t denied_retry_ms_ = 0;   // F8: quando tentar de novo apos 401
    // F1: shas para PUT de update ("" = criacao).
    ShaTarget sha_target_ = ShaTarget::NONE;
    char sha_parent_[64] = "";
    char sha_name_[64] = "";
    char sha_value_[41] = "";
    char device_sha_[41] = "";
    bool device_sha_fetched_ = false;
    char heartbeat_sha_[41] = "";
    bool heartbeat_sha_ready_ = false;
    char result_sha_[41] = "";
    char chunk_sha_[41] = "";
    char manifest_sha_[41] = "";
    bool sha_retry_done_ = false;  // uma so tentativa com sha por upload
    // F11: lockout e nomes de pair ja tentados (recusa definitiva).
    int pair_bad_count_ = 0;
    uint64_t pair_lockout_until_ms_ = 0;
    uint64_t last_flood_audit_ms_ = 0;
    char tried_pair_names_[8][64]{};
    size_t tried_pair_count_ = 0;
    char cur_pair_name_[64] = "";
    // Screenshot fragmentado (pendente de chunks).
    bool shot_staged_ = false;
    size_t shot_bytes_ = 0;
    int32_t shot_w_ = 0, shot_h_ = 0;
    size_t chunk_idx_ = 0, chunk_total_ = 0;
    char shot_job_id_[16] = "";
    char shot_seq_[24] = "";
    // Buffers de trabalho (heap do kernel; nunca na pilha).
    kbuf result_{};
    kbuf result_b64_{};
    kbuf put_{};
    kbuf data_{};
    kbuf jpeg_{};
    kbuf img_b64_{};  // base64 do JPEG inline (kbuf proprio: nunca alias com data_)
    kbuf shot_rgb_{};
    kbuf log_buf_{};
    kbuf download_{};
    kbuf job_{};    // job cru (process_job)
    kbuf args_{};   // args em canonico (span cru do job)
};

} // namespace giralink
