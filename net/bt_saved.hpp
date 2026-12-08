#pragma once
// GiraOS Elite v4.5 — Dispositivos Bluetooth pareados salvos (frente Wi-Fi/Bluetooth).
//
// O que este arquivo faz: guarda os dispositivos pareados (endereco,
// nome, link key, auto-reconnect) com a link key CIFRADA EM REPOUSO.
// O padrao de persistencia e o mesmo das redes Wi-Fi salvas
// (`persist::SilentPersistStore`, chave "bt.<hex>" + `secure_zero` ao
// esquecer — ver net/wifi_qca95xx_pcie.hpp), mas aqui a chave NAO vai
// em claro para o store: vai selada com ChaCha20-Poly1305
// (kernel/crypto/chacha.hpp, `crypto::ChaChaPoly`, RFC 8439).
//
// Criptografia (tudo verificavel nos testes) — formato v2 (2026-12-08):
//   * a chave de embrulho (wrap key, 32 bytes) e injetada pelo chamador
//     via `bind_wrap_key()` — ver "ORIGEM DA WRAP KEY" abaixo. SEM ela,
//     `save()` recusa persistir (nunca grava link key em claro).
//   * chave por registro = HKDF-SHA256 (RFC 5869, kernel/crypto/sha2.hpp):
//     extract(sal aleatorio de 16 B, wrap key) + expand(info =
//     "giraos-bt-linkkey-v2" || addr). Nunca SHA-256 direto de material
//     de baixa entropia, nunca sal fixo (C1 P1-9).
//   * sal (16 B) e nonce (12 B) sao ALEATORIOS POR GRAVACAO, gerados
//     pela fonte de entropia ligada em `set_entropy()` e guardados no
//     blob. Sem fonte de entropia, `save()`/`set_auto_connect()`
//     RECUSAM — nunca ha fallback para nonce fixo. Re-parear o mesmo
//     dispositivo produz selo diferente (C2 P1-5).
//   * AAD = endereco do dispositivo (o selo so abre para o mesmo addr).
//   * blob persistido v2 = [ver=2][addr 6][nome 40][tipo 1][auto 1]
//     [last_seen u32 LE][sal 16][nonce 12][ct 16][tag 16] (113 bytes,
//     cabe no MAX_VAL_LEN 256).
//   * na abertura, tag invalido = registro corrompido/trocado: recusado,
//     contado em `corrupt_count()` e NUNCA devolve chave de blob
//     adulterado. Um blob corrompido no disco NAO destroi a entrada
//     valida que esta na RAM (C1 P2-2).
//   * registros v1 (85 bytes, nonce fixo zero, KDF de um SHA-256) sao
//     RECUSADOS na leitura: o pareamento precisa ser refeito. Nao ha
//     migracao automatica porque ela exigiria manter o KDF fraco vivo.
//   * a chave em claro so existe na RAM (o host precisa apresenta-la ao
//     controlador no Link Key Reply) e e zerada com `secure_zero` ao
//     esquecer; nenhum metodo aqui registra a chave em log — `describe()`
//     so mostra endereco + nome.
//   * `save()` e atomico: se a persistencia do blob ou do indice
//     falhar, o blob e removido (sem orfao) e a RAM volta ao estado
//     anterior. `forget()` sobrescreve o slot com zeros ANTES de
//     remover (o `remove_silent()` sozinho so marca a entrada como nao
//     usada) e limpa orfaos (blob no store sem entrada na RAM).
//
// ORIGEM DA WRAP KEY (decisao registrada, C1 P1-9 — investigado em
// 2026-12-08):
//   A wrap key e injetada pelo coordenador via `bind_wrap_key()` e NAO
//   pode ser derivada de MAC, serial ou qualquer identificador publico
//   (mesma exigencia do cofre Wi-Fi, C1 P0-4: o MAC e difundido em
//   claro em todo probe request/quadro, e esta no proprio disco).
//   Investigacao: nao ha TPM nem elemento seguro nesta arvore, e
//   nenhuma senha de usuario esta ligada ao cofre BT. As unicas fontes
//   de segredo existentes sao a senha da conta do instalador
//   (PBKDF2-HMAC-SHA256, kernel/crypto/pbkdf2.hpp) e o RNG do kernel
//   (crypto::Rng, que aceita semente persistente cifrada). Ate o
//   coordenador ligar uma delas (ex.: derivar a wrap key da senha da
//   conta via PBKDF2 com sal persistido), o limite honesto e: o cofre
//   protege a link key contra LEITURA CASUAL do disco, nao contra roubo
//   de disco por quem conhece o segredo injetado. `bind_wrap_key()`
//   recusa chave nula ou toda-zero (placeholder sem segredo). Nunca
//   afirmar "link key cifrada em repouso contra roubo de disco" sem a
//   origem do segredo ligada.
//
// Indice: alem de um registro por dispositivo ("bt.<12 hex>"), o store
// guarda "bt.index" (contagem + enderecos), para a UI listar os pareados
// apos o boot sem precisar adivinhar enderecos. Endereco nao e segredo.
//
// O que NAO esta aqui: o pareamento em si (btprof::SspManager) e o
// transporte (bthci::Transport). Esta classe so guarda/lembra/esquece.
// Freestanding: "../include/types.hpp", "../kernel/crypto/chacha.hpp",
// "../kernel/crypto/sha2.hpp" e "../kernel/persist_journal.hpp".

