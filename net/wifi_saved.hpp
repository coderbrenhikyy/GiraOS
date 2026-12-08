#pragma once
// GiraOS Elite v4.4 — Redes Wi-Fi salvas com senha CIFRADA em repouso
// (frente Wi-Fi/Bluetooth, 2026-12-08; formato WFS2 + chave amarrada a
// senha da conta desde a correcao dos achados dos criticos, 2026-12-08).
//
// O QUE ESTE ARQUIVO FAZ
//   Armazena redes Wi-Fi salvas (SSID, seguranca, auto-reconnect,
//   "conectar automaticamente" por rede, rede oculta) com a senha
//   cifrada em repouso com cifra AUTENTICADA — nunca em claro no disco,
//   nunca em log. A senha so existe decifrada em memoria volatil, no
//   instante do uso, e e zerada com secure_zero logo depois.
//
// CRIPTOGRAFIA (tudo reaproveitado do que ja existe na arvore; nada novo
// inventado aqui):
//   - Cifra: AES-256-GCM (crypto::AesGcm, kernel/crypto/aes.hpp, FIPS 197
//     + NIST SP 800-38D). Tag de 16 bytes: qualquer adulteracao do
//     registro (ciphertext, SSID ou metadados) faz a abertura falhar.
//   - Chave do cofre: PBKDF2-HMAC-SHA256 (pbkdf2::sha256,
//     kernel/crypto/pbkdf2.hpp, RFC 8018), 310.000 iteracoes por padrao
//     (mesmo padrao da senha da conta do instalador, OWASP 2023/2026),
//     derivada da SENHA/PIN DA CONTA DO USUARIO (a mesma senha criada
//     pelo instalador e verificada na tela de bloqueio contra
//     `cfg_pw`, include/boot_info.hpp:249, via pbkdf2::verify) + sal de
//     16 bytes guardado em "wifi.vault.salt". O chamador entrega a
//     senha digitada em unlock_with_password() / unlock().
//   - Nonce: 12 bytes frescos por gravacao, da fonte de entropia
//     registrada em set_entropy(). Sem fonte de entropia, save() e
//     unlock() (na primeira vez) RECUSAM — nunca ha fallback fraco
//     silencioso.
//   - AAD: "GiraOS-WiFi-v2" + TODOS os campos do cabecalho do registro
//     (versao, flags, security, priority, ssid_len) + SSID. Adulterar
//     qualquer metadado (ex.: ligar auto_connect, trocar a seguranca
//     ou a prioridade) faz o GCM falhar.
//   - Verificador: HMAC-SHA256(chave do cofre, dominio || sal),
//     guardado em "wifi.vault.verify". unlock() com senha errada FALHA
//     explicitamente (nunca retorna true para depois esvaziar o cofre
//     em silencio). O sal NUNCA e recriado quando ja existe registro:
//     sal corrompido/truncado com registros presentes recusa o unlock
//     em vez de destruir o cofre.
//
// MODELO DE AMEACA (honesto, sem prometer o que nao existe):
//   A chave do cofre deriva da senha/PIN da conta do usuario — um
//   segredo que NAO esta no disco nem no ar. Quem ler o disco sem a
//   senha nao abre nenhum registro (o sal e publico por desenho do
//   PBKDF2; a protecao vem das 310.000 iteracoes + da entropia da
//   senha). LIMITACAO HONESTA: o cofre so e tao forte quanto a senha
//   da conta — um PIN curto (4 digitos) pode ser quebrado offline por
//   forca bruta; contas sem senha NAO tem cofre (fail-closed: sem
//   senha digitada, unlock()/save()/reveal() recusam; ver
//   unlock_with_password()). Nao ha TPM nem elemento seguro nesta
//   versao.
//   REGISTROS LEGADOS (formato WFS1, ate 2026-12-08): a chave derivava
//   do MAC da placa Wi-Fi — um identificador PUBLICO (transmitido em
//   claro em todo probe request/beacon/quadro), ou seja, protecao
//   contra roubo de disco ~zero. Registros WFS1 NAO sao abertos por
//   este cofre: contam em legacy_count() e sao recusados. Migracao:
//   migrate_legacy(segredo MAC antigo, senha nova) re-cifra cada
//   registro legado como WFS2 com a chave da senha; sem o segredo
//   antigo, o usuario precisa salvar a rede de novo (digitar a senha
//   do Wi-Fi uma vez). Nenhuma afirmacao de "protecao contra roubo de
//   disco" vale para registros WFS1 — eles eram, na pratica,
//   ofuscacao com chave publica.
//
// PERSISTENCIA
//   Backend generico por ponteiros de funcao (sem virtual). O adaptador
//   backend_for() liga persist::SilentPersistStore (kernel/
//   persist_journal.hpp). Chaves: "wifi.vault.salt",
//   "wifi.vault.verify" e slots fixos "wifi.saved.00".."wifi.saved.15"
//   (sem indice separado: o load varre os 16 slots). Cada registro tem
//   no maximo 135 bytes (limite do store: 256). O SSID fica em claro
//   no registro — ele ja e difundido em claro pela propria rede
//   (beacon); so a SENHA e segredo.
//   forget(): sobrescreve o slot com zeros e so depois remove — o
//   remove_silent() sozinho marca a entrada como nao usada sem zerar o
//   valor. LIMITACAO HONESTA: o WAL/jornal do persist store pode reter
//   copias antigas do registro cifrado em setores ja gravados; o que
//   some e a entrada ativa e a senha em memoria.
//
// COORDENACAO COM O DRIVER (outro agente esta em wifi_qca95xx_pcie.hpp)
//   e COM O LOGIN (tela de bloqueio / desktop):
//   - O login DEVE chamar unlock_with_password() com a senha digitada
//     pelo usuario ao destravar a sessao (a mesma senha verificada
//     contra cfg_pw); sem ela, o cofre fica trancado e save()/reveal()
//     recusam (fail-closed). Conta sem senha => cofre sempre trancado.
//   - O driver chama save() no connect (com save=true) e reveal() no
//     reconnect_auto; reveal() entrega a senha e o chamador DEVE
//     zera-la (secure_zero) apos derivar a PMK. As assinaturas
//     save()/reveal()/unlock()/is_unlocked() sao o contrato com o
//     driver e nao mudam.
//   - O driver mantem SavedProfile (senha em claro em RAM) apenas
//     durante a conexao: quem implementar connect() deve gravar a
//     senha AQUI (save()) em vez de persistir "wifi.<ssid>" em claro,
//     e chamar forget() daqui ao esquecer.
//
// Freestanding: so "../include/types.hpp" e os headers de cripto acima.

