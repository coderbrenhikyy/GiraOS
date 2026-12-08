#pragma once
// GiraLink L1 — estado compartilhado agente <-> desktop Goose (passo 10).
// Fonte unica de verdade da pilula de status. O agente escreve; o desktop
// so le. Nenhum segredo aqui: nem device_key, nem session_key, nem o
// codigo em claro fora do momento de pareamento (o codigo aparece porque
// o Henrique precisa le-lo na tela — e so ai).
#include "../../include/types.hpp"

namespace giralink {

enum class LinkState : uint8_t {
    OFF = 0,             // desligado (kill switch / gira_link=off)
    NO_NET,              // sem link Ethernet nem ancoragem
    NO_DHCP,             // link ok, sem IP
    UNPAIRED,            // aguardando pareamento (codigo na tela)
    PAIRED,              // pareado, antes do 1o poll
    POLLING,             // conectado, poll ativo
    BACKOFF,             // falha de rede, aguardando proxima tentativa
    SESSION_EXPIRED,     // sessao de 8 h expirou
    DENIED,              // token do aparelho negado (parear de novo)
};

struct AgentStatus {
    LinkState state = LinkState::OFF;
    bool     enabled = true;         // false = kill switch / gira_link=off
    char     device_id[33] = "";
    uint64_t last_sync_ms = 0;        // ultimo poll com resposta valida
    uint64_t session_expires_ms = 0;  // 0 = sem sessao
    uint32_t pairing_code = 0;        // so valido quando code_active
    bool     code_active = false;
    uint64_t backoff_wait_s = 0;      // segundos ate a proxima tentativa
    uint64_t jobs_done = 0;
    uint64_t jobs_refused = 0;
    // F20: indicador de captura de tela. O operador pode capturar a tela a
    // qualquer momento da sessao; a pilula mostra a captura em andamento e
    // por 10 s depois dela, para o usuario no aparelho perceber.
    bool     screenshot_in_progress = false;
    uint64_t screenshot_ms = 0;  // epoch ms da ultima captura (0 = nenhuma)
};

inline const char* link_state_str(LinkState s) {
    switch (s) {
        case LinkState::OFF: return "desligado";
        case LinkState::NO_NET: return "sem rede";
        case LinkState::NO_DHCP: return "sem rede (sem DHCP)";
        case LinkState::UNPAIRED: return "aguardando pareamento";
        case LinkState::PAIRED: return "pareado";
        case LinkState::POLLING: return "conectado";
        case LinkState::BACKOFF: return "sem rede";
        case LinkState::SESSION_EXPIRED: return "sessao expirada";
        case LinkState::DENIED: return "acesso negado";
    }
    return "?";
}

// Texto da pilula. Formato relativo ("ha 3 s", "expira em 7 h 58 min") em
// vez de hora absoluta: evita mostrar hora errada quando o fuso/RTC nao
// esta certo (R3). Ex.: "GiraLink: conectado - ultima sync ha 3 s - sessao expira em 7 h 58 min".
// Em pareamento: "GiraLink: aguardando pareamento - codigo 482 913".
inline size_t pill_text(const AgentStatus& st, uint64_t now_ms, char* out, size_t cap) {
    out[0] = 0;
    kstd::strcpy_safe(out, "GiraLink: ", cap);
    kstd::strcat_safe(out, link_state_str(st.state), cap);
    if (st.state == LinkState::UNPAIRED && st.code_active) {
        char code[8];
        // Reaproveita a formatacao com espaco (identidade.hpp) sem incluir o header:
        // 6 digitos com espaco apos o 3o.
        char d[7];
        uint32_t c = st.pairing_code;
        for (int i = 5; i >= 0; --i) { d[i] = static_cast<char>('0' + (c % 10)); c /= 10; }
        d[6] = 0;
        code[0] = d[0]; code[1] = d[1]; code[2] = d[2]; code[3] = ' ';
        code[4] = d[3]; code[5] = d[4]; code[6] = d[5]; code[7] = 0;
        kstd::strcat_safe(out, " - codigo ", cap);
        kstd::strcat_safe(out, code, cap);
        return kstd::strlen(out);
    }
    if (st.state == LinkState::BACKOFF && st.backoff_wait_s) {
        kstd::strcat_safe(out, " - tentando de novo em ", cap);
        kstd::cat_u64(out, st.backoff_wait_s, cap);
        kstd::strcat_safe(out, " s", cap);
        return kstd::strlen(out);
    }
    if (st.last_sync_ms && now_ms >= st.last_sync_ms) {
        uint64_t ago = (now_ms - st.last_sync_ms) / 1000;
        kstd::strcat_safe(out, " - ultima sync ha ", cap);
        kstd::cat_u64(out, ago, cap);
        kstd::strcat_safe(out, " s", cap);
    }
    if (st.screenshot_in_progress) {
        kstd::strcat_safe(out, " - captura de tela em andamento", cap);
    } else if (st.screenshot_ms && now_ms >= st.screenshot_ms &&
               now_ms - st.screenshot_ms < 10000) {
        kstd::strcat_safe(out, " - captura de tela ha ", cap);
        kstd::cat_u64(out, (now_ms - st.screenshot_ms) / 1000, cap);
        kstd::strcat_safe(out, " s", cap);
    }
    if (st.session_expires_ms && now_ms < st.session_expires_ms) {
        uint64_t left_min = (st.session_expires_ms - now_ms) / 60000;
        kstd::strcat_safe(out, " - sessao expira em ", cap);
        if (left_min >= 60) {
            kstd::cat_u64(out, left_min / 60, cap);
            kstd::strcat_safe(out, " h ", cap);
            kstd::cat_u64(out, left_min % 60, cap);
            kstd::strcat_safe(out, " min", cap);
        } else {
            kstd::cat_u64(out, left_min, cap);
            kstd::strcat_safe(out, " min", cap);
        }
    }
    return kstd::strlen(out);
}

} // namespace giralink