#include "../include/types.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/persist_journal.hpp"

namespace btsaved {

inline constexpr int MAX_SAVED_BT = 8;  // igual a SspManager::MAX_KEYS

// Formato v2 do blob (113 bytes). Offsets nomeados para os testes.
inline constexpr size_t BLOB_LEN = 113;
inline constexpr size_t OFF_SALT = 53;
inline constexpr size_t OFF_NONCE = 69;
inline constexpr size_t OFF_CT = 81;
inline constexpr size_t OFF_TAG = 97;

// Fonte de entropia (producao: crypto::Rng do kernel — thunk de exemplo:
//   static bool rng_fill(void* ctx, uint8_t* out, size_t n) {
//       return static_cast<crypto::Rng*>(ctx)->fill_long_term_key(out, n);
//   }
//   saved.set_entropy(&rng_fill, &rng);   // exige forca HARDWARE
// host/teste: PRNG deterministico entregue pelo chamador). Sem ela, nada
// que precise de aleatoriedade acontece — nunca ha fallback fraco.
using RandomFn = bool (*)(void* ctx, uint8_t* out, size_t n);

struct Saved {
    bool used = false;
    uint8_t addr[6] = {};
    char name[40] = {};
    uint8_t key[16] = {};  // em claro SO na RAM; no store vai selada
    uint8_t key_type = 0;
    bool auto_connect = true;
    uint32_t last_seen_ms = 0;
    uint8_t salt[16] = {};   // sal HKDF aleatorio por gravacao (v2)
    uint8_t nonce[12] = {};  // nonce ChaCha aleatorio por gravacao (v2)
};

class SavedDevices {
public:
    // Liga a wrap key (32 B) vinda do coordenador. Recusa nula ou
    // toda-zero (sem segredo). Ver "ORIGEM DA WRAP KEY" no cabecalho:
    // nunca MAC/serial/identificador publico.
    bool bind_wrap_key(const uint8_t key[32]) {
        if (!key) return false;
        bool any = false;
        for (int i = 0; i < 32; ++i) if (key[i] != 0) { any = true; break; }
        if (!any) return false;
        for (int i = 0; i < 32; ++i) wrap_[i] = key[i];
        has_wrap_ = true;
        return true;
    }
    bool has_wrap_key() const { return has_wrap_; }
    void bind_store(persist::SilentPersistStore* store) { store_ = store; }
    // Fonte de entropia para sal/nonce por gravacao. Sem ela, save()
    // e set_auto_connect() recusam.
    void set_entropy(RandomFn fn, void* ctx) { random_fn_ = fn; random_ctx_ = ctx; }
    const char* last_error() const { return error_; }
    int count() const {
        int n = 0;
        for (int i = 0; i < MAX_SAVED_BT; ++i) if (entries_[i].used) ++n;
        return n;
    }
    int corrupt_count() const { return corrupt_; }
    const Saved& entry(int i) const {
        static const Saved empty{};
        if (i < 0 || i >= MAX_SAVED_BT) return empty;
        return entries_[i];
    }
    bool has(const uint8_t addr[6]) const { return find(addr) >= 0; }

