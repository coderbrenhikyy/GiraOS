#pragma once
// GiraOS Elite v2.2 — Perfis Bluetooth: pareamento SSP, A2DP-Sink e HFP.
//
// Fecha a lacuna declarada na v2.1 (Central: "pareamento nao disponivel
// nesta versao", `INTEGRACAO.md` §6 item 7). Tres maquinas de estado
// independentes, todas alimentadas por bytes que chegam do transporte
// (`arch/btusb.hpp` + `net/bt_hci_transport.hpp`) e emitindo bytes por
// sinks injetaveis — nada aqui toca em USB, HCI ou hardware diretamente.
//
//   * `SspManager` — Secure Simple Pairing (Core Spec Vol 2 Part H /
//     Vol 4 Part B): Connection Request -> Accept, Link Key Request
//     (responde a chave guardada ou negativa), IO Capability Request
//     (DisplayYesNo + MITM + bonding geral), User Confirmation Request
//     (comparacao numerica de 6 digitos — a confirmacao e EXPLICITA
//     via `confirm_pairing()`, nunca automatica), Simple Pairing
//     Complete, Link Key Notification (guarda a chave em tabela
//     em memoria, max. 8 pares, apagavel). O ECDH P-256 do SSP roda
//     DENTRO do controlador; o host so troca capacidades e confirma
//     o numero — por isso nao ha criptografia aqui. Modelo suportado:
//     comparacao numerica; entrada de passkey (teclado) NAO existe
//     nesta versao (responde negativa) e esta documentada.
//
//     Garantias de seguranca (correcoes C1/C2 2026-12-08, frente
//     Wi-Fi/Bluetooth — ver CRITICA-SEGURANCA.md / CRITICA-HONESTIDADE.md):
//     - eventos de pareamento (Link Key Notification, Simple Pairing
//       Complete, User Confirmation Request, IO Capability, Auth
//       Complete, Encryption Change) so valem com conexao ativa com
//       aquele peer (estado != IDLE, handle != 0, peer conferido);
//       evento fora de contexto e ignorado, nao fabrica pareamento.
//     - link keys sem MITM (tipo 0x04, Just Works) e de debug (0x03)
//       sao RECUSADAS: nao viram bond nem entram na tabela. A protecao
//       MITM de cada pareamento e registrada (tipo 0x05 = autenticada)
//       e exibida pela UI.
//     - ao completar o pareamento (Simple Pairing Complete com status
//       0) o gerente PEDE criptografia sozinho (Auth Requested ->
//       Set Connection Encryption); perfil nenhum deve ser usado
//       enquanto `encrypted()` for falso (A2DP/HFP tem gate opt-in).
//     - a tabela de link keys NAO sobrescreve em silencio quando
//       cheia: o 9o pareamento e recusado (erro "tabela cheia").
//     - a confirmacao numerica tem prazo de 30 s, amarrado ao
//       (peer, numerico) exibido: `confirm_pairing(accept, now_ms)`.
//       Sem relogio ligado, o prazo nao e exigivel (documentado).
//     - `forget()`/`forget_all()` apagam com `secure_zero`.
//     - a chave guardada e exposta a UI por `key_for()` para o
//       salvamento cifrado (btsaved) apos o pareamento; o gerente
//       nunca persiste nada sozinho.
//   * `A2dpSink` — A2DP Sink (AVDTP sobre L2CAP PSM 0x19): conexao
//     L2CAP + configuracao, Discover, GetCapabilities (parse das
//     capacidades SBC do source), SetConfiguration (escolhe 44,1 kHz,
//     joint stereo, 16 blocos, 8 sub-bandas, bitpool limitado ao
//     maximo do peer), Open, Start, Suspend/Close. Midia: cabecalho
//     RTP-like do AVDTP + quadros SBC validados por
//     `bt::validate_sbc_crc` (o parser SBC e da v2.0, `arch/bt_hci.hpp`).
//     Conta quadros validos/invalidos, perda por salto de sequencia e
//     taxa de amostragem. Nao ha decodificacao SBC para PCM aqui —
//     o sink recebe, valida e contabiliza; o decode e trabalho do
//     modulo de audio.
//   * `HfpHf` — Hands-Free Profile, lado Hands-Free (o GiraOS e o
//     fone/mesa): estabelecimento da Service Level Connection
//     (BRSF/CIND/CMER), indicadores (servico, chamada, sinal,
//     bateria), toque (RING), atender (ATA) e desligar (AT+CHUP),
//     volume do alto-falante/microfone (AT+VGS/VGM). Plano de
//     controle apenas: o audio SCO/eSCO precisa de endpoints
//     isocronos USB, que o xHCI v2.1 nao tem — `audio_sco()` e
//     sempre false e esta documentado.
//
// Formatos de fio usados (e onde confirmar): comandos/eventos HCI do
// Core Spec; L2CAP signalling (Core Spec Vol 3 Part A §4); AVDTP
// (AVDTP Spec §8: cabecalho de sinalizacao, Discover, GetCapabilities,
// SetConfiguration, Open/Start; o layout de 2 bytes por SEP no
// Discover e de 1 byte de SEID nas mensagens Open/Start segue o
// AVDTP — validar contra captura real em QEMU/hardware antes de
// afirmar interoperabilidade com um source especifico). Tudo o que
// depende de um peer real esta marcado NAO TESTADO no relatorio.
//
// Freestanding: "../include/types.hpp", "../arch/bt_hci.hpp" e
// "../net/bt_hci_transport.hpp" (so pelos tipos; nenhuma funcao
// daqui exige o transporte ligado para testar a logica).
#include "../include/types.hpp"
#include "../arch/bt_hci.hpp"

namespace btprof {

// ------------------------------------------------------------------ HCI SSP
// Opcodes Link Control / Link Policy usados pelo SSP (Core Spec Vol 4
// Part B §7). `bt::HciController` da v2.0 nao os tem — sao do pareamento.
static constexpr uint16_t HCI_OP_CREATE_CONNECTION = 0x0405;
static constexpr uint16_t HCI_OP_DISCONNECT = 0x0406;
static constexpr uint16_t HCI_OP_ACCEPT_CONN_REQ = 0x0409;
static constexpr uint16_t HCI_OP_LINK_KEY_REPLY = 0x040B;
static constexpr uint16_t HCI_OP_LINK_KEY_NEG_REPLY = 0x040C;
static constexpr uint16_t HCI_OP_AUTH_REQUESTED = 0x0411;
static constexpr uint16_t HCI_OP_SET_CONN_ENCRYPTION = 0x0413;
static constexpr uint16_t HCI_OP_IO_CAP_REPLY = 0x042B;
static constexpr uint16_t HCI_OP_USER_CONFIRM_REPLY = 0x042C;
static constexpr uint16_t HCI_OP_USER_CONFIRM_NEG_REPLY = 0x042D;
static constexpr uint16_t HCI_OP_USER_PASSKEY_NEG_REPLY = 0x042F;

static constexpr uint8_t HCI_EVT_CONN_COMPLETE = 0x03;
static constexpr uint8_t HCI_EVT_CONN_REQUEST = 0x04;
static constexpr uint8_t HCI_EVT_DISCONN_COMPLETE = 0x05;
static constexpr uint8_t HCI_EVT_AUTH_COMPLETE = 0x06;
static constexpr uint8_t HCI_EVT_ENCRYPTION_CHANGE = 0x08;
static constexpr uint8_t HCI_EVT_LINK_KEY_REQUEST = 0x17;
static constexpr uint8_t HCI_EVT_LINK_KEY_NOTIFICATION = 0x18;
static constexpr uint8_t HCI_EVT_IO_CAP_REQUEST = 0x31;
static constexpr uint8_t HCI_EVT_IO_CAP_RESPONSE = 0x32;
static constexpr uint8_t HCI_EVT_USER_CONFIRM_REQUEST = 0x33;
static constexpr uint8_t HCI_EVT_USER_PASSKEY_REQUEST = 0x34;
static constexpr uint8_t HCI_EVT_SIMPLE_PAIRING_COMPLETE = 0x36;

// Capacidade de IO que o GiraOS anuncia: DisplayYesNo (0x01) — tem
// tela para mostrar o numero e confirmar. Auth: 0x05 = MITM exigido
// + bonding geral (comparacao numerica com protecao MITM).
static constexpr uint8_t SSP_IO_CAP_DISPLAY_YES_NO = 0x01;
static constexpr uint8_t SSP_AUTH_MITM_GENERAL_BONDING = 0x05;

// Monta um pacote de comando HCI (mesmo layout de
// `bt::HciController::build_cmd`: opcode LE + plen + params, sem H4).
inline size_t build_hci_cmd(uint16_t opcode, const uint8_t* params, uint8_t plen,
                            uint8_t* out, size_t cap) {
    if (!out || cap < static_cast<size_t>(3 + plen)) return 0;
    out[0] = static_cast<uint8_t>(opcode & 0xFFu);
    out[1] = static_cast<uint8_t>(opcode >> 8);
    out[2] = plen;
    if (plen && params) memcpy(out + 3, params, plen);
    return static_cast<size_t>(3 + plen);
}

// Sink de comandos HCI (o chamador liga ao transporte: no kernel, ao
// `control_out` do `BtUsb`; nos testes, a um fake que registra).
struct CmdSink {
    void* ctx = nullptr;
    bool (*send)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;
};

enum class SspState : uint8_t {
    IDLE = 0,            // sem pareamento em curso
    WAIT_CONN_COMPLETE,  // Accept enviado, aguardando Connection Complete
    CONNECTED,           // enlace ACL ativo, SSP ainda nao concluido
    WAIT_USER_CONFIRM,   // numero mostrado, aguardando confirmacao do usuario
    PAIRED,              // Simple Pairing Complete com status 0
    FAILED,              // ultimo pareamento falhou (ver last_error)
};

inline const char* ssp_state_name(SspState s) {
    switch (s) {
        case SspState::WAIT_CONN_COMPLETE: return "aguardando conexao";
        case SspState::CONNECTED: return "conectado (pareamento pendente)";
        case SspState::WAIT_USER_CONFIRM: return "aguardando confirmacao numerica";
        case SspState::PAIRED: return "pareado";
        case SspState::FAILED: return "pareamento falhou";
        default: return "ocioso";
    }
}

// Chave de enlace guardada (em memoria; nunca persistida aqui — a
// persistencia e decisao do coordenador, com o formato de
// `/disco/config/`).
// Tipos de link key (Core Spec Vol 2 Part H §3.2): 0x00 combinacao,
// 0x01 unidade local, 0x02 unidade remota, 0x03 debug, 0x04 combinacao
// NAO autenticada (Just Works, sem MITM), 0x05 combinacao autenticada
// (com MITM), 0x06 combinacao alterada. So 0x05 prova protecao MITM;
// 0x03/0x04 sao recusadas pelo gerente (nunca entram na tabela).
struct LinkKey {
    uint8_t addr[6] = {};
    uint8_t key[16] = {};
    uint8_t type = 0;  // 0x00 combinacao, 0x04 debug, etc. (Core Spec)
    bool valid = false;
};

// Tipos de link key recusados como bond: sem MITM ou de debug.
inline bool link_key_type_refused(uint8_t type) { return type == 0x03 || type == 0x04; }
// Tipo que prova protecao MITM (combinacao autenticada).
inline bool link_key_type_mitm(uint8_t type) { return type == 0x05; }

class SspManager {
public:
    static constexpr int MAX_KEYS = 8;