#include "../include/types.hpp"
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/pbkdf2.hpp"
#include "../kernel/persist_journal.hpp"
#include "wifi_qca95xx_pcie.hpp"

namespace wifi_saved {

inline constexpr size_t   MAX_NETWORKS   = 16u;
inline constexpr size_t   MAX_PASSPHRASE = 63u;  // limite WPA2/WPA3-PSK
inline constexpr size_t   VAULT_KEY_LEN  = 32u;  // AES-256
inline constexpr size_t   VAULT_SALT_LEN = 16u;
inline constexpr size_t   NONCE_LEN      = 12u;  // GCM
inline constexpr size_t   TAG_LEN        = 16u;  // GCM
inline constexpr uint32_t VAULT_ITER_DEFAULT = pbkdf2::DEFAULT_ITER; // 310.000
inline constexpr uint32_t VAULT_ITER_MIN     = 1000u;

// Dominio da derivacao da chave do cofre (separa este uso de qualquer
// outro PBKDF2 da arvore). Desde o formato WFS2, o segredo entregue em
// unlock() e a SENHA/PIN DA CONTA DO USUARIO (nunca o MAC — ver o
// modelo de ameaca no topo). O dominio v1 abaixo so existe para a
// migracao de registros legados (migrate_legacy()).
inline constexpr char VAULT_DOMAIN[] = "GiraOS-WiFi-Vault-v1";   // LEGADO (chave de MAC)
inline constexpr char VAULT_DOMAIN_V2[] = "GiraOS-WiFi-Vault-v2"; // chave da senha da conta
inline constexpr char VAULT_VERIFY_DOMAIN[] = "GiraOS-WiFi-verify-v2";
inline constexpr char VAULT_SALT_KEY[] = "wifi.vault.salt";
inline constexpr char VAULT_VERIFY_KEY[] = "wifi.vault.verify";

// ---- Backend de persistencia (ponteiros de funcao, sem virtual) -------
struct StoreBackend {
    void* ctx = nullptr;
    // put/get/remove. get devolve false se a chave nao existe; out_len
    // recebe o tamanho lido. Remocao de chave inexistente: false.
    bool (*put)(void* ctx, const char* key, const uint8_t* data, size_t len, uint32_t now_ms) = nullptr;
    bool (*get)(void* ctx, const char* key, uint8_t* out, size_t cap, size_t* out_len) = nullptr;
    bool (*remove)(void* ctx, const char* key, uint32_t now_ms) = nullptr;
};

namespace detail {
inline bool persist_put(void* ctx, const char* key, const uint8_t* data, size_t len, uint32_t now_ms) {
    auto* s = static_cast<persist::SilentPersistStore*>(ctx);
    return s && s->put_silent(key, data, len, now_ms);
}
inline bool persist_get(void* ctx, const char* key, uint8_t* out, size_t cap, size_t* out_len) {
    auto* s = static_cast<persist::SilentPersistStore*>(ctx);
    if (!s || !out_len) return false;
    size_t n = 0;
    if (!s->get(key, out, cap, n)) return false;
    *out_len = n;
    return true;
}
inline bool persist_remove(void* ctx, const char* key, uint32_t now_ms) {
    auto* s = static_cast<persist::SilentPersistStore*>(ctx);
    return s && s->remove_silent(key, now_ms);
}
} // namespace detail

// Adaptador pronto para o store de persistencia silenciosa do kernel.
inline StoreBackend backend_for(persist::SilentPersistStore* store) {
    StoreBackend b{};
    b.ctx = store;
    b.put = &detail::persist_put;
    b.get = &detail::persist_get;
    b.remove = &detail::persist_remove;
    return b;
}

// Fonte de entropia (producao: crypto::Rng do kernel — ver o thunk de
// exemplo no comentario de set_entropy; host/teste: PRNG deterministico
// entregue pelo chamador). Sem ela, nada que precise de aleatoriedade
// acontece.
using RandomFn = bool (*)(void* ctx, uint8_t* out, size_t n);

struct SavedEntry {
    bool     used = false;
    uint8_t  slot = 0;               // 0..15 (chave "wifi.saved.NN")
    char     ssid[33]{};            // em claro (beacon ja o expoe)
    wifi_qca95xx::Security security = wifi_qca95xx::Security::WPA2_PSK;
    bool     auto_connect = true;   // "conectar automaticamente"
    bool     hidden = false;        // rede oculta (SSID digitado)
    uint8_t  priority = 0;          // 0 = preferida; desempate: slot
};

class WifiSavedStore {
public:
    static constexpr size_t RECORD_LEN = 135u; // ver layout em seal_record()

    void bind(const StoreBackend& backend) { backend_ = backend; }

    // Producao (kernel/crypto/random.hpp):
    //   static bool rng_fill(void* ctx, uint8_t* out, size_t n) {
    //       return static_cast<crypto::Rng*>(ctx)->fill_long_term_key(out, n);
    //   }
    //   store.set_entropy(&rng_fill, &rng);   // exige forca HARDWARE
    void set_entropy(RandomFn fn, void* ctx) { random_fn_ = fn; random_ctx_ = ctx; }

    bool bound() const { return backend_.put && backend_.get && backend_.remove; }
    bool unlocked() const { return unlocked_; }