    // Guarda (ou atualiza) um dispositivo pareado. Exige wrap key e
    // fonte de entropia. Atomico (C1 P2-2): se a persistencia falhar,
    // o blob e removido e a RAM volta ao estado anterior; `last_error()`
    // diz o motivo. Re-gravar gera sal/nonce novos (nunca reusa selo).
    bool save(const uint8_t addr[6], const char* name, const uint8_t key[16],
              uint8_t key_type, bool auto_connect, uint32_t now_ms) {
        if (!addr || !key) return fail("endereco ou chave invalidos");
        if (!has_wrap_) return fail("sem wrap key: link key nao persistida em claro");
        int i = find(addr);
        if (i < 0) {
            for (int k = 0; k < MAX_SAVED_BT; ++k) if (!entries_[k].used) { i = k; break; }
            if (i < 0) return fail("tabela de pareados cheia (8)");
        }
        Saved old = entries_[i];  // instantaneo para rollback (chave zerada ao sair)
        Saved& e = entries_[i];
        uint8_t salt[16], nonce[12];
        if (!random_fill(salt, sizeof(salt)) || !random_fill(nonce, sizeof(nonce))) {
            secure_zero(old.key, sizeof(old.key));
            return fail("sem fonte de entropia: sal/nonce aleatorios indisponiveis");
        }
        secure_zero(e.key, sizeof(e.key));  // zera resto anterior antes de trocar
        for (int k = 0; k < 6; ++k) e.addr[k] = addr[k];
        kstd::strcpy_safe(e.name, name ? name : "", sizeof(e.name));
        for (int k = 0; k < 16; ++k) e.key[k] = key[k];
        e.key_type = key_type;
        e.auto_connect = auto_connect;
        e.last_seen_ms = now_ms;
        for (int k = 0; k < 16; ++k) e.salt[k] = salt[k];
        for (int k = 0; k < 12; ++k) e.nonce[k] = nonce[k];
        e.used = true;
        secure_zero(salt, sizeof(salt));
        secure_zero(nonce, sizeof(nonce));
        if (!store_) {
            secure_zero(old.key, sizeof(old.key));
            return true;  // so memoria (sem store ligado)
        }
        uint8_t blob[BLOB_LEN];
        pack(e, blob);
        char skey[32];
        store_key(addr, skey, sizeof(skey));
        if (!store_->put_silent(skey, blob, sizeof(blob), now_ms)) {
            entries_[i] = old;
            secure_zero(old.key, sizeof(old.key));
            return fail("falha ao persistir pareado");
        }
        if (!write_index(now_ms)) {
            store_->remove_silent(skey, now_ms);  // rollback: sem blob orfao
            entries_[i] = old;
            secure_zero(old.key, sizeof(old.key));
            return fail("falha ao persistir indice de pareados");
        }
        secure_zero(old.key, sizeof(old.key));
        return true;
    }

    // Carrega um dispositivo do store (dessela a link key). false
    // quando nao existe, o blob e invalido ou o tag nao confere.
    // NUNCA destroi a entrada valida que esta na RAM por falha de
    // disco (C1 P2-2): blob corrompido so e contado e recusado.
    bool load(const uint8_t addr[6]) {
        if (!addr || !store_) return false;
        char skey[32];
        store_key(addr, skey, sizeof(skey));
        uint8_t blob[BLOB_LEN];
        size_t got = 0;
        if (!store_->get(skey, blob, sizeof(blob), got)) return false;
        Saved e{};
        if (!unpack(blob, got, e)) {
            ++corrupt_;
            return fail("registro de pareado invalido");
        }
        if (!has_wrap_) return fail("sem wrap key: nao e possivel desselar a link key");
        uint8_t dkey[32];
        derive_key(addr, e.salt, dkey);
        if (!crypto::ChaChaPoly::open(dkey, e.nonce, addr, 6, blob + OFF_CT,
                                      (OFF_TAG - OFF_CT) + 16, e.key)) {
            secure_zero(dkey, sizeof(dkey));
            ++corrupt_;
            return fail("tag do pareado nao confere (corrompido/trocado)");
        }
        secure_zero(dkey, sizeof(dkey));
        int i = find(addr);
        if (i < 0) {
            for (int k = 0; k < MAX_SAVED_BT; ++k) if (!entries_[k].used) { i = k; break; }
            if (i < 0) return fail("tabela de pareados cheia (8)");
        }
        entries_[i] = e;
        return true;
    }