    void bind(CmdSink* sink) { sink_ = sink; }
    void set_pairing_allowed(bool on) { pairing_allowed_ = on; }
    bool pairing_allowed() const { return pairing_allowed_; }
    SspState state() const { return state_; }
    const char* last_error() const { return error_; }
    const uint8_t* peer_addr() const { return peer_; }
    bool has_peer() const { return has_peer_; }
    uint32_t numeric_value() const { return numeric_; }
    uint16_t conn_handle() const { return handle_; }
    bool encrypted() const { return encrypted_; }
    bool bonded() const { return bonded_; }
    int key_count() const {
        int n = 0;
        for (int i = 0; i < MAX_KEYS; ++i) if (keys_[i].valid) ++n;
        return n;
    }
    bool has_key(const uint8_t addr[6]) const { return find_key(addr) >= 0; }
    // [WIFI-BT 2026-12-08] Expoe a link key guardada para a UI salvar
    // cifrada (btsaved) apos o pareamento (C2 P1-2). A chave so existe
    // na RAM; o chamador deve zera-la com secure_zero apos o uso.
    bool key_for(const uint8_t addr[6], uint8_t out[16]) const {
        int i = find_key(addr);
        if (i < 0 || !out) return false;
        memcpy(out, keys_[i].key, 16);
        return true;
    }
    uint8_t key_type_for(const uint8_t addr[6]) const {
        int i = find_key(addr);
        return i < 0 ? 0 : keys_[i].type;
    }
    // Protecao MITM do pareamento com `addr` (true so quando a chave
    // guardada e do tipo 0x05, combinacao autenticada).
    bool key_mitm_protected(const uint8_t addr[6]) const {
        return link_key_type_mitm(key_type_for(addr));
    }
    // Protecao MITM do peer corrente (apos a Link Key Notification).
    bool mitm_protected() const { return has_peer_ && key_mitm_protected(peer_); }
    // O peer anunciou NoInputNoOutput (0x03): comparacao numerica nao
    // acontece e o pareamento seria Just Works (sem MITM) — a UI deve
    // avisar, e a chave 0x04 resultante e recusada de qualquer forma.
    bool peer_announced_no_io() const { return peer_io_cap_ == 0x03; }
    // Relogio do gerente (o bombeador de eventos chama a cada tick):
    // sem ele, o prazo da confirmacao nao e exigivel (documentado).
    void set_clock(uint32_t now_ms) { now_ms_ = now_ms; clock_set_ = true; }
    bool clock_set() const { return clock_set_; }
    uint32_t confirm_deadline_ms() const { return confirm_deadline_ms_; }
    bool confirm_expired() const {
        return state_ == SspState::WAIT_USER_CONFIRM && clock_set_ &&
               confirm_deadline_ms_ != 0 && now_ms_ > confirm_deadline_ms_;
    }
    // A confirmacao pendente e deste (peer, numerico)?
    bool confirm_pending_for(const uint8_t addr[6], uint32_t numeric) const {
        return state_ == SspState::WAIT_USER_CONFIRM && has_peer_ && addr &&
               memcmp(peer_, addr, 6) == 0 && numeric_ == numeric;
    }
    // Reinicia a SESSAO (desligar/esquecer): volta ao ocioso e limpa
    // handle/criptografia/numero/prazo. As chaves guardadas NAO sao
    // apagadas — isso e `forget()`/`forget_all()`.
    void reset() {
        state_ = SspState::IDLE;
        handle_ = 0;
        encrypted_ = false;
        has_peer_ = false;
        auth_requested_ = false;
        peer_io_cap_ = 0;
        numeric_ = 0;
        confirm_deadline_ms_ = 0;
        error_[0] = 0;
    }
    void forget_all() {
        for (int i = 0; i < MAX_KEYS; ++i) {
            secure_zero(keys_[i].key, sizeof(keys_[i].key));
            keys_[i].valid = false;
        }
    }
    // [WIFI-BT 2026-12-08] Restaura uma link key salva (net/bt_saved.hpp)
    // na tabela em memoria, para o auto-reconnect responder ao Link Key
    // Request sem novo pareamento. A chave chega ja desselada, da RAM.
    // Devolve false quando a tabela esta cheia (nunca sobrescreve).
    bool restore_key(const uint8_t addr[6], const uint8_t key[16], uint8_t type) {
        if (!addr || !key) return false;
        return store_key(addr, key, type);
    }
    bool forget(const uint8_t addr[6]) {
        int i = find_key(addr);
        if (i < 0) return false;
        secure_zero(keys_[i].key, sizeof(keys_[i].key));
        keys_[i].valid = false;
        return true;
    }

