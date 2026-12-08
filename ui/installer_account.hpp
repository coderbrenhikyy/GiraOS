#pragma once
// [v2.6] Logica pura da etapa "Conta" e "Regiao" do Instalador (testada no host).
//
// Forca da senha: estimativa de entropia por caractere (modelo inspirado no zxcvbn):
//   * cada caractere novo vale log2(|alfabeto|), alfabeto = classes presentes
//     (26 minusculas, 26 maiusculas, 10 digitos, 33 simbolos ASCII, 64 nao-ASCII);
//   * repeticao do anterior vale 1 bit; continuacao de sequencia (abc, 321, qwe) vale 1,5;
//   * trecho que bate (com troca leet 4->a 3->e 1->i 0->o @->a $->s 5->s 7->t) com
//     senha comum brasileira/global, com o nome ou com o usuario vale log2(N)+1 bits.
// Tempo de quebra: ataque offline em GPU a ~1e10 SHA-256/s; cada palpite custa
// 2 x 20 000 compressoes (PBKDF2), logo ~2,5e5 palpites/s; media = 2^(H-1) palpites.
#include "../kernel/kmath.hpp"
#include "../include/types.hpp"

namespace instacc {

enum class Level : uint8_t { VAZIA, MUITO_FRACA, FRACA, RAZOAVEL, FORTE, MUITO_FORTE };

struct Strength {
    double  bits = 0;
    double  crack_s = 0;
    Level   level = Level::VAZIA;
    bool    dictionary = false, sequence = false, repeated = false, has_personal = false;
};

inline char leet(char c) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    switch (c) { case '4': case '@': return 'a'; case '3': return 'e'; case '1': case '!': return 'i'; case '0': return 'o';
                 case '$': case '5': return 's'; case '7': return 't'; default: return c; }
}

inline const char* const* common_words(int& n) {
    static const char* const W[] = {
        "123456", "12345678", "123456789", "1234567890", "102030", "112233", "111111", "123123", "654321",
        "senha", "senha123", "mudar123", "password", "qwerty", "qwertyuiop", "asdfgh", "zxcvbn", "abc123",
        "admin", "root", "giraos", "iloveyou", "teamo", "amor", "jesus", "deus", "familia", "brasil",
        "flamengo", "corinthians", "palmeiras", "vasco", "botafogo", "fluminense", "gremio", "cruzeiro",
        "santos", "saopaulo", "internacional", "atletico", "bahia", "riodejaneiro", "carioca", "princesa",
        "dragon", "monkey", "letmein", "welcome", "football", "batman", "superman", "master", "shadow",
    };
    n = static_cast<int>(sizeof(W) / sizeof(W[0]));
    return W;
}

// Comprimento do maior trecho de `pw` (normalizado) que comeca em i e e igual a `w`.
inline bool match_at(const char* pw, int len, int i, const char* w) {
    int k = 0;
    for (; w[k]; ++k) if (i + k >= len || leet(pw[i + k]) != leet(w[k])) return false;
    return k > 0;
}

inline Strength estimate(const char* pw, const char* name = "", const char* user = "") {
    Strength s{};
    const int len = static_cast<int>(kstd::strlen(pw));
    if (!len) return s;
    bool lo = false, up = false, dg = false, sy = false, na = false;
    for (int i = 0; i < len; ++i) {
        uint8_t c = static_cast<uint8_t>(pw[i]);
        if (c >= 0x80) na = true; else if (c >= 'a' && c <= 'z') lo = true; else if (c >= 'A' && c <= 'Z') up = true;
        else if (c >= '0' && c <= '9') dg = true; else sy = true;
    }
    double pool = (lo ? 26 : 0) + (up ? 26 : 0) + (dg ? 10 : 0) + (sy ? 33 : 0) + (na ? 64 : 0);
    if (pool < 10) pool = 10;
    const double LN2 = 0.6931471805599453;
    const double per = kmath::log(pool) / LN2;
    int nw = 0;
    const char* const* W = common_words(nw);
    const double dict_bits = kmath::log(static_cast<double>(nw)) / LN2 + 1.0;
    // Palavras pessoais (tokens do nome com 3+ letras e o usuario).
    char personal[6][24]{}; int np = 0;
    if (user && kstd::strlen(user) >= 3) kstd::strcpy_safe(personal[np++], user, 24);
    if (name) {
        char tok[24]; int t = 0;
        for (const char* p = name;; ++p) {
            if (*p && *p != ' ' && t < 23) { tok[t++] = *p; continue; }
            tok[t] = 0;
            if (t >= 3 && np < 6) kstd::strcpy_safe(personal[np++], tok, 24);
            t = 0;
            if (!*p) break;
        }
    }
    double bits = 0;
    int prev_d = 0;
    for (int i = 0; i < len;) {
        int best = 0; bool pers = false;
        for (int k = 0; k < nw; ++k) { int wl = static_cast<int>(kstd::strlen(W[k])); if (wl > best && wl >= 4 && match_at(pw, len, i, W[k])) best = wl; }
        for (int k = 0; k < np; ++k) { int wl = static_cast<int>(kstd::strlen(personal[k])); if (wl > best && match_at(pw, len, i, personal[k])) { best = wl; pers = true; } }
        if (best) { bits += dict_bits; i += best; s.dictionary = true; s.has_personal |= pers; prev_d = 0; continue; }
        if (i > 0) {
            int d = static_cast<int>(static_cast<uint8_t>(leet(pw[i]))) - static_cast<int>(static_cast<uint8_t>(leet(pw[i - 1])));
            if (d == 0) { bits += 1.0; s.repeated = true; prev_d = 0; ++i; continue; }
            if ((d == 1 || d == -1) && (prev_d == d || prev_d == 0)) {
                // so conta como sequencia a partir do 3o caractere encadeado
                if (prev_d == d) { bits += 1.5; s.sequence = true; ++i; continue; }
                prev_d = d; bits += per; ++i; continue;
            }
            prev_d = 0;
        }
        bits += per;
        ++i;
    }
    s.bits = bits;
    // 2^(H-1) / 2,5e5  (exp/log para evitar overflow de inteiros)
    s.crack_s = kmath::exp((bits - 1.0) * LN2) / 2.5e5;
    s.level = bits < 28 ? Level::MUITO_FRACA : bits < 36 ? Level::FRACA : bits < 60 ? Level::RAZOAVEL : bits < 80 ? Level::FORTE : Level::MUITO_FORTE;
    return s;
}