    // Le o indice e carrega todos os pareados persistidos.
    int load_index() {
        if (!store_) return 0;
        uint8_t idx[1 + 6 * MAX_SAVED_BT];
        size_t got = 0;
        if (!store_->get("bt.index", idx, sizeof(idx), got)) return 0;
        if (got < 1 || idx[0] > MAX_SAVED_BT) return 0;
        int n = 0;
        for (int i = 0; i < idx[0]; ++i) {
            if (1 + 6 * i + 6 > static_cast<int>(got)) break;
            if (load(idx + 1 + 6 * i)) ++n;
        }
        return n;
    }

    // Devolve a link key em claro (RAM) para responder Link Key Request.
    bool key_for(const uint8_t addr[6], uint8_t out[16]) const {
        int i = find(addr);
        if (i < 0 || !out) return false;
        for (int k = 0; k < 16; ++k) out[k] = entries_[i].key[k];
        return true;
    }

    // Liga/desliga "conectar automaticamente": re-sela o registro com
    // sal/nonce NOVOS (nunca reescreve o mesmo selo). So confirma na
    // RAM quando a persistencia conseguiu; sem entropia, recusa.
    bool set_auto_connect(const uint8_t addr[6], bool on, uint32_t now_ms) {
        int i = find(addr);
        if (i < 0) return false;
        Saved tmp = entries_[i];
        tmp.auto_connect = on;
        if (!random_fill(tmp.salt, sizeof(tmp.salt)) ||
            !random_fill(tmp.nonce, sizeof(tmp.nonce)))
            return false;
        if (store_) {
            uint8_t blob[BLOB_LEN];
            pack(tmp, blob);
            char skey[32];
            store_key(addr, skey, sizeof(skey));
            if (!store_->put_silent(skey, blob, sizeof(blob), now_ms)) return false;
        }
        entries_[i] = tmp;
        return true;
    }

    void touch(const uint8_t addr[6], uint32_t now_ms) {
        int i = find(addr);
        if (i >= 0) entries_[i].last_seen_ms = now_ms;
    }

    // Esquece: zera a chave na RAM, sobrescreve o slot persistido com
    // zeros ANTES de remover (o remove_silent sozinho nao zera os
    // bytes) e atualiza o indice. Limpa tambem orfaos: blob no store
    // sem entrada na RAM (C1 P2-2). Devolve false quando nao havia
    // nada para esquecer (nem RAM nem store).
    bool forget(const uint8_t addr[6], uint32_t now_ms) {
        if (!addr) return false;
        bool had_ram = find(addr) >= 0;
        if (had_ram) drop(addr);
        bool had_store = false;
        if (store_) {
            char skey[32];
            store_key(addr, skey, sizeof(skey));
            uint8_t probe[BLOB_LEN];
            size_t got = 0;
            had_store = store_->get(skey, probe, sizeof(probe), got) && got > 0;
            if (had_store) {
                uint8_t zeros[BLOB_LEN] = {};
                store_->put_silent(skey, zeros, sizeof(zeros), now_ms);  // sobrescreve o selo
                store_->remove_silent(skey, now_ms);
            }
            if (had_ram || had_store) write_index(now_ms);
        }
        return had_ram || had_store;
    }
    void forget_all(uint32_t now_ms) {
        // Instantaneo do indice ANTES de esquecer (o primeiro forget
        // reescreve o indice a partir da RAM e os orfaos sumiriam dele).
        uint8_t idx[1 + 6 * MAX_SAVED_BT] = {};
        size_t got = 0;
        int nidx = 0;
        if (store_ && store_->get("bt.index", idx, sizeof(idx), got) && got >= 1 &&
            idx[0] <= MAX_SAVED_BT)
            nidx = idx[0];
        for (int i = 0; i < MAX_SAVED_BT; ++i) {
            if (!entries_[i].used) continue;
            uint8_t a[6];
            for (int k = 0; k < 6; ++k) a[k] = entries_[i].addr[k];
            forget(a, now_ms);
        }
        for (int i = 0; i < nidx; ++i) {
            if (1 + 6 * i + 6 > static_cast<int>(got)) break;
            forget(idx + 1 + 6 * i, now_ms);  // orfaos do indice
        }
    }