    // Alimenta UM evento HCI (pacote completo, sem H4). Devolve false
    // quando o evento e malformado ou o comando de resposta falhou.
    bool feed_event(const uint8_t* pkt, size_t len) {
        if (!pkt || len < 2) return false;
        uint8_t evt = pkt[0], plen = pkt[1];
        if (static_cast<size_t>(2 + plen) > len) return false;
        const uint8_t* p = pkt + 2;
        switch (evt) {
            case HCI_EVT_CONN_REQUEST: {
                if (plen < 10) return false;
                // [WIFI-BT 2026-12-08] C1 P1-3: com um pareamento em
                // curso (inclusive CONNECTING, conexao cruzada), o
                // pedido e IGNORADO — aceitar criaria uma segunda
                // tentativa para o mesmo peer, e falhar derrubaria o
                // pareamento em curso por causa de um peer alheio.
                if (state_ == SspState::WAIT_CONN_COMPLETE ||
                    state_ == SspState::CONNECTED || state_ == SspState::WAIT_USER_CONFIRM)
                    return false;
                memcpy(peer_, p, 6);
                has_peer_ = true;
                peer_cod_ = p[6] | (static_cast<uint32_t>(p[7]) << 8) | (static_cast<uint32_t>(p[8]) << 16);
                if (!pairing_allowed_) return fail("pareamento recusado (nao permitido)");
                // Accept: papel slave (0x01) — o iniciador continua master.
                uint8_t params[7];
                memcpy(params, p, 6);
                params[6] = 0x01;
                if (!send_cmd(HCI_OP_ACCEPT_CONN_REQ, params, 7)) return fail("falha ao aceitar conexao");
                state_ = SspState::WAIT_CONN_COMPLETE;
                return true;
            }
            case HCI_EVT_CONN_COMPLETE: {
                if (plen < 11) return false;
                if (p[0] != 0) return fail("Connection Complete com erro");
                // [WIFI-BT 2026-12-08] C1 P1-3: um Complete sem tentativa
                // em curso (IDLE) e espurio — nao cria conexao do nada.
                if (state_ == SspState::IDLE) return false;
                // Complete de outro peer: ignorado (nao derruba o
                // pareamento em curso por causa de um peer alheio).
                if (has_peer_ && memcmp(peer_, p + 3, 6) != 0) return false;
                handle_ = static_cast<uint16_t>(p[1] | (p[2] << 8));
                memcpy(peer_, p + 3, 6);
                has_peer_ = true;
                state_ = SspState::CONNECTED;
                return true;
            }
            case HCI_EVT_LINK_KEY_REQUEST: {
                if (plen < 6) return false;
                int i = find_key(p);
                if (i >= 0) {
                    uint8_t params[22];
                    memcpy(params, p, 6);
                    memcpy(params + 6, keys_[i].key, 16);
                    if (!send_cmd(HCI_OP_LINK_KEY_REPLY, params, 22)) return fail("falha ao responder Link Key");
                } else {
                    if (!send_cmd(HCI_OP_LINK_KEY_NEG_REPLY, p, 6)) return fail("falha ao negar Link Key");
                }
                return true;
            }
            case HCI_EVT_LINK_KEY_NOTIFICATION: {
                if (plen < 23) return false;
                if (!pairing_event_allowed(p)) return false;  // sem conexao ativa: ignora
                uint8_t type = p[22];
                if (link_key_type_refused(type))
                    return fail("link key sem MITM (Just Works/debug) recusada");
                if (!store_key(p, p + 6, type)) return fail("tabela de link keys cheia (8)");
                bonded_ = true;
                return true;
            }
            case HCI_EVT_IO_CAP_REQUEST: {
                if (plen < 6) return false;
                if (!pairing_event_allowed(p)) return false;  // sem conexao ativa: ignora
                uint8_t params[9];
                memcpy(params, p, 6);
                params[6] = SSP_IO_CAP_DISPLAY_YES_NO;
                params[7] = 0x00;  // sem OOB
                params[8] = SSP_AUTH_MITM_GENERAL_BONDING;
                if (!send_cmd(HCI_OP_IO_CAP_REPLY, params, 9)) return fail("falha ao responder IO Capability");
                return true;
            }
            case HCI_EVT_IO_CAP_RESPONSE: {
                if (plen < 9) return false;
                if (!pairing_event_allowed(p)) return false;  // sem conexao ativa: ignora
                peer_io_cap_ = p[6];
                return true;
            }
            case HCI_EVT_USER_CONFIRM_REQUEST: {
                if (plen < 10) return false;
                if (!pairing_event_allowed(p)) return false;  // sem conexao ativa: ignora
                // Peer que anunciou NoInputNoOutput nao faz comparacao
                // numerica: um User Confirmation dele e inconsistente.
                if (peer_announced_no_io()) return false;
                uint32_t num = static_cast<uint32_t>(p[6]) | (static_cast<uint32_t>(p[7]) << 8) |
                               (static_cast<uint32_t>(p[8]) << 16) | (static_cast<uint32_t>(p[9]) << 24);
                if (num > 999999) return fail("valor numerico SSP fora do intervalo");
                if (state_ == SspState::WAIT_USER_CONFIRM) {
                    // Retransmissao do mesmo peer: atualiza o prazo; um
                    // segundo peer nao pode roubar a janela (o numero
                    // exibido continua sendo o da tentativa corrente) e
                    // nem derrubar o pareamento em curso: o evento e
                    // IGNORADO, nao falha (C1 P1-3).
                    if (memcmp(peer_, p, 6) != 0) return false;
                }
                numeric_ = num;
                // Prazo de 30 s para a confirmacao (C1 P2-10). Sem
                // relogio ligado, o prazo fica 0 = nao exigivel.
                confirm_deadline_ms_ = clock_set_ ? now_ms_ + 30000u : 0;
                state_ = SspState::WAIT_USER_CONFIRM;
                return true;
            }
            case HCI_EVT_USER_PASSKEY_REQUEST: {
                // Entrada de passkey nao existe nesta versao: negativa.
                // (O modelo suportado e a comparacao numerica.)
                if (plen < 6) return false;
                if (!pairing_event_allowed(p)) return false;  // sem conexao ativa: ignora
                if (!send_cmd(HCI_OP_USER_PASSKEY_NEG_REPLY, p, 6)) return fail("falha ao negar passkey");
                return true;
            }
            case HCI_EVT_SIMPLE_PAIRING_COMPLETE: {
                if (plen < 7) return false;
                if (p[0] != 0) return fail("Simple Pairing Complete com erro");
                if (!pairing_event_allowed(p + 1)) return false;  // peer em p+1..p+6
                state_ = SspState::PAIRED;
                // [WIFI-BT 2026-12-08] Criptografia OBRIGATORIA apos
                // PAIRED (C1 P0-5): o SSP em si nao criptografa, e o
                // request_encryption() nao tinha chamador em producao —
                // o enlace ficava "pareado" sem criptografia. O gerente
                // pede sozinho; sem sink, o pareamento falha em vez de
                // ficar em claro.
                if (!request_encryption()) return false;
                return true;
            }
            case HCI_EVT_AUTH_COMPLETE: {
                if (plen < 3) return false;
                // [WIFI-BT 2026-12-08] Primeiro o handle: uma
                // autenticacao que falhou para OUTRO handle (ou sem
                // conexao) nao pode derrubar o pareamento em curso.
                // So a falha do NOSSO handle mata a tentativa.
                uint16_t h = static_cast<uint16_t>(p[1] | (p[2] << 8));
                if (state_ == SspState::IDLE || state_ == SspState::FAILED || handle_ == 0 ||
                    h != handle_)
                    return false;  // sem conexao ativa / outro handle: ignora
                if (p[0] != 0) return fail("autenticacao falhou");
                // [WIFI-BT 2026-12-08] Quando o host pediu criptografia
                // (request_encryption), o Auth Complete com status 0 e o
                // gatilho do Set Connection Encryption — sem isto o enlace
                // ficava autenticado mas sem criptografia.
                if (auth_requested_ && !encrypted_) {
                    uint8_t params[3] = {p[1], p[2], 0x01};
                    if (!send_cmd(HCI_OP_SET_CONN_ENCRYPTION, params, 3))
                        return fail("falha ao ligar criptografia");
                }
                return true;
            }
            case HCI_EVT_ENCRYPTION_CHANGE: {
                if (plen < 4) return false;
                // [WIFI-BT 2026-12-08] C1 P2-3: params sao [status]
                // [handle 2][encryption_enabled] — a versao anterior lia
                // p[2] (byte alto do handle), entao encrypted() quase
                // nunca ficava true. Uma troca que FALHOU (status != 0)
                // ou de outro handle NAO pode marcar o enlace como
                // criptografado.
                uint16_t h = static_cast<uint16_t>(p[1] | (p[2] << 8));
                if (handle_ == 0 || h != handle_) return false;  // outro handle: ignora
                if (p[0] != 0) {
                    encrypted_ = false;
                    return false;
                }
                encrypted_ = (p[3] != 0);
                return true;
            }
            case HCI_EVT_DISCONN_COMPLETE: {
                if (plen < 4) return false;
                uint16_t h = static_cast<uint16_t>(p[1] | (p[2] << 8));
                if (handle_ != 0 && h != handle_) return true;  // desconexao de outro handle: ignora
                state_ = SspState::IDLE;
                handle_ = 0;
                encrypted_ = false;
                has_peer_ = false;
                confirm_deadline_ms_ = 0;
                return true;
            }
            default: return true;  // evento alheio ao SSP: ignora
        }
    }

    // Confirmacao EXPLICITA do usuario (Central/Shell mostram o numero
    // de `numeric_value()` e chamam isto). So vale em WAIT_USER_CONFIRM,
    // para o (peer, numerico) da tentativa corrente e dentro do prazo
    // de 30 s (quando ha relogio ligado — ver set_clock). A variante
    // com `now_ms` e a que a UI usa; sem ela, vale o ultimo relogio
    // ligado (ou nenhum prazo, quando nunca houve relogio).
    bool confirm_pairing(bool accept) { return confirm_pairing(accept, 0, false); }
    bool confirm_pairing(bool accept, uint32_t now_ms) { return confirm_pairing(accept, now_ms, true); }

    // Inicia pareamento como iniciador (o GiraOS pagina o peer).
    // O controlador responde com Connection Complete; o resto do fluxo
    // chega via `feed_event()`. Recusa quando ja ha pareamento em
    // curso ou o pareamento esta desligado.
    bool start_pairing(const uint8_t addr[6]) {
        if (!addr) return false;
        // [WIFI-BT 2026-12-08] Recusas NAO matam o pareamento em curso:
        // fail() poria FAILED, e um segundo clique (ou o peer errado)
        // derrubaria a tentativa que ja estava andando. So a falha do
        // envio, com sink ligado, mata a tentativa.
        if (!pairing_allowed_) return false;
        if (state_ == SspState::WAIT_CONN_COMPLETE || state_ == SspState::CONNECTED ||
            state_ == SspState::WAIT_USER_CONFIRM)
            return false;
        if (!sink_ || !sink_->send) return false;  // sem sink HCI, nem tenta
        uint8_t params[13];
        memcpy(params, addr, 6);
        params[6] = 0x18; params[7] = 0xCC;  // packet type: todos os tipos
        params[8] = 0x01;                     // page scan repetition R1
        params[9] = 0x00;                     // page scan mode obrigatorio
        params[10] = 0x00; params[11] = 0x00;  // clock offset
        params[12] = 0x01;                    // permitir role switch
        memcpy(peer_, addr, 6);
        has_peer_ = true;
        if (!send_cmd(HCI_OP_CREATE_CONNECTION, params, 13)) return fail("falha ao criar conexao");
        state_ = SspState::WAIT_CONN_COMPLETE;
        return true;
    }

    bool disconnect() {
        // Sem conexao ativa, recusar sem por FAILED (nao ha tentativa).
        if (state_ == SspState::IDLE || handle_ == 0) return false;
        uint8_t params[3];
        params[0] = static_cast<uint8_t>(handle_ & 0xFFu);
        params[1] = static_cast<uint8_t>(handle_ >> 8);
        params[2] = 0x13;  // Remote User Terminated Connection
        if (!send_cmd(HCI_OP_DISCONNECT, params, 3)) return fail("falha ao desconectar");
        return true;
    }

