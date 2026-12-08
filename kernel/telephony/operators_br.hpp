#pragma once
// Operadoras moveis do Brasil (MCC 724) — v2.6.
// Fontes: lista ITU/Wikipedia "Mobile Network Codes in ITU region 7xx" e
// paginas de APN das operadoras (apnsettings.net/pt/brazil, sercomtel.com.br,
// algar.com.br). O IMSI do SIM (AT+CIMI) comeca com MCC(3)+MNC(2): 72406...
// identifica a Vivo, 72405 a Claro etc. A tabela tambem guia a busca de rede e
// o perfil de dados (AT+CGDCONT) sem o usuario digitar nada.
#include "../../include/types.hpp"

namespace operadoras {

enum Rat : uint8_t { R2G = 1, R3G = 2, R4G = 4, R5G = 8 };
enum class Auth : uint8_t { NONE = 0, PAP = 1, CHAP = 2, PAP_OU_CHAP = 3 };

struct Operadora {
    const char* mnc;          // 2 digitos
    const char* nome;
    const char* apn;
    const char* usuario;
    const char* senha;
    const char* apn_mms;
    Auth        auth;
    uint8_t     rats;         // bitmask Rat
    bool        mvno;         // usa rede de outra operadora
    bool        ativa;        // false = rede desativada (Oi, Nextel...)
    const char* bandas;       // texto informativo
    const char* ussd_saldo;   // codigo de consulta (vazio = desconhecido)
};

inline constexpr Operadora TABELA[] = {
    {"02", "TIM",       "timbrasil.br",      "tim",       "tim",       "timbrasil.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 850/900/2100, LTE 700/1800/2100/2600, NR 700/2300/3500", "*222#"},
    {"03", "TIM",       "timbrasil.br",      "tim",       "tim",       "timbrasil.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 850/900/2100, LTE 700/1800/2100/2600, NR 700/2300/3500", "*222#"},
    {"04", "TIM",       "timbrasil.br",      "tim",       "tim",       "timbrasil.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 850/900/2100, LTE 700/1800/2100/2600, NR 700/2300/3500", "*222#"},
    {"05", "Claro",     "java.claro.com.br", "claro",     "claro",     "mms.claro.com.br",  Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 850/2100, LTE 700/1800/2600, NR 2300/2600/3500", "*1052#"},
    {"06", "Vivo",      "zap.vivo.com.br",   "vivo",      "vivo",      "mms.vivo.com.br",   Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 850/1800, UMTS 850/2100, LTE 700/1800/2600, NR 700/2300/3500", "*8000#"},
    {"10", "Vivo",      "zap.vivo.com.br",   "vivo",      "vivo",      "mms.vivo.com.br",   Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 850/1800, UMTS 850/2100, LTE 700/1800/2600, NR 700/2300/3500", "*8000#"},
    {"11", "Vivo",      "zap.vivo.com.br",   "vivo",      "vivo",      "mms.vivo.com.br",   Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 850/1800, UMTS 850/2100, LTE 700/1800/2600, NR 700/2300/3500", "*8000#"},
    {"23", "Vivo",      "zap.vivo.com.br",   "vivo",      "vivo",      "mms.vivo.com.br",   Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 850/1800, UMTS 850/2100, LTE 700/1800/2600, NR 700/2300/3500", "*8000#"},
    {"12", "Claro",     "java.claro.com.br", "claro",     "claro",     "mms.claro.com.br",  Auth::PAP_OU_CHAP, R2G | R3G | R4G,       false, true,  "rede Claro (ex-Embratel)", "*1052#"},
    {"38", "Claro",     "java.claro.com.br", "claro",     "claro",     "mms.claro.com.br",  Auth::PAP_OU_CHAP, R2G,                   false, true,  "GSM 1900", "*1052#"},
    {"13", "NLT",       "internet.br",       "",          "",          "",                  Auth::NONE,        R4G,                   true,  true,  "MVNO (IoT)", ""},
    {"15", "Sercomtel", "sercomtel.com.br",  "sercomtel", "sercomtel", "mms.sercomtel.com.br", Auth::PAP_OU_CHAP, R2G | R3G | R4G,    false, true,  "GSM 900/1800, UMTS 850", "*544#"},
    {"16", "Brasil Telecom", "brt.br",       "brt",       "brt",       "",                  Auth::PAP_OU_CHAP, R2G | R3G,             false, false, "rede incorporada pela Oi/TIM", ""},
    {"17", "Correios Celular", "internet.br", "",         "",          "",                  Auth::NONE,        R2G | R3G | R4G,       true,  true,  "MVNO (Surf Telecom)", ""},
    {"18", "Datora",    "datora.br",         "",          "",          "",                  Auth::NONE,        R2G | R3G | R4G,       true,  true,  "MVNO", ""},
    {"21", "Ligue",     "ligue.br",          "",          "",          "",                  Auth::NONE,        R4G,                   false, true,  "LTE 2600", ""},
    {"29", "Unifique",  "unifique.br",       "",          "",          "",                  Auth::NONE,        R4G | R5G,             false, true,  "LTE, NR 700/3500", ""},
    {"30", "Oi",        "gprs.oi.com.br",    "oi",        "oi",        "",                  Auth::PAP_OU_CHAP, R2G | R3G | R4G,       false, false, "rede desativada (clientes migrados para TIM/Vivo/Claro)", ""},
    {"31", "Oi",        "gprs.oi.com.br",    "oi",        "oi",        "",                  Auth::PAP_OU_CHAP, R2G | R3G | R4G,       false, false, "rede desativada (clientes migrados para TIM/Vivo/Claro)", ""},
    {"32", "Algar",     "algar.br",          "algar",     "1212",      "mms.algar.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 2100, LTE 700/1800/2300, NR 2300", "*500#"},
    {"33", "Algar",     "algar.br",          "algar",     "1212",      "mms.algar.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 2100, LTE 700/1800/2300, NR 2300", "*500#"},
    {"34", "Algar",     "algar.br",          "algar",     "1212",      "mms.algar.br",      Auth::PAP_OU_CHAP, R2G | R3G | R4G | R5G, false, true,  "GSM 900/1800, UMTS 2100, LTE 700/1800/2300, NR 2300", "*500#"},
    {"39", "Nextel",    "datatem.nextel.com.br", "nextel", "nextel",   "",                  Auth::PAP_OU_CHAP, R3G | R4G,             false, false, "rede desativada (incorporada pela Claro)", ""},
    {"40", "Telecall",  "telecall.br",       "",          "",          "",                  Auth::NONE,        R4G | R5G,             true,  true,  "MVNO", ""},
    {"54", "Conecta",   "conecta.br",        "",          "",          "",                  Auth::NONE,        R4G,                   true,  false, "nao operacional", ""},
};
inline constexpr size_t N = sizeof(TABELA) / sizeof(TABELA[0]);

// Perfil generico quando o MNC nao esta na tabela: APN vazio deixa a rede
// escolher o padrao (funciona na maioria das MVNOs que herdam a rede-mae).
inline constexpr Operadora GENERICA = {"??", "Operadora", "", "", "", "", Auth::NONE, R2G | R3G | R4G | R5G, false, true, "desconhecida", ""};

inline const Operadora* por_mnc(const char* mnc2) {
    if (!mnc2 || !mnc2[0] || !mnc2[1]) return nullptr;
    for (const Operadora& o : TABELA) if (o.mnc[0] == mnc2[0] && o.mnc[1] == mnc2[1]) return &o;
    return nullptr;
}

// IMSI (15 digitos) ou PLMN "72406" -> operadora. Retorna GENERICA para
// MCC 724 desconhecido e nullptr para chip estrangeiro (roaming).
inline const Operadora* por_imsi(const char* imsi) {
    if (!imsi || kstd::strlen(imsi) < 5) return nullptr;
    if (!(imsi[0] == '7' && imsi[1] == '2' && imsi[2] == '4')) return nullptr;
    const Operadora* o = por_mnc(imsi + 3);
    return o ? o : &GENERICA;
}

inline bool roaming_internacional(const char* imsi) {
    return imsi && kstd::strlen(imsi) >= 3 && !(imsi[0] == '7' && imsi[1] == '2' && imsi[2] == '4');
}

// Nome da rede, considerando que Oi/Nextel desativadas foram absorvidas.
inline const char* nome_exibicao(const Operadora* o) { return o ? o->nome : "Sem chip"; }

inline const char* rats_texto(uint8_t r, char* buf, size_t cap) {
    buf[0] = 0;
    if (r & R2G) kstd::strcat_safe(buf, "2G ", cap);
    if (r & R3G) kstd::strcat_safe(buf, "3G ", cap);
    if (r & R4G) kstd::strcat_safe(buf, "4G ", cap);
    if (r & R5G) kstd::strcat_safe(buf, "5G ", cap);
    size_t n = kstd::strlen(buf);
    if (n) buf[n - 1] = 0;
    return buf;
}

// Numero brasileiro -> E.164 (+55...). Aceita "21 99999-8888", "021...",
// "(21) 9...", "0xx21...", "+55...". DDD padrao usado para numeros locais.
inline bool normaliza_e164(const char* in, const char* ddd_padrao, char* out, size_t cap) {
    char d[24]; size_t n = 0;
    bool mais = false;
    for (const char* p = in; *p; ++p) {
        if (*p == '+' && n == 0) mais = true;
        else if (*p >= '0' && *p <= '9') { if (n + 1 < sizeof(d)) d[n++] = *p; else return false; }
    }
    d[n] = 0;
    if (n == 0 || cap < 16) return false;
    const char* s = d;
    if (mais) {
        out[0] = '+'; kstd::strcpy_safe(out + 1, s, cap - 1);
        return n >= 8;
    }
    // servicos curtos (190, 192, *222#...) nao sao convertidos
    if (n <= 5) { kstd::strcpy_safe(out, s, cap); return true; }
    if (s[0] == '0') {                       // 0 + operadora(2) + DDD + numero  ou  0 + DDD + numero
        ++s; --n;
        if (n == 12 || n == 13) { s += 2; n -= 2; }        // 0 XX DD NNNNNNNNN (codigo de operadora)
    }
    if (n == 12 || n == 13) {                // 55 + DDD + numero
        if (s[0] == '5' && s[1] == '5') { out[0] = '+'; kstd::strcpy_safe(out + 1, s, cap - 1); return true; }
    }
    char tmp[24];
    if (n == 8 || n == 9) {                  // numero local sem DDD
        if (!ddd_padrao || kstd::strlen(ddd_padrao) != 2) return false;
        tmp[0] = ddd_padrao[0]; tmp[1] = ddd_padrao[1]; kstd::strcpy_safe(tmp + 2, s, sizeof(tmp) - 2);
        s = tmp; n += 2;
    }
    if (n != 10 && n != 11) return false;
    if (s[0] < '1' || s[1] < '1') return false;            // DDD 11..99
    if (n == 11 && s[2] != '9') return false;              // celular de 9 digitos comeca com 9
    out[0] = '+'; out[1] = '5'; out[2] = '5';
    kstd::strcpy_safe(out + 3, s, cap - 3);
    return true;
}

// Formata +5521999998888 -> "(21) 99999-8888" para exibir.
inline void formata_br(const char* e164, char* out, size_t cap) {
    size_t n = kstd::strlen(e164);
    if (n == 14 && kstd::starts_with(e164, "+55")) {      // celular
        const char* s = e164 + 3;
        char b[20] = {'(', s[0], s[1], ')', ' ', s[2], s[3], s[4], s[5], s[6], '-', s[7], s[8], s[9], s[10], 0};
        kstd::strcpy_safe(out, b, cap); return;
    }
    if (n == 13 && kstd::starts_with(e164, "+55")) {      // fixo
        const char* s = e164 + 3;
        char b[20] = {'(', s[0], s[1], ')', ' ', s[2], s[3], s[4], s[5], '-', s[6], s[7], s[8], s[9], 0};
        kstd::strcpy_safe(out, b, cap); return;
    }
    kstd::strcpy_safe(out, e164, cap);
}

// Numeros de emergencia brasileiros (discagem sem chip/sem desbloqueio).
inline bool emergencia(const char* num) {
    static constexpr const char* L[] = {"190", "192", "193", "199", "197", "198", "180", "188", "100", "112", "911"};
    for (const char* e : L) if (kstd::streq(num, e)) return true;
    return false;
}

} // namespace operadoras