    // Proximo candidato a reconexao automatica: o pareado com
    // auto_connect e `last_seen_ms` mais recente, fora da lista de
    // ignorados (ex.: ja conectados). false quando nao ha candidato.
    bool auto_reconnect_candidate(const uint8_t skip[][6], int nskip, uint8_t out[6]) const {
        int best = -1;
        for (int i = 0; i < MAX_SAVED_BT; ++i) {
            if (!entries_[i].used || !entries_[i].auto_connect) continue;
            bool skipped = false;
            for (int j = 0; j < nskip; ++j) {
                bool eq = true;
                for (int k = 0; k < 6; ++k) if (skip[j][k] != entries_[i].addr[k]) eq = false;
                if (eq) { skipped = true; break; }
            }
            if (skipped) continue;
            if (best < 0 || entries_[i].last_seen_ms > entries_[best].last_seen_ms) best = i;
        }
        if (best < 0 || !out) return false;
        for (int k = 0; k < 6; ++k) out[k] = entries_[best].addr[k];
        return true;
    }

    // Descricao segura para log/UI: endereco + nome + auto. NUNCA a chave.
    static void describe(const Saved& e, char* buf, size_t cap) {
        if (!buf || cap == 0) return;
        buf[0] = 0;
        char addr[18];
        format_addr(e.addr, addr);
        kstd::strcpy_safe(buf, addr, cap);
        if (e.name[0]) {
            kstd::strcat_safe(buf, " ", cap);
            kstd::strcat_safe(buf, e.name, cap);
        }
        kstd::strcat_safe(buf, e.auto_connect ? " (auto)" : " (manual)", cap);
    }