    // [WIFI-BT 2026-12-08] Pede autenticacao + criptografia do enlace
    // (Auth Requested -> Auth Complete -> Set Connection Encryption).
    // O SSP em si nao criptografa: sem esta chamada o enlace pareado
    // fica sem criptografia ate alguem pedir. So vale com conexao ativa.
    bool request_encryption() {
        // Sem conexao ativa, recusar sem por FAILED (nao ha tentativa).
        if (state_ == SspState::IDLE || handle_ == 0) return false;
        auth_requested_ = true;
        uint8_t params[2];
        params[0] = static_cast<uint8_t>(handle_ & 0xFFu);
        params[1] = static_cast<uint8_t>(handle_ >> 8);
        if (!send_cmd(HCI_OP_AUTH_REQUESTED, params, 2)) return fail("falha ao pedir autenticacao");
        return true;
    }
    bool encryption_requested() const { return auth_requested_; }

    uint8_t peer_io_cap() const { return peer_io_cap_; }
    uint32_t peer_cod() const { return peer_cod_; }

private:
    // Evento de pareamento so vale com conexao ativa com aquele peer.
    bool pairing_event_allowed(const uint8_t peer[6]) const {
        return peer && state_ != SspState::IDLE && state_ != SspState::FAILED &&
               handle_ != 0 && has_peer_ && memcmp(peer_, peer, 6) == 0;
    }
    // Confirmacao com relogio opcional (a variante publica sem relogio
    // nao arma o prazo; a com relogio arma).
    bool confirm_pairing(bool accept, uint32_t now_ms, bool has_clock) {
        if (has_clock) set_clock(now_ms);
        // [WIFI-BT 2026-12-08] Sem nada em curso (IDLE/FAILED), a
        // confirmacao espuria e um erro registrado — o Shell mostra
        // last_error() ("nenhuma confirmacao pendente"). Com um
        // pareamento em curso mas fora da janela de confirmacao, a
        // recusa NAO mata a tentativa (fail() poria FAILED e um toque
        // espurio derrubaria o pareamento).
        if (state_ != SspState::WAIT_USER_CONFIRM) {
            if (state_ == SspState::IDLE || state_ == SspState::FAILED)
                return fail("nenhuma confirmacao pendente");
            return false;
        }
        if (confirm_expired()) return fail("confirmacao expirada (30 s)");
        uint16_t op = accept ? HCI_OP_USER_CONFIRM_REPLY : HCI_OP_USER_CONFIRM_NEG_REPLY;
        if (!send_cmd(op, peer_, 6)) return fail("falha ao confirmar pareamento");
        if (!accept) state_ = SspState::FAILED;
        confirm_deadline_ms_ = 0;
        return true;
    }
    int find_key(const uint8_t addr[6]) const {
        for (int i = 0; i < MAX_KEYS; ++i)
            if (keys_[i].valid && memcmp(keys_[i].addr, addr, 6) == 0) return i;
        return -1;
    }
    // Devolve false quando a tabela esta cheia: o 9o pareamento e
    // recusado (C1 P2-1) — nunca sobrescrita silenciosa do indice 0.
    bool store_key(const uint8_t addr[6], const uint8_t key[16], uint8_t type) {
        int i = find_key(addr);
        if (i < 0) {
            for (int k = 0; k < MAX_KEYS; ++k) if (!keys_[k].valid) { i = k; break; }
            if (i < 0) return false;  // tabela cheia: recusar, nao sobrescrever
        }
        memcpy(keys_[i].addr, addr, 6);
        memcpy(keys_[i].key, key, 16);
        keys_[i].type = type;
        keys_[i].valid = true;
        return true;
    }
    bool send_cmd(uint16_t op, const uint8_t* params, uint8_t plen) {
        if (!sink_ || !sink_->send) return false;
        uint8_t pkt[32];
        size_t n = build_hci_cmd(op, params, plen, pkt, sizeof(pkt));
        if (n == 0) return false;
        return sink_->send(sink_->ctx, pkt, n);
    }
    bool fail(const char* msg) {
        kstd::strcpy_safe(error_, msg, sizeof(error_));
        state_ = SspState::FAILED;
        return false;
    }