inline const char* level_name(Level l) {
    switch (l) {
        case Level::VAZIA: return "Sem senha";
        case Level::MUITO_FRACA: return "Muito fraca";
        case Level::FRACA: return "Fraca";
        case Level::RAZOAVEL: return "Razoavel";
        case Level::FORTE: return "Forte";
        default: return "Muito forte";
    }
}

inline void human_time(double s, char* out, size_t n) {
    out[0] = 0;
    struct U { double sec; const char* one; const char* many; };
    static const U Us[] = {{3.1536e9, "seculo", "seculos"}, {3.1536e7, "ano", "anos"}, {86400, "dia", "dias"},
                           {3600, "hora", "horas"}, {60, "minuto", "minutos"}, {1, "segundo", "segundos"}};
    if (s < 1) { kstd::strcpy_safe(out, "instantaneo", n); return; }
    if (s > 3.1536e9 * 1e6) { kstd::strcpy_safe(out, "mais de 1 milhao de seculos", n); return; }
    for (const U& u : Us) if (s >= u.sec) {
        uint64_t v = static_cast<uint64_t>(s / u.sec);
        kstd::cat_u64(out, v, n);
        kstd::strcat_safe(out, " ", n);
        kstd::strcat_safe(out, v == 1 ? u.one : u.many, n);
        return;
    }
}

// Usuario: 1a letra minuscula, depois [a-z0-9_-], 2..31 caracteres; nomes reservados recusados.
inline bool valid_username(const char* u) {
    size_t n = kstd::strlen(u);
    if (n < 2 || n > 31 || !(u[0] >= 'a' && u[0] <= 'z')) return false;
    for (size_t i = 1; i < n; ++i) { char c = u[i]; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false; }
    static const char* const R[] = {"root", "sistema", "system", "daemon", "nobody", "guest", "convidado"};
    for (const char* r : R) if (kstd::streq(u, r)) return false;
    return true;
}
// Nome do computador (RFC 1123): letras/digitos/hifen, 1..31, sem hifen nas pontas.
inline bool valid_hostname(const char* h) {
    size_t n = kstd::strlen(h);
    if (n < 1 || n > 31 || h[0] == '-' || h[n - 1] == '-') return false;
    for (size_t i = 0; i < n; ++i) { char c = h[i]; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false; }
    return true;
}

// Sugestao a partir do nome completo: "Ana Lúcia Souza" -> usuario "ana", host "ana-pc".
// Letras acentuadas comuns em portugues viram a letra base.
inline void suggest(const char* name, char* user, size_t un, char* host, size_t hn) {
    size_t o = 0;
    for (const uint8_t* p = reinterpret_cast<const uint8_t*>(name); *p && o + 1 < un && o < 16; ) {
        char c = 0;
        if (*p == ' ') break;
        if (*p < 0x80) { c = static_cast<char>(*p); ++p; }
        else if (*p == 0xC3 && p[1]) {
            uint8_t b = static_cast<uint8_t>(p[1] | 0x20);   // maiuscula -> minuscula no bloco Latin-1
            if (b >= 0xA0 && b <= 0xA5) c = 'a'; else if (b == 0xA7) c = 'c'; else if (b >= 0xA8 && b <= 0xAB) c = 'e';
            else if (b >= 0xAC && b <= 0xAF) c = 'i'; else if (b >= 0xB2 && b <= 0xB6) c = 'o'; else if (b >= 0xB9 && b <= 0xBC) c = 'u';
            p += 2;
        } else { ++p; while ((*p & 0xC0) == 0x80) ++p; }
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9' && o)) user[o++] = c;
    }
    user[o] = 0;
    if (!o) kstd::strcpy_safe(user, "usuario", un);
    kstd::strcpy_safe(host, user, hn);
    kstd::strcat_safe(host, "-pc", hn);
}

struct Zone { const char* city; const char* states; int16_t off_min; };
inline const Zone* zones(int& n) {
    // Brasil sem horario de verao desde 2019 (Decreto 9.772/2019).
    static const Zone Z[] = {
        {"Brasilia", "DF, SP, RJ, MG, ES, Sul, Nordeste, GO, TO, PA, AP", -180},
        {"Fernando de Noronha", "PE (ilhas oceanicas)", -120},
        {"Manaus", "AM, RR, RO", -240},
        {"Cuiaba", "MT, MS", -240},
        {"Rio Branco", "AC, sudoeste do AM", -300},
        {"Lisboa / Londres", "UTC+0 (sem horario de verao)", 0},
        {"Nova York", "UTC-5 (sem horario de verao)", -300},
        {"Toquio", "UTC+9", 540},
    };
    n = static_cast<int>(sizeof(Z) / sizeof(Z[0]));
    return Z;
}

} // namespace instacc