    // Deriva a chave do cofre do segredo entregue. Na primeira vez
    // cria e persiste o sal do cofre (precisa de entropia). iter=0 usa
    // VAULT_ITER_DEFAULT; testes passam iter pequeno (ex.: 1000).
    // SEGREDO (contrato de producao): a SENHA/PIN DA CONTA do usuario,
    // digitada no login/tela de bloqueio — ver unlock_with_password().
    // NUNCA passe o MAC ou outro identificador publico: registros
    // cifrados com chave de MAC (formato WFS1) sao legados e recusados.
    // Fail-closed: sal corrompido com registros presentes NAO e
    // recriado (o unlock recusa); senha errada FALHA explicitamente
    // (o verificador HMAC nao confere) em vez de retornar true com o
    // cofre vazio; cofre legado sem verificador recusa o unlock e
    // marca legacy_pending() (migrar com migrate_legacy()).
    bool unlock(const uint8_t* user_secret, size_t secret_len, uint32_t iter = 0) {
        if (!bound() || !user_secret || secret_len == 0) return false;
        if (iter == 0) iter = VAULT_ITER_DEFAULT;
        if (iter < VAULT_ITER_MIN) return false;
        uint8_t salt[VAULT_SALT_LEN]{};
        size_t salt_len = 0;
        const bool have_salt =
            backend_.get(backend_.ctx, VAULT_SALT_KEY, salt, sizeof(salt), &salt_len) &&
            salt_len == VAULT_SALT_LEN;
        if (!have_salt) {
            // P2-8: nunca recriar o sal se ja existe registro — um sal
            // truncado pelo atacante (ou por corrupcao) destruiria o
            // cofre em silencio. Sem registros, e cofre novo: criar.
            if (any_record_present()) {
                crypto::secure_zero(salt, sizeof(salt));
                return false;
            }
            if (!random_fn_ || !random_fn_(random_ctx_, salt, sizeof(salt))) return false;
            if (!backend_.put(backend_.ctx, VAULT_SALT_KEY, salt, sizeof(salt), 0u)) {
                crypto::secure_zero(salt, sizeof(salt));
                return false;
            }
        }
        uint8_t key[VAULT_KEY_LEN]{};
        derive_key(user_secret, secret_len, VAULT_DOMAIN_V2, salt, iter, key);
        uint8_t want_verify[32]{};
        compute_verify(key, salt, want_verify);
        uint8_t stored_verify[32]{};
        size_t verify_len = 0;
        const bool have_verify =
            backend_.get(backend_.ctx, VAULT_VERIFY_KEY, stored_verify, sizeof(stored_verify), &verify_len) &&
            verify_len == sizeof(stored_verify);
        bool ok = false;
        if (have_verify) {
            // Senha errada => falha EXPLICITA (P2-8): nada de unlock
            // true com corrupt_count silencioso.
            ok = crypto::ct_equal(want_verify, stored_verify, sizeof(want_verify));
        } else if (any_record_present()) {
            // Cofre legado (WFS1, sem verificador): a chave nova nao
            // abre esses registros; o chamador migra com
            // migrate_legacy() ou o usuario salva as redes de novo.
            legacy_pending_ = true;
            ok = false;
        } else {
            // Cofre novo: grava o verificador desta chave.
            ok = backend_.put(backend_.ctx, VAULT_VERIFY_KEY, want_verify, sizeof(want_verify), 0u);
        }
        crypto::secure_zero(want_verify, sizeof(want_verify));
        crypto::secure_zero(stored_verify, sizeof(stored_verify));
        if (!ok) {
            crypto::secure_zero(key, sizeof(key));
            crypto::secure_zero(salt, sizeof(salt));
            unlocked_ = false;
            return false;
        }
        for (size_t i = 0; i < VAULT_KEY_LEN; ++i) vault_key_[i] = key[i];
        crypto::secure_zero(key, sizeof(key));
        crypto::secure_zero(salt, sizeof(salt));
        unlocked_ = true;
        legacy_pending_ = false;
        load_all();
        return true;
    }

    // Entrada de producao do cofre: destrava com a senha/PIN DA CONTA
    // digitada pelo usuario no login / tela de bloqueio (a mesma senha
    // verificada contra cfg_pw via pbkdf2::verify). Fail-closed: senha
    // vazia (conta sem senha) RECUSA — conta sem senha nao tem cofre,
    // e save()/reveal() seguem recusando. A senha em claro so existe
    // no buffer do chamador, no instante do login; nunca e persistida
    // nem registrada em log por este cofre.
    bool unlock_with_password(const char* password, uint32_t iter = 0) {
        if (!password || !password[0]) return false;
        return unlock(reinterpret_cast<const uint8_t*>(password), kstd::strlen(password), iter);
    }