    CmdSink* sink_ = nullptr;
    SspState state_ = SspState::IDLE;
    bool pairing_allowed_ = true;
    bool bonded_ = false, encrypted_ = false, has_peer_ = false;
    bool auth_requested_ = false;
    uint8_t peer_[6] = {};
    uint32_t peer_cod_ = 0;
    uint8_t peer_io_cap_ = 0;
    uint32_t numeric_ = 0;
    uint16_t handle_ = 0;
    // Relogio da confirmacao (C1 P2-10): `now_ms_` e o ultimo instante
    // visto; `confirm_deadline_ms_` e o fim da janela de 30 s armada
    // pelo User Confirmation Request (0 = sem prazo exigivel).
    uint32_t now_ms_ = 0;
    bool clock_set_ = false;
    uint32_t confirm_deadline_ms_ = 0;
    LinkKey keys_[MAX_KEYS]{};
    char error_[96] = "";
};

// ------------------------------------------------------------------ L2CAP
// Canal de sinalizacao 0x0001; PSM AVDTP 0x0019, RFCOMM 0x0003.
static constexpr uint16_t L2CAP_CID_SIGNALING = 0x0001;
static constexpr uint16_t L2CAP_PSM_AVDTP = 0x0019;
static constexpr uint16_t L2CAP_PSM_RFCOMM = 0x0003;

inline size_t build_l2cap_frame(uint16_t cid, const uint8_t* data, uint16_t len,
                                uint8_t* out, size_t cap) {
    if (!out || cap < static_cast<size_t>(4 + len)) return 0;
    out[0] = static_cast<uint8_t>(len & 0xFFu);
    out[1] = static_cast<uint8_t>(len >> 8);
    out[2] = static_cast<uint8_t>(cid & 0xFFu);
    out[3] = static_cast<uint8_t>(cid >> 8);
    if (len && data) memcpy(out + 4, data, len);
    return static_cast<size_t>(4 + len);
}

// Sinalizacao L2CAP: cabecalho de 4 bytes (codigo, ident, comprimento).
inline size_t build_sig(uint8_t code, uint8_t ident, const uint8_t* params, uint16_t plen,
                        uint8_t* out, size_t cap) {
    if (!out || cap < static_cast<size_t>(4 + plen)) return 0;
    out[0] = code; out[1] = ident;
    out[2] = static_cast<uint8_t>(plen & 0xFFu);
    out[3] = static_cast<uint8_t>(plen >> 8);
    if (plen && params) memcpy(out + 4, params, plen);
    return static_cast<size_t>(4 + plen);
}

// Sink de quadros L2CAP (o chamador liga ao `BtUsb::send_acl()` com o
// handle da conexao; nos testes, a um fake que registra).
struct AclSink {
    void* ctx = nullptr;
    bool (*send)(void* ctx, uint16_t cid, const uint8_t* payload, uint16_t len) = nullptr;
};

// ------------------------------------------------------------------ A2DP Sink
struct SbcCaps {
    bool rate_16000 = false, rate_32000 = false, rate_44100 = false, rate_48000 = false;
    bool ch_mono = false, ch_dual = false, ch_stereo = false, ch_joint = false;
    bool blocks_4 = false, blocks_8 = false, blocks_12 = false, blocks_16 = false;
    bool subbands_4 = false, subbands_8 = false;
    bool alloc_loudness = false, alloc_snr = false;
    uint8_t bitpool_min = 0, bitpool_max = 0;
    bool valid = false;
};

// Parse das 4 bytes de codec info SBC (AVDTP Media Codec, codec SBC).
// Byte 0: taxas (bits 7-4) + modos de canal (bits 3-0); byte 1: blocos
// (bits 7-4), sub-bandas (bits 3-2), alocacao (bits 1-0); bytes 2-3:
// bitpool minimo/maximo.
inline bool parse_sbc_caps(const uint8_t* info, size_t n, SbcCaps& out) {
    out = SbcCaps{};
    if (!info || n < 4) return false;
    out.rate_16000 = (info[0] & 0x80) != 0;
    out.rate_32000 = (info[0] & 0x40) != 0;
    out.rate_44100 = (info[0] & 0x20) != 0;
    out.rate_48000 = (info[0] & 0x10) != 0;
    out.ch_mono = (info[0] & 0x08) != 0;
    out.ch_dual = (info[0] & 0x04) != 0;
    out.ch_stereo = (info[0] & 0x02) != 0;
    out.ch_joint = (info[0] & 0x01) != 0;
    out.blocks_4 = (info[1] & 0x80) != 0;
    out.blocks_8 = (info[1] & 0x40) != 0;
    out.blocks_12 = (info[1] & 0x20) != 0;
    out.blocks_16 = (info[1] & 0x10) != 0;
    out.subbands_4 = (info[1] & 0x08) != 0;
    out.subbands_8 = (info[1] & 0x04) != 0;
    out.alloc_loudness = (info[1] & 0x02) != 0;
    out.alloc_snr = (info[1] & 0x01) != 0;
    out.bitpool_min = info[2];
    out.bitpool_max = info[3];
    out.valid = (out.rate_44100 || out.rate_48000 || out.rate_32000 || out.rate_16000) &&
                (out.bitpool_max >= 2) && (out.bitpool_max >= out.bitpool_min);
    return out.valid;
}

// Escolha da configuracao: maior taxa comum (44,1 kHz primeiro),
// joint stereo, 16 blocos, 8 sub-bandas, loudness, bitpool 53
// limitado ao maximo do peer. Devolve false quando nao ha intersecao.
inline bool choose_sbc_config(const SbcCaps& peer, SbcCaps& cfg, uint8_t chosen_info[4]) {
    cfg = SbcCaps{};
    if (!peer.valid) return false;
    uint32_t rate = 0;
    uint8_t rate_bit = 0;
    if (peer.rate_44100) { rate = 44100; rate_bit = 0x20; }
    else if (peer.rate_48000) { rate = 48000; rate_bit = 0x10; }
    else if (peer.rate_32000) { rate = 32000; rate_bit = 0x40; }
    else if (peer.rate_16000) { rate = 16000; rate_bit = 0x80; }
    else return false;
    uint8_t ch_bit = 0;
    if (peer.ch_joint) ch_bit = 0x01;
    else if (peer.ch_stereo) ch_bit = 0x02;
    else if (peer.ch_dual) ch_bit = 0x04;
    else if (peer.ch_mono) ch_bit = 0x08;
    else return false;
    uint8_t blocks_bit = 0;
    if (peer.blocks_16) blocks_bit = 0x10;
    else if (peer.blocks_12) blocks_bit = 0x20;
    else if (peer.blocks_8) blocks_bit = 0x40;
    else if (peer.blocks_4) blocks_bit = 0x80;
    else return false;
    uint8_t sb_bit = peer.subbands_8 ? 0x04 : (peer.subbands_4 ? 0x08 : 0);
    if (!sb_bit) return false;
    uint8_t alloc_bit = peer.alloc_loudness ? 0x02 : (peer.alloc_snr ? 0x01 : 0);
    if (!alloc_bit) return false;
    uint8_t bp = 53;
    if (bp > peer.bitpool_max) bp = peer.bitpool_max;
    if (bp < peer.bitpool_min) bp = peer.bitpool_min;
    if (bp < 2) return false;
    chosen_info[0] = static_cast<uint8_t>(rate_bit | ch_bit);
    chosen_info[1] = static_cast<uint8_t>(blocks_bit | sb_bit | alloc_bit);
    chosen_info[2] = bp;  // minimo = maximo = bitpool escolhido
    chosen_info[3] = bp;
    cfg.valid = true;
    cfg.rate_44100 = (rate == 44100);
    cfg.rate_48000 = (rate == 48000);
    cfg.rate_32000 = (rate == 32000);
    cfg.rate_16000 = (rate == 16000);
    cfg.ch_joint = (ch_bit == 0x01);
    cfg.ch_stereo = (ch_bit == 0x02);
    cfg.ch_dual = (ch_bit == 0x04);
    cfg.ch_mono = (ch_bit == 0x08);
    cfg.bitpool_min = bp;
    cfg.bitpool_max = bp;
    return true;
}

enum class A2dpState : uint8_t {
    IDLE = 0,
    L2CAP_CONNECTING,  // Connect Request enviado, aguardando resposta
    L2CAP_CONFIGURING, // canal aberto, aguardando Config Response
    DISCOVERING,       // Discover enviado
    GETTING_CAPS,      // GetCapabilities enviado
    CONFIGURING,       // SetConfiguration enviado
    OPENING,           // Open enviado
    OPEN,              // stream aberto, parado
    STREAMING,         // Start aceito, midia fluindo
    SUSPENDED,         // Suspend aceito
    FAILED,
};

inline const char* a2dp_state_name(A2dpState s) {
    switch (s) {
        case A2dpState::L2CAP_CONNECTING: return "conectando L2CAP (AVDTP)";
        case A2dpState::L2CAP_CONFIGURING: return "configurando L2CAP";
        case A2dpState::DISCOVERING: return "descobrindo SEPs";
        case A2dpState::GETTING_CAPS: return "lendo capacidades SBC";
        case A2dpState::CONFIGURING: return "configurando SBC";
        case A2dpState::OPENING: return "abrindo stream";
        case A2dpState::OPEN: return "aberto (parado)";
        case A2dpState::STREAMING: return "transmitindo (sink)";
        case A2dpState::SUSPENDED: return "suspenso";
        case A2dpState::FAILED: return "falhou";
        default: return "ocioso";
    }
};

// AVDTP: sinais e tipos de mensagem (AVDTP §8).
static constexpr uint8_t AVDTP_DISCOVER = 0x01, AVDTP_GET_CAPS = 0x02;
static constexpr uint8_t AVDTP_SET_CONFIG = 0x03, AVDTP_OPEN = 0x06;
static constexpr uint8_t AVDTP_START = 0x07, AVDTP_CLOSE = 0x08;
static constexpr uint8_t AVDTP_SUSPEND = 0x09, AVDTP_ABORT = 0x0A;
static constexpr uint8_t AVDTP_MSG_COMMAND = 0x00, AVDTP_MSG_ACCEPT = 0x02, AVDTP_MSG_REJECT = 0x03;

class A2dpSink {
public:
    void bind(AclSink* sink) { sink_ = sink; }
    A2dpState state() const { return state_; }
    const char* last_error() const { return error_; }
    const SbcCaps& peer_caps() const { return peer_caps_; }
    const SbcCaps& config() const { return config_; }
    uint32_t frames_ok() const { return frames_ok_; }
    uint32_t frames_bad() const { return frames_bad_; }
    uint32_t packets_lost() const { return packets_lost_; }
    uint64_t media_bytes() const { return media_bytes_; }
    uint32_t sample_rate() const {
        if (config_.rate_44100) return 44100;
        if (config_.rate_48000) return 48000;
        if (config_.rate_32000) return 32000;
        if (config_.rate_16000) return 16000;
        return 0;
    }
    uint8_t acp_seid() const { return acp_seid_; }
    uint16_t scid() const { return scid_; }
    uint16_t dcid() const { return dcid_; }
    // true quando o peer enviou Config Request e foi respondido.
    bool peer_config_ok() const { return peer_cfg_ok_; }

    // Gate de criptografia (C1 P0-5): quando armado, o sink so inicia
    // com o enlace criptografado. O coordenador (btui) arma o gate e
    // espelha `ssp->encrypted()` aqui; sem coordenador, o gate fica
    // desligado (uso standalone/teste) — nunca ligado em silencio.
    void require_encryption(bool on) { require_encrypted_ = on; }
    void set_link_encrypted(bool on) { link_encrypted_ = on; }
    bool link_encrypted() const { return link_encrypted_; }
    // Reinicia a MAQUINA (desligar/esquecer): volta ao ocioso e limpa
    // o comando pendente e a sequencia de midia. Contadores mantidos.
    void reset() {
        state_ = A2dpState::IDLE;
        peer_cfg_ok_ = false;
        has_pending_ = false;
        pending_label_ = 0;
        pending_signal_ = 0;
        have_seq_ = false;
        have_ssrc_ = false;
    }

    // Inicia: L2CAP Connect Request (PSM AVDTP) no canal de sinalizacao.
    bool start() {
        if (require_encrypted_ && !link_encrypted_)
            return fail("enlace sem criptografia: A2DP recusado");
        if (state_ != A2dpState::IDLE && state_ != A2dpState::FAILED) return fail("A2DP ja iniciado");
        state_ = A2dpState::L2CAP_CONNECTING;
        peer_cfg_ok_ = false;
        ident_ = 1;
        scid_ = 0x0040;
        uint8_t params[4] = {0x19, 0x00, 0x40, 0x00};  // PSM 0x0019, SCID 0x0040
        uint8_t sig[8];
        size_t n = build_sig(0x02, ident_, params, 4, sig, sizeof(sig));
        if (!send_signaling(sig, n)) return fail("falha ao enviar L2CAP Connect Request");
        return true;
    }

    // Alimenta UM quadro L2CAP recebido (payload apos o cabecalho
    // L2CAP, isto e, o conteudo do canal `cid`).
    bool feed_l2cap(uint16_t cid, const uint8_t* payload, size_t len) {
        if (!payload || len == 0) return false;
        if (cid == L2CAP_CID_SIGNALING) return feed_signaling(payload, len);
        if (cid == scid_ && state_ != A2dpState::IDLE) return feed_avdtp(payload, len);
        return false;
    }

    // Alimenta UM pacote de midia AVDTP (payload do canal AVDTP, apos
    // o cabecalho L2CAP). So vale em STREAMING.
    bool feed_media(const uint8_t* payload, size_t len) {
        if (state_ != A2dpState::STREAMING) return false;
        if (!payload || len < 12) { ++frames_bad_; return false; }
        if ((payload[0] >> 6) != 2) { ++frames_bad_; return false; }  // versao RTP != 2
        // [WIFI-BT 2026-12-08] C2 P2-5: payload type RTP do AVDTP/SBC e
        // 96 (0x60, marker 0). Outro PT nao e midia SBC deste sink.
        if ((payload[1] & 0x7F) != 96) { ++frames_bad_; return false; }
        // SSRC (bytes 8..11): fixo por stream; trocar no meio do fluxo
        // e pacote de outra fonte — rejeitado e contado.
        uint32_t ssrc = (static_cast<uint32_t>(payload[8]) << 24) |
                        (static_cast<uint32_t>(payload[9]) << 16) |
                        (static_cast<uint32_t>(payload[10]) << 8) |
                        static_cast<uint32_t>(payload[11]);
        if (have_ssrc_ && ssrc != ssrc_) { ++frames_bad_; return false; }
        ssrc_ = ssrc;
        have_ssrc_ = true;
        uint16_t seq = static_cast<uint16_t>((payload[2] << 8) | payload[3]);
        if (have_seq_ && seq != static_cast<uint16_t>(last_seq_ + 1)) ++packets_lost_;
        last_seq_ = seq;
        have_seq_ = true;
        media_bytes_ += len;
        // Quadros SBC apos o cabecalho RTP-like de 12 bytes.
        size_t off = 12;
        bool any = false;
        while (off < len) {
            bt::SbcHeader hdr{};
            if (!bt::parse_sbc_header(payload + off, len - off, hdr)) { ++frames_bad_; return false; }
            if (off + hdr.frame_bytes > len) { ++frames_bad_; return false; }
            if (!bt::validate_sbc_crc(payload + off, hdr.frame_bytes)) { ++frames_bad_; return false; }
            ++frames_ok_;
            any = true;
            off += hdr.frame_bytes;
        }
        return any;
    }