    static void format_addr(const uint8_t a[6], char out[18]) {
        static const char hx[] = "0123456789ABCDEF";
        int p = 0;
        for (int i = 5; i >= 0; --i) {
            out[p++] = hx[a[i] >> 4];
            out[p++] = hx[a[i] & 0x0F];
            if (i > 0) out[p++] = ':';
        }
        out[p] = 0;
    }

private:
    int find(const uint8_t addr[6]) const {
        if (!addr) return -1;
        for (int i = 0; i < MAX_SAVED_BT; ++i) {
            if (!entries_[i].used) continue;
            bool eq = true;
            for (int k = 0; k < 6; ++k) if (entries_[i].addr[k] != addr[k]) eq = false;
            if (eq) return i;
        }
        return -1;
    }
    void drop(const uint8_t addr[6]) {
        int i = find(addr);
        if (i < 0) return;
        secure_zero(entries_[i].key, sizeof(entries_[i].key));
        entries_[i] = Saved{};
    }
    bool fail(const char* msg) {
        kstd::strcpy_safe(error_, msg, sizeof(error_));
        return false;
    }
    bool random_fill(uint8_t* out, size_t n) {
        if (!random_fn_ || !out) return false;
        return random_fn_(random_ctx_, out, n);
    }
    // Chave por registro (v2): HKDF-SHA256 (RFC 5869) — extract com o
    // sal aleatorio do registro e a wrap key; expand com o dominio v2
    // e o endereco. Nunca SHA-256 direto, nunca sal fixo.
    void derive_key(const uint8_t addr[6], const uint8_t salt[16], uint8_t out[32]) const {
        uint8_t prk[32];
        crypto::hkdf_extract<crypto::Sha256>(salt, 16, wrap_, 32, prk);
        uint8_t info[21 + 6];
        static const char kDom[] = "giraos-bt-linkkey-v2";
        for (size_t k = 0; k < 21; ++k) info[k] = static_cast<uint8_t>(kDom[k]);
        for (int k = 0; k < 6; ++k) info[21 + k] = addr[k];
        if (!crypto::hkdf_expand<crypto::Sha256>(prk, 32, info, sizeof(info), out, 32))
            secure_zero(out, 32);
        secure_zero(prk, sizeof(prk));
    }
    // Empacota o registro v2: sela a chave com o sal/nonce do registro.
    void pack(const Saved& e, uint8_t blob[BLOB_LEN]) const {
        blob[0] = 2;  // versao
        for (int k = 0; k < 6; ++k) blob[1 + k] = e.addr[k];
        for (int k = 0; k < 40; ++k) blob[7 + k] = static_cast<uint8_t>(e.name[k]);
        blob[47] = e.key_type;
        blob[48] = e.auto_connect ? 1 : 0;
        blob[49] = static_cast<uint8_t>(e.last_seen_ms & 0xFFu);
        blob[50] = static_cast<uint8_t>((e.last_seen_ms >> 8) & 0xFFu);
        blob[51] = static_cast<uint8_t>((e.last_seen_ms >> 16) & 0xFFu);
        blob[52] = static_cast<uint8_t>((e.last_seen_ms >> 24) & 0xFFu);
        for (int k = 0; k < 16; ++k) blob[OFF_SALT + k] = e.salt[k];
        for (int k = 0; k < 12; ++k) blob[OFF_NONCE + k] = e.nonce[k];
        uint8_t dkey[32];
        derive_key(e.addr, e.salt, dkey);
        crypto::ChaChaPoly::seal(dkey, e.nonce, e.addr, 6, e.key, 16, blob + OFF_CT);
        secure_zero(dkey, sizeof(dkey));
    }
    // Desempacota o cabecalho v2; a chave so e desselada em load().
    // Recusa qualquer versao diferente de 2 (v1: nonce fixo + KDF de
    // um SHA-256 — o pareamento precisa ser refeito).
    static bool unpack(const uint8_t* blob, size_t n, Saved& out) {
        out = Saved{};
        if (!blob || n != BLOB_LEN || blob[0] != 2) return false;
        for (int k = 0; k < 6; ++k) out.addr[k] = blob[1 + k];
        for (int k = 0; k < 40; ++k) out.name[k] = static_cast<char>(blob[7 + k]);
        out.name[39] = 0;
        out.key_type = blob[47];
        out.auto_connect = blob[48] != 0;
        out.last_seen_ms = static_cast<uint32_t>(blob[49]) |
                           (static_cast<uint32_t>(blob[50]) << 8) |
                           (static_cast<uint32_t>(blob[51]) << 16) |
                           (static_cast<uint32_t>(blob[52]) << 24);
        for (int k = 0; k < 16; ++k) out.salt[k] = blob[OFF_SALT + k];
        for (int k = 0; k < 12; ++k) out.nonce[k] = blob[OFF_NONCE + k];
        out.used = true;
        return true;
    }
    static void store_key(const uint8_t addr[6], char* out, size_t cap) {
        static const char hx[] = "0123456789ABCDEF";
        if (!out || cap < 16) { if (out && cap) out[0] = 0; return; }
        out[0] = 'b'; out[1] = 't'; out[2] = '.';
        int p = 3;
        for (int i = 5; i >= 0; --i) {
            out[p++] = hx[addr[i] >> 4];
            out[p++] = hx[addr[i] & 0x0F];
        }
        out[p] = 0;
    }
    bool write_index(uint32_t now_ms) {
        if (!store_) return false;
        uint8_t idx[1 + 6 * MAX_SAVED_BT] = {};
        int n = 0;
        for (int i = 0; i < MAX_SAVED_BT; ++i) {
            if (!entries_[i].used) continue;
            for (int k = 0; k < 6; ++k) idx[1 + 6 * n + k] = entries_[i].addr[k];
            ++n;
        }
        idx[0] = static_cast<uint8_t>(n);
        return store_->put_silent("bt.index", idx, static_cast<size_t>(1 + 6 * n), now_ms);
    }

    Saved entries_[MAX_SAVED_BT]{};
    uint8_t wrap_[32] = {};
    bool has_wrap_ = false;
    persist::SilentPersistStore* store_ = nullptr;
    RandomFn random_fn_ = nullptr;
    void* random_ctx_ = nullptr;
    int corrupt_ = 0;
    char error_[96] = "";
};

}  // namespace btsaved