    // Migra registros legados WFS1 (chave de MAC) para WFS2 com a chave
    // da senha da conta. Recebe o segredo legado (MAC, 6 bytes) e a
    // senha nova; re-cifra cada registro legado que abre com a chave
    // antiga, no MESMO slot, com nonce fresco. Exige ao menos 1
    // registro legado aberto com sucesso (segredo legado errado =>
    // false, nada muda) e entropia para os nonces novos. Ao final
    // grava o verificador da chave nova e deixa o cofre destravado.
    // Idempotente: slots ja migrados (WFS2) sao ignorados; uma
    // migracao parcial pode ser repetida.
    bool migrate_legacy(const uint8_t* legacy_secret, size_t legacy_len,
                        const uint8_t* new_secret, size_t new_len,
                        uint32_t iter, uint32_t now_ms) {
        if (!bound() || !legacy_secret || legacy_len == 0 || !new_secret || new_len == 0) return false;
        if (iter == 0) iter = VAULT_ITER_DEFAULT;
        if (iter < VAULT_ITER_MIN) return false;
        if (!random_fn_) return false;
        uint8_t salt[VAULT_SALT_LEN]{};
        size_t salt_len = 0;
        if (!backend_.get(backend_.ctx, VAULT_SALT_KEY, salt, sizeof(salt), &salt_len) ||
            salt_len != VAULT_SALT_LEN) {
            crypto::secure_zero(salt, sizeof(salt));
            return false;
        }
        uint8_t legacy_key[VAULT_KEY_LEN]{};
        uint8_t new_key[VAULT_KEY_LEN]{};
        derive_key(legacy_secret, legacy_len, VAULT_DOMAIN, salt, iter, legacy_key);
        derive_key(new_secret, new_len, VAULT_DOMAIN_V2, salt, iter, new_key);
        for (size_t i = 0; i < VAULT_KEY_LEN; ++i) vault_key_[i] = new_key[i];
        size_t migrated = 0;
        for (size_t s = 0; s < MAX_NETWORKS; ++s) {
            char key[16]{};
            slot_key(static_cast<uint8_t>(s), key, sizeof(key));
            uint8_t record[RECORD_LEN]{};
            size_t n = 0;
            if (!backend_.get(backend_.ctx, key, record, sizeof(record), &n) || n != RECORD_LEN) {
                crypto::secure_zero(record, sizeof(record));
                continue;
            }
            if (!is_legacy_record(record)) {
                crypto::secure_zero(record, sizeof(record));
                continue;
            }
            char ssid[33]{};
            char plain[MAX_PASSPHRASE + 1]{};
            size_t plen = 0;
            uint8_t sec = 0, flags = 0, prio = 0;
            if (!open_legacy_record(record, legacy_key, ssid, plain, sizeof(plain), plen, sec, flags, prio)) {
                crypto::secure_zero(record, sizeof(record));
                crypto::secure_zero(plain, sizeof(plain));
                continue;
            }
            crypto::secure_zero(record, sizeof(record));
            uint8_t sealed[RECORD_LEN]{};
            if (!seal_record(ssid, plain, plen,
                             static_cast<wifi_qca95xx::Security>(sec),
                             (flags & 1) != 0, (flags & 2) != 0, prio, sealed)) {
                crypto::secure_zero(plain, sizeof(plain));
                crypto::secure_zero(sealed, sizeof(sealed));
                continue;
            }
            crypto::secure_zero(plain, sizeof(plain));
            if (!backend_.put(backend_.ctx, key, sealed, sizeof(sealed), now_ms)) {
                crypto::secure_zero(sealed, sizeof(sealed));
                continue;
            }
            crypto::secure_zero(sealed, sizeof(sealed));
            ++migrated;
        }
        crypto::secure_zero(legacy_key, sizeof(legacy_key));
        if (migrated == 0) {
            crypto::secure_zero(new_key, sizeof(new_key));
            crypto::secure_zero(vault_key_, sizeof(vault_key_));
            crypto::secure_zero(salt, sizeof(salt));
            unlocked_ = false;
            return false;
        }
        uint8_t verify[32]{};
        compute_verify(new_key, salt, verify);
        const bool vok = backend_.put(backend_.ctx, VAULT_VERIFY_KEY, verify, sizeof(verify), now_ms);
        crypto::secure_zero(verify, sizeof(verify));
        crypto::secure_zero(new_key, sizeof(new_key));
        crypto::secure_zero(salt, sizeof(salt));
        if (!vok) {
            crypto::secure_zero(vault_key_, sizeof(vault_key_));
            unlocked_ = false;
            return false;
        }
        unlocked_ = true;
        legacy_pending_ = false;
        load_all();
        return true;
    }

    // Registros legados WFS1 presentes (recusados; ver legacy_pending()
    // e migrate_legacy()). Nao contam em count() nem em corrupt_().
    size_t legacy_count() const { return legacy_; }
    // true quando o ultimo unlock() recusou por haver registros sem
    // verificador (cofre legado aguardando migracao).
    bool legacy_pending() const { return legacy_pending_; }

    // Apaga a chave do cofre da memoria (as senhas nunca ficam em RAM).
    void lock() {
        crypto::secure_zero(vault_key_, sizeof(vault_key_));
        unlocked_ = false;
        for (size_t i = 0; i < MAX_NETWORKS; ++i) entries_[i] = SavedEntry{};
        corrupt_ = 0;
        legacy_ = 0;
        legacy_pending_ = false;
    }

    size_t count() const {
        size_t c = 0;
        for (size_t i = 0; i < MAX_NETWORKS; ++i) if (entries_[i].used) ++c;
        return c;
    }
    // Registros cujo GCM nao abriu (adulterados ou chave errada): sao
    // ignorados no load, nunca tratados como rede valida.
    size_t corrupt_count() const { return corrupt_; }
    const SavedEntry* list() const { return entries_; }

    const SavedEntry* find(const char* ssid) const {
        if (!ssid) return nullptr;
        for (size_t i = 0; i < MAX_NETWORKS; ++i)
            if (entries_[i].used && kstd::streq(entries_[i].ssid, ssid)) return &entries_[i];
        return nullptr;
    }
    bool contains(const char* ssid) const { return find(ssid) != nullptr; }

    // Lista os SSIDs salvos (ordem de slot; inclui auto_connect=false —
    // diferente de auto_connect_order(), que so devolve os automaticos).
    // Usado pelo driver (sync_saved_from_vault) para reconstruir a lista
    // do flyout apos o reboot sem revelar nenhuma senha.
    size_t list_ssids(char (*out)[33], size_t cap) const {
        if (!out || !cap) return 0;
        size_t n = 0;
        for (size_t i = 0; i < MAX_NETWORKS && n < cap; ++i) {
            if (!entries_[i].used) continue;
            kstd::strcpy_safe(out[n], entries_[i].ssid, 33);
            ++n;
        }
        return n;
    }
    // Flags de um perfil salvo, sem revelar a senha (para o sync do driver).
    bool entry_info(const char* ssid, int* security, bool* hidden, bool* auto_connect) const {
        const SavedEntry* e = ssid ? find(ssid) : nullptr;
        if (!e) return false;
        if (security) *security = static_cast<int>(e->security);
        if (hidden) *hidden = e->hidden;
        if (auto_connect) *auto_connect = e->auto_connect;
        return true;
    }