    bool suspend() {
        if (state_ != A2dpState::STREAMING) return fail("sem stream ativo para suspender");
        return send_avdtp_cmd(AVDTP_SUSPEND, acp_seid_, nullptr, 0);
    }
    bool close() {
        if (state_ == A2dpState::IDLE) return fail("A2DP ocioso");
        return send_avdtp_cmd(AVDTP_CLOSE, acp_seid_, nullptr, 0);
    }

private:
    bool fail(const char* msg) {
        kstd::strcpy_safe(error_, msg, sizeof(error_));
        state_ = A2dpState::FAILED;
        return false;
    }
    bool send_signaling(const uint8_t* sig, size_t n) {
        if (!sink_ || !sink_->send) return fail("A2DP sem sink L2CAP");
        return sink_->send(sink_->ctx, L2CAP_CID_SIGNALING, sig, static_cast<uint16_t>(n));
    }
    bool send_avdtp(const uint8_t* data, size_t n) {
        if (!sink_ || !sink_->send) return fail("A2DP sem sink L2CAP");
        return sink_->send(sink_->ctx, dcid_, data, static_cast<uint16_t>(n));
    }
    // Comando AVDTP de sinal unico: [label|single|command][signal][seid<<2][params...]
    // [WIFI-BT 2026-12-08] C1 P2-5: registra o (label, signal) do ultimo
    // comando — a resposta so vale quando casa com ele.
    bool send_avdtp_cmd(uint8_t signal, uint8_t seid, const uint8_t* params, size_t plen) {
        uint8_t buf[16];
        if (3 + plen > sizeof(buf)) return fail("comando AVDTP grande demais");
        label_ = static_cast<uint8_t>((label_ + 1) & 0x0F);
        buf[0] = static_cast<uint8_t>((label_ << 4) | AVDTP_MSG_COMMAND);
        buf[1] = signal;
        buf[2] = static_cast<uint8_t>(seid << 2);
        if (plen && params) memcpy(buf + 3, params, plen);
        pending_label_ = label_;
        pending_signal_ = signal;
        has_pending_ = true;
        return send_avdtp(buf, 3 + plen);
    }
    bool feed_signaling(const uint8_t* p, size_t len) {
        if (len < 4) return false;
        uint8_t code = p[0];
        uint8_t ident = p[1];
        uint16_t plen = static_cast<uint16_t>(p[2] | (p[3] << 8));
        if (static_cast<size_t>(4 + plen) > len) return false;
        const uint8_t* q = p + 4;
        if (code == 0x03 && state_ == A2dpState::L2CAP_CONNECTING) {  // Connect Response
            if (plen < 8) return false;
            dcid_ = static_cast<uint16_t>(q[0] | (q[1] << 8));
            uint16_t result = static_cast<uint16_t>(q[4] | (q[5] << 8));
            if (result != 0) return fail("L2CAP recusou a conexao AVDTP");
            // Config Request: opcao MTU (tipo 1, 2 bytes, 1024).
            uint8_t params[8] = {0x40, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x04};
            uint8_t sig[12];
            size_t n = build_sig(0x04, ++ident_, params, 8, sig, sizeof(sig));
            state_ = A2dpState::L2CAP_CONFIGURING;
            return send_signaling(sig, n);
        }
        // [WIFI-BT 2026-12-08] Config Request do peer: a versao anterior
        // ignorava (o peer conforme a especificacao sempre envia um, e
        // sem a resposta o canal nunca completa a configuracao do lado
        // dele). Responde sucesso ecoando o DCID do pedido. Vale em
        // qualquer estado apos o canal existir; nao muda o fluxo quando
        // o peer so responde (caso coberto pelos testes da v2.2).
        if (code == 0x04 && state_ != A2dpState::IDLE && state_ != A2dpState::FAILED &&
            state_ != A2dpState::L2CAP_CONNECTING) {
            if (plen < 4) return false;
            uint8_t params[6] = {q[0], q[1], 0x00, 0x00, 0x00, 0x00};  // DCID, flags 0, result 0
            uint8_t sig[10];
            size_t n = build_sig(0x05, ident, params, 6, sig, sizeof(sig));
            peer_cfg_ok_ = true;
            return send_signaling(sig, n);
        }
        if (code == 0x05 && state_ == A2dpState::L2CAP_CONFIGURING) {  // Config Response
            if (plen < 6) return false;
            uint16_t result = static_cast<uint16_t>(q[4] | (q[5] << 8));
            if (result != 0) return fail("L2CAP recusou a configuracao AVDTP");
            // Discover (AVDTP) no canal aberto.
            uint8_t buf[2];
            label_ = static_cast<uint8_t>((label_ + 1) & 0x0F);
            buf[0] = static_cast<uint8_t>((label_ << 4) | AVDTP_MSG_COMMAND);
            buf[1] = AVDTP_DISCOVER;
            pending_label_ = label_;
            pending_signal_ = AVDTP_DISCOVER;
            has_pending_ = true;
            state_ = A2dpState::DISCOVERING;
            return send_avdtp(buf, 2);
        }
        // [WIFI-BT 2026-12-08] Disconnect Request do peer: responde e
        // volta ao ocioso (antes so a resposta era tratada).
        if (code == 0x06 && state_ != A2dpState::IDLE && state_ != A2dpState::FAILED) {
            if (plen < 4) return false;
            uint8_t params[4] = {q[0], q[1], q[2], q[3]};  // DCID + SCID ecoados
            uint8_t sig[8];
            size_t n = build_sig(0x07, ident, params, 4, sig, sizeof(sig));
            state_ = A2dpState::IDLE;
            peer_cfg_ok_ = false;
            return send_signaling(sig, n);
        }
        if (code == 0x07) {  // Disconnect Response: volta ao ocioso
            state_ = A2dpState::IDLE;
            peer_cfg_ok_ = false;
            return true;
        }
        return false;
    }
    bool feed_avdtp(const uint8_t* p, size_t len) {
        if (len < 2) return false;
        uint8_t msg_type = static_cast<uint8_t>(p[0] & 0x03);
        uint8_t signal = p[1];
        // [WIFI-BT 2026-12-08] C1 P2-5: a resposta so vale quando o
        // (label, signal) casa com o ultimo comando enviado. Um Accept
        // repetido/forjado (ex.: START antigo) e ignorado, sem mudar o
        // estado; um Reject fora de contexto tambem nao falha o sink.
        uint8_t label = static_cast<uint8_t>(p[0] >> 4);
        if (!has_pending_ || label != pending_label_ || signal != pending_signal_) return false;
        has_pending_ = false;
        if (msg_type == AVDTP_MSG_REJECT) return fail("AVDTP rejeitou o comando");
        if (msg_type != AVDTP_MSG_ACCEPT) return false;
        switch (signal) {
            case AVDTP_DISCOVER: {
                if (state_ != A2dpState::DISCOVERING || len < 4) return false;
                // Resposta: pares de 2 bytes por SEP; byte 0: SEID<<2 |
                // in_use<<1; byte 1: media_type<<4 | tsep<<3. Procura um
                // SEP sink de audio (media 0, tsep 1).
                acp_seid_ = 0;
                for (size_t i = 2; i + 1 < len; i += 2) {
                    uint8_t seid = static_cast<uint8_t>(p[i] >> 2);
                    uint8_t media = static_cast<uint8_t>(p[i + 1] >> 4);
                    uint8_t tsep = static_cast<uint8_t>((p[i + 1] >> 3) & 1);
                    if (media == 0 && tsep == 1 && seid != 0) { acp_seid_ = seid; break; }
                }
                if (!acp_seid_) return fail("nenhum SEP sink de audio no source");
                state_ = A2dpState::GETTING_CAPS;
                return send_avdtp_cmd(AVDTP_GET_CAPS, acp_seid_, nullptr, 0);
            }
            case AVDTP_GET_CAPS: {
                if (state_ != A2dpState::GETTING_CAPS || len < 3) return false;
                // Categorias de servico: [categoria, LOSC, dados...].
                // Media Codec (0x07): [0x07, len, media_type, codec, info...]
                const uint8_t* q = p + 2;
                size_t n = len - 2;
                bool found = false;
                size_t i = 0;
                while (i + 2 <= n) {
                    uint8_t cat = q[i], losc = q[i + 1];
                    if (i + 2 + losc > n) break;
                    if (cat == 0x07 && losc >= 4 && q[i + 2] == 0x00 && q[i + 3] == 0x00) {
                        if (parse_sbc_caps(q + i + 4, losc - 2, peer_caps_)) found = true;
                        break;
                    }
                    i += 2 + losc;
                }
                if (!found) return fail("source sem capacidade SBC");
                uint8_t info[4];
                if (!choose_sbc_config(peer_caps_, config_, info)) return fail("sem configuracao SBC comum");
                // SetConfiguration: [acp_seid<<2][int_seid<<2][Media Transport][Media Codec + info]
                uint8_t params[11];
                params[0] = static_cast<uint8_t>(1 << 2);  // INT SEID 1 (nosso SEP sink)
                params[1] = 0x01; params[2] = 0x00;         // Media Transport, vazio
                params[3] = 0x07; params[4] = 0x06;         // Media Codec, 6 bytes
                params[5] = 0x00;                          // media type audio
                params[6] = 0x00;                          // codec SBC
                memcpy(params + 7, info, 4);
                state_ = A2dpState::CONFIGURING;
                return send_avdtp_cmd(AVDTP_SET_CONFIG, acp_seid_, params, 11);
            }
            case AVDTP_SET_CONFIG: {
                if (state_ != A2dpState::CONFIGURING) return false;
                if (!send_avdtp_cmd(AVDTP_OPEN, acp_seid_, nullptr, 0)) return false;
                state_ = A2dpState::OPENING;
                return true;
            }
            case AVDTP_OPEN: {
                if (state_ != A2dpState::OPENING) return false;
                state_ = A2dpState::OPEN;
                return send_avdtp_cmd(AVDTP_START, acp_seid_, nullptr, 0);
            }
            case AVDTP_START: {
                if (state_ != A2dpState::OPEN) return false;
                state_ = A2dpState::STREAMING;
                return true;
            }
            case AVDTP_SUSPEND: {
                if (state_ != A2dpState::STREAMING) return false;
                state_ = A2dpState::SUSPENDED;
                return true;
            }
            case AVDTP_CLOSE: {
                if (state_ == A2dpState::IDLE) return false;
                state_ = A2dpState::IDLE;
                return true;
            }
            default: return false;
        }
    }