    // Salva (ou atualiza) uma rede. passphrase: WPA2/WPA3 8..63 caracteres;
    // rede OPEN aceita senha vazia. priority=0xFF = "ao final da ordem".
    // hidden=true: rede oculta (nunca aparece em varredura; a conexao e
    // direta pelo SSID). Devolve false sem gravar nada se invalido, sem
    // cofre destravado ou sem entropia.
    bool save(const char* ssid, const char* passphrase,
              wifi_qca95xx::Security security, bool auto_connect, bool hidden,
              uint8_t priority, uint32_t now_ms) {
        if (!unlocked_ || !ssid || !ssid[0] || kstd::strlen(ssid) > 32) return false;
        const size_t plen = passphrase ? kstd::strlen(passphrase) : 0;
        if (security == wifi_qca95xx::Security::OPEN) {
            if (plen != 0) return false;
        } else if (plen < 8 || plen > MAX_PASSPHRASE) {
            return false;
        }
        int slot = -1;
        if (const SavedEntry* e = find(ssid)) {
            slot = static_cast<int>(e->slot);
        } else {
            for (size_t i = 0; i < MAX_NETWORKS; ++i)
                if (!entries_[i].used) { slot = static_cast<int>(i); break; }
            if (slot < 0) return false; // cofre cheio (16 redes)
        }
        if (priority == 0xFF) priority = static_cast<uint8_t>(count());
        uint8_t record[RECORD_LEN]{};
        if (!seal_record(ssid, passphrase, plen, security, auto_connect, hidden, priority, record))
            return false;
        char key[16]{};
        slot_key(static_cast<uint8_t>(slot), key, sizeof(key));
        if (!backend_.put(backend_.ctx, key, record, sizeof(record), now_ms)) {
            crypto::secure_zero(record, sizeof(record));
            return false;
        }
        crypto::secure_zero(record, sizeof(record));
        SavedEntry& e = entries_[static_cast<size_t>(slot)];
        e = SavedEntry{};
        e.used = true;
        e.slot = static_cast<uint8_t>(slot);
        kstd::strcpy_safe(e.ssid, ssid, sizeof(e.ssid));
        e.security = security;
        e.auto_connect = auto_connect;
        e.hidden = hidden;
        e.priority = priority;
        return true;
    }

    // Atalho para rede oculta (mesma validacao de save()).
    bool save_hidden(const char* ssid, const char* passphrase,
                     wifi_qca95xx::Security security, bool auto_connect,
                     uint8_t priority, uint32_t now_ms) {
        return save(ssid, passphrase, security, auto_connect, true, priority, now_ms);
    }

    // Decifra a senha de uma rede salva para uso imediato (ex.: passar ao
    // driver.connect()). O chamador DEVE zerar `out` com secure_zero
    // apos o uso. Devolve o tamanho da senha ou 0 em falha.
    size_t reveal(const char* ssid, char* out, size_t cap) const {
        if (!unlocked_ || !ssid || !out || cap == 0) return 0;
        const SavedEntry* e = find(ssid);
        if (!e) return 0;
        char key[16]{};
        slot_key(e->slot, key, sizeof(key));
        uint8_t record[RECORD_LEN]{};
        size_t n = 0;
        if (!backend_.get(backend_.ctx, key, record, sizeof(record), &n) || n != RECORD_LEN) {
            crypto::secure_zero(record, sizeof(record));
            return 0;
        }
        char plain[MAX_PASSPHRASE + 1]{};
        size_t plen = 0;
        const bool ok = open_record(record, ssid, plain, sizeof(plain), plen);
        crypto::secure_zero(record, sizeof(record));
        if (!ok) {
            crypto::secure_zero(plain, sizeof(plain));
            return 0;
        }
        if (plen + 1 > cap) {
            crypto::secure_zero(plain, sizeof(plain));
            return 0;
        }
        for (size_t i = 0; i < plen; ++i) out[i] = plain[i];
        out[plen] = 0;
        crypto::secure_zero(plain, sizeof(plain));
        return plen;
    }

    // Esquecer: zera o registro em memoria, sobrescreve o slot com zeros
    // e so depois remove a chave persistente. Devolve false se a rede nao
    // estava salva.
    bool forget(const char* ssid, uint32_t now_ms) {
        if (!ssid) return false;
        const SavedEntry* e = find(ssid);
        if (!e) return false;
        const uint8_t slot = e->slot;
        char key[16]{};
        slot_key(slot, key, sizeof(key));
        uint8_t zeros[RECORD_LEN]{};
        backend_.put(backend_.ctx, key, zeros, sizeof(zeros), now_ms); // sobrescreve
        crypto::secure_zero(zeros, sizeof(zeros));
        backend_.remove(backend_.ctx, key, now_ms);
        entries_[slot] = SavedEntry{};
        return true;
    }

    bool forget_all(uint32_t now_ms) {
        bool ok = true;
        for (size_t i = 0; i < MAX_NETWORKS; ++i)
            if (entries_[i].used && !forget(entries_[i].ssid, now_ms)) ok = false;
        return ok;
    }

    // Liga/desliga "conectar automaticamente" (re-cifra o registro com a
    // mesma senha e um nonce novo; a senha nunca passa em claro por aqui
    // alem do buffer local zerado em seguida).
    bool set_auto_connect(const char* ssid, bool on, uint32_t now_ms) {
        return reseal_with(ssid, -1, on ? 1 : 0, now_ms);
    }
    bool set_priority(const char* ssid, uint8_t priority, uint32_t now_ms) {
        return reseal_with(ssid, static_cast<int>(priority), -1, now_ms);
    }

    // Ordem de preferencia do auto-reconnect no boot: SSIDs com
    // auto_connect, ordenados por (priority, slot). Inclui redes ocultas
    // (o chamador tenta conexao direta nelas apos a varredura).
    // Devolve quantos SSIDs foram escritos em out[][33].
    size_t auto_connect_order(char (*out)[33], size_t cap) const {
        const SavedEntry* order[MAX_NETWORKS]{};
        size_t n = 0;
        for (size_t i = 0; i < MAX_NETWORKS; ++i)
            if (entries_[i].used && entries_[i].auto_connect) order[n++] = &entries_[i];
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j < n; ++j)
                if (order[j]->priority < order[i]->priority ||
                    (order[j]->priority == order[i]->priority && order[j]->slot < order[i]->slot)) {
                    const SavedEntry* t = order[i]; order[i] = order[j]; order[j] = t;
                }
        size_t w = 0;
        for (size_t i = 0; i < n && w < cap; ++i, ++w)
            kstd::strcpy_safe(out[w], order[i]->ssid, 33);
        return w;
    }

    // Melhor candidata visivel na varredura, em ordem de preferencia.
    // Devolve nullptr se nenhuma rede salva com auto_connect esta visivel.
    // Redes ocultas nunca estao na varredura: use auto_connect_order().
    const SavedEntry* pick_visible(const char* const* visible_ssids, size_t n_visible) const {
        if (!visible_ssids) return nullptr;
        char order[MAX_NETWORKS][33]{};
        const size_t n = auto_connect_order(order, MAX_NETWORKS);
        for (size_t i = 0; i < n; ++i) {
            const SavedEntry* e = find(order[i]);
            if (!e || e->hidden) continue;
            for (size_t v = 0; v < n_visible; ++v)
                if (visible_ssids[v] && kstd::streq(order[i], visible_ssids[v])) return e;
        }
        return nullptr;
    }

    // (Re)le os 16 slots do backend e abre cada registro com a chave do
    // cofre. Registros adulterados contam em corrupt_ e sao ignorados;
    // registros legados WFS1 contam em legacy_ e sao recusados (nunca
    // tratados como rede valida).
    void load_all() {
        for (size_t i = 0; i < MAX_NETWORKS; ++i) entries_[i] = SavedEntry{};
        corrupt_ = 0;
        legacy_ = 0;
        if (!unlocked_) return;
        for (size_t s = 0; s < MAX_NETWORKS; ++s) {
            char key[16]{};
            slot_key(static_cast<uint8_t>(s), key, sizeof(key));
            uint8_t record[RECORD_LEN]{};
            size_t n = 0;
            if (!backend_.get(backend_.ctx, key, record, sizeof(record), &n) || n != RECORD_LEN) {
                crypto::secure_zero(record, sizeof(record));
                continue;
            }
            if (is_legacy_record(record)) {
                ++legacy_;
                crypto::secure_zero(record, sizeof(record));
                continue;
            }
            SavedEntry e{};
            if (!parse_record(record, static_cast<uint8_t>(s), e)) {
                ++corrupt_;
                crypto::secure_zero(record, sizeof(record));
                continue;
            }
            crypto::secure_zero(record, sizeof(record));
            entries_[s] = e;
        }
    }

private:
    static void slot_key(uint8_t slot, char* out, size_t cap) {
        kstd::strcpy_safe(out, "wifi.saved.", cap);
        char d[3]{};
        d[0] = static_cast<char>('0' + (slot / 10));
        d[1] = static_cast<char>('0' + (slot % 10));
        kstd::strcat_safe(out, d, cap);
    }

    // Layout do registro (135 bytes, offsets fixos, sem padding implicito):
    //   0..3   "WFS2"            4   versao=2
    //   5      flags (bit0 auto_connect, bit1 hidden)
    //   6      security          7   priority
    //   8      ssid_len          9..40  ssid (32, sem NUL)
    //   41..52 nonce GCM (12)    53..54 ct_len (u16 LE)
    //   55..118 ciphertext (<=64) 119..134 tag GCM (16)
    // Formato WFS1 (ate 2026-12-08) e LEGADO: magic "WFS1", versao=1,
    // AAD "GiraOS-WiFi-v1"+SSID (sem os metadados) e chave de MAC.
    // Registros WFS1 nunca sao abertos aqui (ver is_legacy_record()).
    static constexpr size_t OFF_MAGIC = 0, OFF_VER = 4, OFF_FLAGS = 5, OFF_SEC = 6;
    static constexpr size_t OFF_PRIO = 7, OFF_SSIDLEN = 8, OFF_SSID = 9, OFF_NONCE = 41;
    static constexpr size_t OFF_CTLEN = 53, OFF_CT = 55, OFF_TAG = 119;