    AclSink* sink_ = nullptr;
    A2dpState state_ = A2dpState::IDLE;
    bool peer_cfg_ok_ = false;
    uint8_t ident_ = 0, label_ = 0;
    // Ultimo comando AVDTP enviado (C1 P2-5): a resposta so vale
    // quando (label, signal) casa com ele.
    uint8_t pending_label_ = 0, pending_signal_ = 0;
    bool has_pending_ = false;
    // Gate de criptografia (C1 P0-5): armado pelo coordenador.
    bool require_encrypted_ = false, link_encrypted_ = false;
    uint16_t scid_ = 0, dcid_ = 0;
    uint8_t acp_seid_ = 0;
    SbcCaps peer_caps_{}, config_{};
    uint32_t frames_ok_ = 0, frames_bad_ = 0, packets_lost_ = 0;
    uint64_t media_bytes_ = 0;
    uint16_t last_seq_ = 0;
    bool have_seq_ = false;
    // SSRC da stream de midia (C2 P2-5): fixo por stream.
    uint32_t ssrc_ = 0;
    bool have_ssrc_ = false;
    char error_[96] = "";
};

// ------------------------------------------------------------------ HFP (HF)
// Hands-Free Profile v1.8, lado Hands-Free. Service Level Connection:
//   HF -> AG: AT+BRSF=<hf features>
//   AG -> HF: +BRSF: <ag features>, OK
//   HF -> AG: AT+CIND=?  |  AG -> HF: +CIND: (...), OK
//   HF -> AG: AT+CIND?   |  AG -> HF: +CIND: <valores>, OK
//   HF -> AG: AT+CMER=3,0,0,1  |  AG -> HF: OK
// Depois: +CIEV assincronos, RING, AT+VGS/VGM, ATA/AT+CHUP.
// Audio SCO/eSCO: NAO implementado (isocrono USB ausente) —
// `audio_sco()` e sempre false.
struct HfpSink {
    void* ctx = nullptr;
    void (*send)(void* ctx, const char* line) = nullptr;  // linha AT com \r
};

enum class HfpSlc : uint8_t { IDLE = 0, WAIT_BRSF, WAIT_CIND_TEST, WAIT_CIND_READ, WAIT_CMER, READY };
enum class HfpCall : uint8_t { IDLE = 0, RINGING, ACTIVE, HELD };

inline const char* hfp_slc_name(HfpSlc s) {
    switch (s) {
        case HfpSlc::WAIT_BRSF: return "aguardando +BRSF";
        case HfpSlc::WAIT_CIND_TEST: return "aguardando +CIND=?";
        case HfpSlc::WAIT_CIND_READ: return "aguardando +CIND?";
        case HfpSlc::WAIT_CMER: return "aguardando +CMER";
        case HfpSlc::READY: return "SLC pronta";
        default: return "ocioso";
    }
}

class HfpHf {
public:
    // Features HF anunciadas (bits HFP §5.4): 0 EC/NR, 1 chamada em
    // espera/3-way, 2 CLI, 4 volume remoto, 6 controle de chamada
    // avancado, 7 negociacao de codec.
    static constexpr uint16_t HF_FEATURES = (1 << 0) | (1 << 1) | (1 << 2) |
                                            (1 << 4) | (1 << 6) | (1 << 7);
    void bind(HfpSink* sink) { sink_ = sink; }
    HfpSlc slc() const { return slc_; }
    HfpCall call() const { return call_; }
    bool slc_ready() const { return slc_ == HfpSlc::READY; }
    bool audio_sco() const { return false; }  // sem isocrono USB: sem audio SCO
    const char* last_error() const { return error_; }
    const char* last_event() const { return last_event_; }
    uint16_t ag_features() const { return ag_features_; }
    int speaker_gain() const { return speaker_gain_; }
    int mic_gain() const { return mic_gain_; }
    int ind_service() const { return ind_service_; }
    int ind_call() const { return ind_call_; }
    int ind_callsetup() const { return ind_callsetup_; }
    int ind_signal() const { return ind_signal_; }
    int ind_battchg() const { return ind_battchg_; }
    uint32_t rings() const { return rings_; }
    const char* clip_number() const { return clip_; }

    // Gate de criptografia (C1 P0-5): igual ao do A2DP — quando armado,
    // a SLC so abre com o enlace criptografado. O coordenador (btui)
    // arma o gate e espelha `ssp->encrypted()` aqui.
    void require_encryption(bool on) { require_encrypted_ = on; }
    void set_link_encrypted(bool on) { link_encrypted_ = on; }
    bool link_encrypted() const { return link_encrypted_; }
    // Reinicia a MAQUINA (desligar/esquecer): SLC e chamada voltam ao
    // ocioso e as respostas intermediarias pendentes sao descartadas.
    // Indicadores e ganhos sao mantidos (ultimo estado conhecido).
    void reset() {
        slc_ = HfpSlc::IDLE;
        call_ = HfpCall::IDLE;
        brsf_seen_ = false;
        cind_test_seen_ = false;
        cind_read_seen_ = false;
        line_len_ = 0;
    }

    // Abre a SLC (a RFCOMM ja deve estar conectada pelo chamador).
    bool start_slc() {
        if (require_encrypted_ && !link_encrypted_)
            return fail("enlace sem criptografia: HFP recusado");
        if (slc_ != HfpSlc::IDLE) return fail("SLC ja iniciada");
        slc_ = HfpSlc::WAIT_BRSF;
        brsf_seen_ = false;
        cind_test_seen_ = false;
        cind_read_seen_ = false;
        char line[32] = "AT+BRSF=";
        char num[8] = "";
        kstd::u64_to_str(HF_FEATURES, num);
        kstd::strcat_safe(line, num, sizeof(line));
        return send_at(line);
    }

    // Alimenta bytes vindos do AG (RFCOMM). Linhas terminam em \r\n.
    bool feed(const uint8_t* data, size_t len) {
        if (!data) return false;
        for (size_t i = 0; i < len; ++i) {
            char c = static_cast<char>(data[i]);
            if (c == '\r' || c == '\n') {
                if (line_len_ > 0) {
                    line_[line_len_] = 0;
                    // [WIFI-BT 2026-12-08] A linha e consumida mesmo
                    // quando falha: sem este reset, a linha que falhou
                    // ficava no buffer e envenenava todos os feeds
                    // seguintes (ex.: "OK" sem +BRSF colava na proxima
                    // linha e o +BRSF nunca era registrado).
                    const bool ok_line = feed_line(line_);
                    line_len_ = 0;
                    if (!ok_line) return false;
                }
            } else if (line_len_ + 1 < sizeof(line_)) {
                line_[line_len_++] = c;
            } else {
                return fail("linha AT maior que o buffer");
            }
        }
        return true;
    }