    // AAD do formato WFS2: prefixo + TODOS os campos do cabecalho
    // (versao, flags, security, priority, ssid_len) + SSID. Qualquer
    // metadado adulterado faz o GCM falhar (P1-5).
    void aad_for_record(const uint8_t* record, const char* ssid, uint8_t* aad, size_t& aad_len) const {
        static constexpr char PREFIX[] = "GiraOS-WiFi-v2";
        aad_len = 0;
        for (size_t i = 0; PREFIX[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(PREFIX[i]);
        aad[aad_len++] = record[OFF_VER];
        aad[aad_len++] = record[OFF_FLAGS];
        aad[aad_len++] = record[OFF_SEC];
        aad[aad_len++] = record[OFF_PRIO];
        aad[aad_len++] = record[OFF_SSIDLEN];
        for (size_t i = 0; ssid[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(ssid[i]);
    }

    bool seal_record(const char* ssid, const char* passphrase, size_t plen,
                     wifi_qca95xx::Security security, bool auto_connect, bool hidden,
                     uint8_t priority, uint8_t* record) {
        if (!random_fn_) return false;
        uint8_t nonce[NONCE_LEN]{};
        if (!random_fn_(random_ctx_, nonce, sizeof(nonce))) return false;
        // Cabecalho primeiro: o AAD cobre todos os seus campos.
        record[0] = 'W'; record[1] = 'F'; record[2] = 'S'; record[3] = '2';
        record[OFF_VER] = 2;
        record[OFF_FLAGS] = static_cast<uint8_t>((auto_connect ? 1 : 0) | (hidden ? 2 : 0));
        record[OFF_SEC] = static_cast<uint8_t>(security);
        record[OFF_PRIO] = priority;
        const size_t slen = kstd::strlen(ssid);
        record[OFF_SSIDLEN] = static_cast<uint8_t>(slen);
        for (size_t i = 0; i < slen; ++i) record[OFF_SSID + i] = static_cast<uint8_t>(ssid[i]);
        uint8_t aad[14 + 5 + 32]{};
        size_t aad_len = 0;
        aad_for_record(record, ssid, aad, aad_len);
        uint8_t sealed[MAX_PASSPHRASE + TAG_LEN]{};
        if (!crypto::AesGcm::seal(vault_key_, VAULT_KEY_LEN, nonce,
                                  aad, aad_len,
                                  reinterpret_cast<const uint8_t*>(passphrase ? passphrase : ""), plen,
                                  sealed)) {
            crypto::secure_zero(nonce, sizeof(nonce));
            crypto::secure_zero(sealed, sizeof(sealed));
            crypto::secure_zero(aad, sizeof(aad));
            return false;
        }
        for (size_t i = 0; i < NONCE_LEN; ++i) record[OFF_NONCE + i] = nonce[i];
        record[OFF_CTLEN] = static_cast<uint8_t>(plen & 0xFF);
        record[OFF_CTLEN + 1] = static_cast<uint8_t>((plen >> 8) & 0xFF);
        for (size_t i = 0; i < plen; ++i) record[OFF_CT + i] = sealed[i];
        for (size_t i = 0; i < TAG_LEN; ++i) record[OFF_TAG + i] = sealed[plen + i];
        crypto::secure_zero(nonce, sizeof(nonce));
        crypto::secure_zero(sealed, sizeof(sealed));
        crypto::secure_zero(aad, sizeof(aad));
        return true;
    }

    bool open_record(const uint8_t* record, const char* ssid,
                     char* plain, size_t plain_cap, size_t& plen_out) const {
        const size_t plen = static_cast<size_t>(record[OFF_CTLEN]) |
                            (static_cast<size_t>(record[OFF_CTLEN + 1]) << 8);
        if (plen > MAX_PASSPHRASE || plain_cap < plen + 1) return false;
        uint8_t aad[14 + 5 + 32]{};
        size_t aad_len = 0;
        aad_for_record(record, ssid, aad, aad_len);
        uint8_t sealed[MAX_PASSPHRASE + TAG_LEN]{};
        for (size_t i = 0; i < plen; ++i) sealed[i] = record[OFF_CT + i];
        for (size_t i = 0; i < TAG_LEN; ++i) sealed[plen + i] = record[OFF_TAG + i];
        uint8_t nonce[NONCE_LEN]{};
        for (size_t i = 0; i < NONCE_LEN; ++i) nonce[i] = record[OFF_NONCE + i];
        const bool ok = crypto::AesGcm::open(vault_key_, VAULT_KEY_LEN, nonce,
                                             aad, aad_len, sealed, plen + TAG_LEN,
                                             reinterpret_cast<uint8_t*>(plain));
        crypto::secure_zero(sealed, sizeof(sealed));
        crypto::secure_zero(nonce, sizeof(nonce));
        crypto::secure_zero(aad, sizeof(aad));
        if (!ok) return false;
        plain[plen] = 0;
        plen_out = plen;
        return true;
    }

    // Valida o envelope e decifra a senha (para checar autenticidade no
    // load: a senha decifrada e descartada logo em seguida). So aceita
    // o formato WFS2 (versao 2); WFS1 e legado e nunca chega aqui.
    bool parse_record(const uint8_t* record, uint8_t slot, SavedEntry& out) const {
        if (record[0] != 'W' || record[1] != 'F' || record[2] != 'S' || record[3] != '2') return false;
        if (record[OFF_VER] != 2) return false;
        const size_t slen = record[OFF_SSIDLEN];
        if (slen == 0 || slen > 32) return false;
        const uint8_t sec = record[OFF_SEC];
        if (sec > static_cast<uint8_t>(wifi_qca95xx::Security::WPA3_SAE)) return false;
        char ssid[33]{};
        for (size_t i = 0; i < slen; ++i) ssid[i] = static_cast<char>(record[OFF_SSID + i]);
        char plain[MAX_PASSPHRASE + 1]{};
        size_t plen = 0;
        if (!open_record(record, ssid, plain, sizeof(plain), plen)) return false;
        crypto::secure_zero(plain, sizeof(plain));
        if (sec == static_cast<uint8_t>(wifi_qca95xx::Security::OPEN) && plen != 0) return false;
        if (sec != static_cast<uint8_t>(wifi_qca95xx::Security::OPEN) && (plen < 8 || plen > MAX_PASSPHRASE)) return false;
        out = SavedEntry{};
        out.used = true;
        out.slot = slot;
        kstd::strcpy_safe(out.ssid, ssid, sizeof(out.ssid));
        out.security = static_cast<wifi_qca95xx::Security>(sec);
        out.auto_connect = (record[OFF_FLAGS] & 1) != 0;
        out.hidden = (record[OFF_FLAGS] & 2) != 0;
        out.priority = record[OFF_PRIO];
        return true;
    }

    bool reseal_with(const char* ssid, int new_priority, int new_auto, uint32_t now_ms) {
        if (!unlocked_ || !ssid) return false;
        const SavedEntry* e = find(ssid);
        if (!e) return false;
        const wifi_qca95xx::Security sec = e->security;
        const bool ac = new_auto < 0 ? e->auto_connect : (new_auto != 0);
        const uint8_t pr = new_priority < 0 ? e->priority : static_cast<uint8_t>(new_priority);
        const bool hid = e->hidden;
        char pass[MAX_PASSPHRASE + 1]{};
        const size_t plen = reveal(ssid, pass, sizeof(pass));
        if (sec != wifi_qca95xx::Security::OPEN && plen == 0) {
            crypto::secure_zero(pass, sizeof(pass));
            return false;
        }
        const bool ok = save(ssid, pass, sec, ac, hid, pr, now_ms);
        crypto::secure_zero(pass, sizeof(pass));
        return ok;
    }

    // Deriva a chave do cofre: PBKDF2-HMAC-SHA256(segredo || dominio,
    // sal, iter). O segredo e truncado em 48 bytes (mesmo limite da
    // versao legada, para a migracao derivar a mesma chave antiga).
    static void derive_key(const uint8_t* secret, size_t secret_len, const char* domain,
                           const uint8_t salt[VAULT_SALT_LEN], uint32_t iter, uint8_t out_key[VAULT_KEY_LEN]) {
        uint8_t key_material[64]{};
        size_t km_len = 0;
        const size_t n = secret_len < 48 ? secret_len : 48;
        for (size_t i = 0; i < n; ++i) key_material[i] = secret[i];
        km_len = n;
        for (size_t i = 0; domain[i] && km_len < sizeof(key_material); ++i)
            key_material[km_len++] = static_cast<uint8_t>(domain[i]);
        pbkdf2::sha256(key_material, km_len, salt, VAULT_SALT_LEN, iter, out_key, VAULT_KEY_LEN);
        crypto::secure_zero(key_material, sizeof(key_material));
    }

    // Verificador da chave: HMAC-SHA256(chave, dominio || sal).
    // Nao revela a chave e nao e invertivel para obte-la.
    static void compute_verify(const uint8_t key[VAULT_KEY_LEN], const uint8_t salt[VAULT_SALT_LEN],
                               uint8_t out[32]) {
        uint8_t msg[21 + VAULT_SALT_LEN]{};
        size_t m = 0;
        const char* d = VAULT_VERIFY_DOMAIN;
        for (size_t i = 0; d[i]; ++i) msg[m++] = static_cast<uint8_t>(d[i]);
        for (size_t i = 0; i < VAULT_SALT_LEN; ++i) msg[m++] = salt[i];
        crypto::Hmac<crypto::Sha256>::mac(key, VAULT_KEY_LEN, msg, m, out);
        crypto::secure_zero(msg, sizeof(msg));
    }

    bool any_record_present() const {
        for (size_t s = 0; s < MAX_NETWORKS; ++s) {
            char key[16]{};
            slot_key(static_cast<uint8_t>(s), key, sizeof(key));
            uint8_t buf[RECORD_LEN]{};
            size_t n = 0;
            if (backend_.get(backend_.ctx, key, buf, sizeof(buf), &n) && n > 0) return true;
        }
        return false;
    }

    static bool is_legacy_record(const uint8_t* record) {
        return record[0] == 'W' && record[1] == 'F' && record[2] == 'S' && record[3] == '1';
    }

    // Abre um registro WFS1 com a chave legada (AAD v1: prefixo + SSID
    // apenas; a chave legada deriva do MAC + dominio v1). So usado por
    // migrate_legacy(); nunca pelo caminho normal de load/reveal.
    static bool open_legacy_record(const uint8_t* record, const uint8_t legacy_key[VAULT_KEY_LEN],
                                   char* ssid_out, char* plain, size_t plain_cap, size_t& plen_out,
                                   uint8_t& sec_out, uint8_t& flags_out, uint8_t& prio_out) {
        if (!is_legacy_record(record) || record[OFF_VER] != 1) return false;
        const size_t slen = record[OFF_SSIDLEN];
        if (slen == 0 || slen > 32) return false;
        const uint8_t sec = record[OFF_SEC];
        if (sec > static_cast<uint8_t>(wifi_qca95xx::Security::WPA3_SAE)) return false;
        char ssid[33]{};
        for (size_t i = 0; i < slen; ++i) ssid[i] = static_cast<char>(record[OFF_SSID + i]);
        const size_t plen = static_cast<size_t>(record[OFF_CTLEN]) |
                            (static_cast<size_t>(record[OFF_CTLEN + 1]) << 8);
        if (plen > MAX_PASSPHRASE || plain_cap < plen + 1) return false;
        static constexpr char PREFIX[] = "GiraOS-WiFi-v1";
        uint8_t aad[14 + 32]{};
        size_t aad_len = 0;
        for (size_t i = 0; PREFIX[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(PREFIX[i]);
        for (size_t i = 0; ssid[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(ssid[i]);
        uint8_t sealed[MAX_PASSPHRASE + TAG_LEN]{};
        for (size_t i = 0; i < plen; ++i) sealed[i] = record[OFF_CT + i];
        for (size_t i = 0; i < TAG_LEN; ++i) sealed[plen + i] = record[OFF_TAG + i];
        uint8_t nonce[NONCE_LEN]{};
        for (size_t i = 0; i < NONCE_LEN; ++i) nonce[i] = record[OFF_NONCE + i];
        const bool ok = crypto::AesGcm::open(legacy_key, VAULT_KEY_LEN, nonce,
                                             aad, aad_len, sealed, plen + TAG_LEN,
                                             reinterpret_cast<uint8_t*>(plain));
        crypto::secure_zero(sealed, sizeof(sealed));
        crypto::secure_zero(nonce, sizeof(nonce));
        crypto::secure_zero(aad, sizeof(aad));
        if (!ok) return false;
        plain[plen] = 0;
        plen_out = plen;
        kstd::strcpy_safe(ssid_out, ssid, 33);
        sec_out = sec;
        flags_out = record[OFF_FLAGS];
        prio_out = record[OFF_PRIO];
        return true;
    }

    StoreBackend backend_{};
    RandomFn random_fn_ = nullptr;
    void* random_ctx_ = nullptr;
    uint8_t vault_key_[VAULT_KEY_LEN]{};
    bool unlocked_ = false;
    SavedEntry entries_[MAX_NETWORKS]{};
    size_t corrupt_ = 0;
    size_t legacy_ = 0;
    bool legacy_pending_ = false;
};

} // namespace wifi_saved