    bool set_speaker_volume(int gain) {
        if (!slc_ready()) return fail("SLC nao pronta");
        if (gain < 0) gain = 0;
        if (gain > 15) gain = 15;
        speaker_gain_ = gain;
        char line[16] = "AT+VGS=";
        char num[8] = "";
        kstd::u64_to_str(static_cast<uint64_t>(gain), num);
        kstd::strcat_safe(line, num, sizeof(line));
        return send_at(line);
    }
    bool set_mic_volume(int gain) {
        if (!slc_ready()) return fail("SLC nao pronta");
        if (gain < 0) gain = 0;
        if (gain > 15) gain = 15;
        mic_gain_ = gain;
        char line[16] = "AT+VGM=";
        char num[8] = "";
        kstd::u64_to_str(static_cast<uint64_t>(gain), num);
        kstd::strcat_safe(line, num, sizeof(line));
        return send_at(line);
    }
    bool answer() {
        if (call_ != HfpCall::RINGING) return fail("sem chamada tocando");
        return send_at("ATA");
    }
    bool hangup() {
        if (call_ == HfpCall::IDLE) return fail("sem chamada ativa");
        return send_at("AT+CHUP");
    }
    bool dial(const char* number) {
        if (!slc_ready()) return fail("SLC nao pronta");
        if (!number || !*number) return fail("numero vazio");
        size_t n = kstd::strlen(number);
        if (n > 31) return fail("numero grande demais");
        for (size_t i = 0; i < n; ++i) {
            char c = number[i];
            if (!((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#')) return fail("numero invalido");
        }
        char line[40] = "ATD";
        kstd::strcat_safe(line, number, sizeof(line));
        kstd::strcat_safe(line, ";", sizeof(line));
        return send_at(line);
    }

private:
    bool fail(const char* msg) {
        kstd::strcpy_safe(error_, msg, sizeof(error_));
        return false;
    }
    void note(const char* msg) { kstd::strcpy_safe(last_event_, msg, sizeof(last_event_)); }
    bool send_at(const char* line) {
        if (!sink_ || !sink_->send) return fail("HFP sem sink AT");
        sink_->send(sink_->ctx, line);
        return true;
    }
    // "+BRSF: 63" -> 63 ; "+CIND: 1,0,0,3,0" -> valores por ordem.
    static bool parse_uint_after_colon(const char* line, uint32_t& out) {
        const char* p = line;
        while (*p && *p != ':') ++p;
        if (!*p) return false;
        ++p;
        while (*p == ' ') ++p;
        if (*p < '0' || *p > '9') return false;
        uint32_t v = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + static_cast<uint32_t>(*p - '0'); ++p; }
        out = v;
        return true;
    }
    bool feed_line(const char* line) {
        if (kstd::starts_with(line, "+BRSF:")) {
            // Resposta intermediaria: so vale em WAIT_BRSF e so
            // registra. O proximo comando (AT+CIND=?) vai no OK — e o
            // OK so avanca quando o +BRSF chegou (C1 P2-4).
            if (slc_ != HfpSlc::WAIT_BRSF) return true;
            uint32_t v = 0;
            if (!parse_uint_after_colon(line, v)) return fail("+BRSF malformado");
            ag_features_ = static_cast<uint16_t>(v);
            brsf_seen_ = true;
            return true;
        }
        if (kstd::starts_with(line, "+CIND:")) {
            if (kstd::contains(line, "(")) {
                // Forma de teste (+CIND=?): so vale em WAIT_CIND_TEST.
                if (slc_ == HfpSlc::WAIT_CIND_TEST) cind_test_seen_ = true;
                return true;
            }
            // Forma de leitura (+CIND?): so vale em WAIT_CIND_READ.
            if (slc_ == HfpSlc::WAIT_CIND_READ) {
                // Valores na ordem: service, call, callsetup, signal,
                // roam, battchg, callheld.
                uint32_t v[7] = {};
                int n = 0;
                const char* p = line;
                while (*p && *p != ':') ++p;
                if (*p) ++p;
                while (*p && n < 7) {
                    while (*p == ' ' || *p == ',') ++p;
                    if (*p < '0' || *p > '9') break;
                    uint32_t x = 0;
                    while (*p >= '0' && *p <= '9') { x = x * 10 + static_cast<uint32_t>(*p - '0'); ++p; }
                    v[n++] = x;
                }
                if (n >= 6) {
                    // [WIFI-BT 2026-12-08] C1 P2-4: intervalos HFP
                    // §5.4 (service 0-1, call 0-1, callsetup 0-3,
                    // signal 0-5, roam 0-1, battchg 0-5, callheld 0-2).
                    // Valor fora do intervalo e AG com bug ou forjado.
                    static const uint32_t kMax[7] = {1, 1, 3, 5, 1, 5, 2};
                    for (int k = 0; k < n; ++k)
                        if (v[k] > kMax[k]) return fail("indicador +CIND fora do intervalo");
                    ind_service_ = static_cast<int>(v[0]);
                    ind_call_ = static_cast<int>(v[1]);
                    ind_callsetup_ = static_cast<int>(v[2]);
                    ind_signal_ = static_cast<int>(v[3]);
                    ind_battchg_ = static_cast<int>(v[5]);
                    cind_read_seen_ = true;
                }
            }
            return true;
        }
        if (kstd::starts_with(line, "+CIEV:")) {
            uint32_t vals[2] = {};
            int n = 0;
            const char* p = line;
            while (*p && *p != ':') ++p;
            if (*p) ++p;
            while (*p && n < 2) {
                while (*p == ' ' || *p == ',') ++p;
                if (*p < '0' || *p > '9') break;
                uint32_t x = 0;
                while (*p >= '0' && *p <= '9') { x = x * 10 + static_cast<uint32_t>(*p - '0'); ++p; }
                vals[n++] = x;
            }
            if (n == 2) {
                // [WIFI-BT 2026-12-08] C1 P2-4: indicador 1-7 e valor
                // dentro do intervalo do indicador; fora disso, o
                // +CIEV e ignorado como forjado/com bug (falha o feed).
                static const uint32_t kMax[8] = {0, 1, 1, 3, 5, 1, 5, 2};
                if (vals[0] < 1 || vals[0] > 7) return true;  // indicador desconhecido: ignora
                if (vals[1] > kMax[vals[0]]) return fail("indicador +CIEV fora do intervalo");
                switch (vals[0]) {
                    case 1: ind_service_ = static_cast<int>(vals[1]); break;
                    case 2: ind_call_ = static_cast<int>(vals[1]); call_ = vals[1] ? HfpCall::ACTIVE : HfpCall::IDLE; break;
                    case 3: ind_callsetup_ = static_cast<int>(vals[1]); break;
                    case 4: ind_signal_ = static_cast<int>(vals[1]); break;
                    case 6: ind_battchg_ = static_cast<int>(vals[1]); break;
                    default: break;
                }
                note("+CIEV recebido");
            }
            return true;
        }
        if (kstd::starts_with(line, "+CLIP:")) {
            // +CLIP: "<numero>",129,... — guarda so o numero entre aspas.
            const char* q = line;
            while (*q && *q != '"') ++q;
            if (*q) {
                ++q;
                size_t i = 0;
                while (*q && *q != '"' && i + 1 < sizeof(clip_)) clip_[i++] = *q++;
                clip_[i] = 0;
            }
            note("chamada com identificador");
            return true;
        }
        if (kstd::streq(line, "RING")) {
            call_ = HfpCall::RINGING;
            ++rings_;
            note("tocando");
            return true;
        }
        if (kstd::streq(line, "OK")) {
            // Avanco da SLC: cada OK so libera o proximo comando quando
            // a resposta intermediaria correspondente ja chegou (C1
            // P2-4). Um AG que manda so OKs nao ganha SLC "pronta".
            switch (slc_) {
                case HfpSlc::WAIT_BRSF:
                    if (!brsf_seen_) return fail("OK sem +BRSF");
                    slc_ = HfpSlc::WAIT_CIND_TEST; return send_at("AT+CIND=?");
                case HfpSlc::WAIT_CIND_TEST:
                    if (!cind_test_seen_) return fail("OK sem +CIND=?");
                    slc_ = HfpSlc::WAIT_CIND_READ; return send_at("AT+CIND?");
                case HfpSlc::WAIT_CIND_READ:
                    if (!cind_read_seen_) return fail("OK sem +CIND?");
                    slc_ = HfpSlc::WAIT_CMER; return send_at("AT+CMER=3,0,0,1");
                case HfpSlc::WAIT_CMER: slc_ = HfpSlc::READY; note("SLC pronta"); break;
                default: break;
            }
            return true;
        }
        if (kstd::streq(line, "ERROR")) return fail("AG respondeu ERROR");
        return true;  // linha desconhecida: ignora
    }

    HfpSink* sink_ = nullptr;
    HfpSlc slc_ = HfpSlc::IDLE;
    HfpCall call_ = HfpCall::IDLE;
    // Respostas intermediarias ja recebidas no passo corrente da SLC
    // (C1 P2-4): o OK so avanca quando a correspondente chegou.
    bool brsf_seen_ = false, cind_test_seen_ = false, cind_read_seen_ = false;
    // Gate de criptografia (C1 P0-5): armado pelo coordenador.
    bool require_encrypted_ = false, link_encrypted_ = false;
    uint16_t ag_features_ = 0;
    int speaker_gain_ = 0, mic_gain_ = 0;
    int ind_service_ = 0, ind_call_ = 0, ind_callsetup_ = 0, ind_signal_ = 0, ind_battchg_ = 0;
    uint32_t rings_ = 0;
    char clip_[32] = "";
    // [v2.2-DRIVERS 2026-12-06] 256 bytes, nao 128: a resposta
    // `+CIND=?` de um AG padrao (7 indicadores) tem ~130-160 bytes e
    // estourava o buffer antigo, falhando o SLC. Linhas maiores que
    // isso continuam sendo recusadas (fail), nao truncadas em silencio.
    char line_[256] = "";
    size_t line_len_ = 0;
    char error_[96] = "";
    char last_event_[64] = "";
};

}  // namespace btprof
