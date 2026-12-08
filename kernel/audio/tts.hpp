#pragma once
// GiraOS Elite v1.13: sintese de fala em portugues do Brasil por formantes (estilo Klatt),
// sem amostras gravadas, 100% freestanding. Usada pelo Narrador (leitor de tela).
//
// Cadeia:  texto -> normalizacao (numeros, siglas, simbolos) -> fonemas (regras de grafema
//          com tonicidade) -> alvos acusticos por segmento -> fonte glotal (Rosenberg) +
//          ruido -> 4 ressonadores em cascata (+ ressonador paralelo de fricacao e nasal)
//          -> PCM 16 bits mono 16 kHz, normalizado em pico.
//
// Ressonador digital de 2 polos (Klatt 1980), frequencia F e banda B a taxa fs:
//    C = -exp(-2*pi*B/fs),  Bc = 2*exp(-pi*B/fs)*cos(2*pi*F/fs),  A = 1 - Bc - C
//    y[n] = A*x[n] + Bc*y[n-1] + C*y[n-2]          (ganho unitario em DC)
// Os alvos mudam a cada quadro de 5 ms com aproximacao exponencial (coarticulacao):
//    p += (alvo - p) * k,   k = 0,35 para formantes (tau ~ 12 ms).
#include "../heap.hpp"
#include "../kmath.hpp"

namespace tts {

constexpr int FS = 16000;
constexpr int FRAME = 80;                        // 5 ms

// ------------------------------------------------------------------ fonemas
// Vogais: a 6(a atono final) e E i o O u ; semivogais j w ; consoantes p b t d k g f v s z
// S(ch) Z(j) m n J(nh) l L(lh) r(tepe) R(rr) C(tch) G(dj) ; pausas: ' '(palavra) ,(virgula) .(ponto) ?(pergunta)
struct Ph { char c; uint8_t stress; uint8_t nasal; };

inline bool is_vowel_ph(char c) { return c == 'a' || c == '6' || c == 'e' || c == 'E' || c == 'i' || c == 'o' || c == 'O' || c == 'u'; }

namespace detail {
// decodifica UTF-8 em pontos de codigo (latin-1 basta para pt-BR)
inline int decode(const char* s, uint32_t* out, int max) {
    int n = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    while (*p && n < max) {
        uint32_t c = *p;
        if (c >= 0xC0 && c < 0xE0 && (p[1] & 0xC0) == 0x80) { c = ((c & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
        else if (c >= 0xE0 && c < 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) { c = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
        else if (c >= 0xF0) { p += (p[1] && p[2] && p[3]) ? 4 : 1; c = ' '; }
        else ++p;
        out[n++] = c;
    }
    return n;
}
inline uint32_t lower(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    return c;
}
inline bool letter(uint32_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7); }
inline void put_utf8(kbuf& o, uint32_t c) {
    char b[3];
    if (c < 0x80) { b[0] = static_cast<char>(c); o.append(b, 1); }
    else { b[0] = static_cast<char>(0xC0 | (c >> 6)); b[1] = static_cast<char>(0x80 | (c & 0x3F)); o.append(b, 2); }
}
inline void puts_(kbuf& o, const char* s) { o.append(s, kstd::strlen(s)); }

inline void number_words(kbuf& o, uint64_t v);
inline void below_1000(kbuf& o, uint32_t v) { v %= 1000;
    static const char* const U[20] = {"zero", "um", "dois", "três", "quatro", "cinco", "seis", "sete", "oito", "nove", "dez", "onze", "doze", "treze",
                                      "catorze", "quinze", "dezesseis", "dezessete", "dezoito", "dezenove"};
    static const char* const T[10] = {"", "", "vinte", "trinta", "quarenta", "cinquenta", "sessenta", "setenta", "oitenta", "noventa"};
    static const char* const H[10] = {"", "cento", "duzentos", "trezentos", "quatrocentos", "quinhentos", "seiscentos", "setecentos", "oitocentos", "novecentos"};
    if (v == 100) { puts_(o, "cem"); return; }
    bool any = false;
    if (v >= 100) { puts_(o, H[v / 100]); v %= 100; any = true; if (!v) return; }
    if (any) puts_(o, " e ");
    if (v < 20) { puts_(o, U[v]); return; }
    puts_(o, T[v / 10]);
    if (v % 10) { puts_(o, " e "); puts_(o, U[v % 10]); }
}
inline void number_words(kbuf& o, uint64_t v) {
    if (v == 0) { puts_(o, "zero"); return; }
    if (v >= 1000000000000ULL) {      // longo demais: digito a digito
        char d[24]; int n = 0; while (v && n < 24) { d[n++] = static_cast<char>('0' + v % 10); v /= 10; }
        while (n--) { below_1000(o, static_cast<uint32_t>(d[n] - '0')); if (n) puts_(o, " "); }
        return;
    }
    uint32_t bi = static_cast<uint32_t>(v / 1000000000ULL), mi = static_cast<uint32_t>(v / 1000000 % 1000), mil = static_cast<uint32_t>(v / 1000 % 1000), r = static_cast<uint32_t>(v % 1000);
    bool first = true;
    auto sep = [&](uint32_t rest) {   // "e" antes do ultimo grupo se for < 100 ou centena redonda
        if (first) return;
        if (rest && (rest < 100 || rest % 100 == 0)) puts_(o, " e "); else puts_(o, " ");
    };
    if (bi) { below_1000(o, bi); puts_(o, bi == 1 ? " bilhão" : " bilhões"); first = false; }
    if (mi) { sep(mi); below_1000(o, mi); puts_(o, mi == 1 ? " milhão" : " milhões"); first = false; }
    if (mil) { sep(mil); if (mil != 1) { below_1000(o, mil); puts_(o, " "); } puts_(o, "mil"); first = false; }
    if (r) { sep(r); below_1000(o, r); }
}
inline const char* letter_name(uint32_t c) {
    static const char* const N[26] = {"á", "bê", "cê", "dê", "é", "éfe", "gê", "agá", "i", "jóta", "cá", "éle", "ême", "êne", "ó", "pê", "quê", "érre", "ésse",
                                      "tê", "u", "vê", "dáblio", "xis", "ípsilon", "zê"};
    c = lower(c);
    return c >= 'a' && c <= 'z' ? N[c - 'a'] : "";
}
}  // namespace detail

// Normaliza: minusculas, numeros por extenso, siglas soletradas, simbolos falados.
inline void normalize(const char* in, kbuf& out) {
    using namespace detail;
    static uint32_t cp[1024];
    int n = decode(in, cp, 1024);
    for (int i = 0; i < n;) {
        uint32_t c = cp[i];
        if (c >= '0' && c <= '9') {
            uint64_t v = 0; int j = i, nd = 0;
            while (j < n && cp[j] >= '0' && cp[j] <= '9') { if (nd < 15) v = v * 10 + (cp[j] - '0'); ++j; ++nd; }
            if (nd > 1 && cp[i] == '0') { for (int k = i; k < j; ++k) { below_1000(out, cp[k] - '0'); puts_(out, " "); } }
            else number_words(out, v);
            i = j;
            if (i + 1 < n && (cp[i] == ',' || cp[i] == '.') && cp[i + 1] >= '0' && cp[i + 1] <= '9') { puts_(out, cp[i] == ',' ? " vírgula " : " ponto "); ++i; }
            else if (i + 1 < n && cp[i] == ':' && cp[i + 1] >= '0' && cp[i + 1] <= '9') { puts_(out, " e "); ++i; }
            puts_(out, " ");
            continue;
        }
        // sigla: 2-4 maiusculas ASCII isoladas (CPU, TV, GIF) -> soletrada
        if (c >= 'A' && c <= 'Z' && (i == 0 || !letter(lower(cp[i - 1])))) {
            int j = i; while (j < n && cp[j] >= 'A' && cp[j] <= 'Z') ++j;
            bool iso = j == n || !letter(lower(cp[j]));
            bool has_vowel_pattern = false;
            if (j - i >= 2 && j - i <= 4 && iso) {
                // siglas pronunciaveis comuns ficam como palavra
                static const char* const W[] = {"OK", "WIFI", "USB", "GIRA", "MAC", "LED", "ROM", "RAM", nullptr};
                for (int w = 0; W[w]; ++w) {
                    size_t L = kstd::strlen(W[w]); bool m = static_cast<int>(L) == j - i;
                    for (size_t k = 0; m && k < L; ++k) if (static_cast<uint32_t>(W[w][k]) != cp[i + static_cast<int>(k)]) m = false;
                    if (m) has_vowel_pattern = true;
                }
                if (!has_vowel_pattern) {
                    for (int k = i; k < j; ++k) { puts_(out, letter_name(cp[k])); puts_(out, " "); }
                    i = j; continue;
                }
                if (j - i == 2 && cp[i] == 'O' && cp[i + 1] == 'K') { puts_(out, "oquêi"); i = j; continue; }
            }
        }
        // palavras especiais (nome do sistema e termos de TI)
        if (i == 0 || !letter(lower(cp[i - 1]))) {
            static const char* const SP[][2] = {{"giraos", "gira ó ésse"}, {"wi-fi", "uaifai"}, {"wifi", "uaifai"}, {"bluetooth", "blutúf"},
                                                {"online", "onlaine"}, {"mouse", "mause"}, {"download", "daunloud"}, {"email", "imeil"}, {"e-mail", "imeil"},
                                                {"site", "saite"}, {"app", "ép"}, {"apps", "éps"}, {"desktop", "désquitop"}, {"player", "pleier"}, {nullptr, nullptr}};
            bool hit = false;
            for (int w = 0; SP[w][0] && !hit; ++w) {
                int L = static_cast<int>(kstd::strlen(SP[w][0]));
                if (i + L > n || (i + L < n && letter(lower(cp[i + L])))) continue;
                bool m = true;
                for (int k = 0; k < L && m; ++k) if (lower(cp[i + k]) != static_cast<uint8_t>(SP[w][0][k])) m = false;
                if (m) { puts_(out, SP[w][1]); i += L; hit = true; }
            }
            if (hit) continue;
        }
        if (c == '%') { puts_(out, " por cento "); ++i; continue; }
        if (c == '+') { puts_(out, " mais "); ++i; continue; }
        if (c == '&') { puts_(out, " e "); ++i; continue; }
        if (c == '@') { puts_(out, " arroba "); ++i; continue; }
        if (c == '=') { puts_(out, " igual "); ++i; continue; }
        if (c == 0xB0) { puts_(out, " graus "); ++i; continue; }
        if (c == 0xD7) { puts_(out, " por "); ++i; continue; }
        if (c == '.' || c == '!' || c == ';' || c == 0x2026) { puts_(out, " . "); ++i; continue; }
        if (c == ',' || c == ':' || c == 0x2014 || c == 0x2013 || c == 0xB7 || c == '(' || c == ')') { puts_(out, " , "); ++i; continue; }
        if (c == '?') { puts_(out, " ? "); ++i; continue; }
        uint32_t l = lower(c);
        if (letter(l)) put_utf8(out, l); else puts_(out, " ");
        ++i;
    }
}

// ------------------------------------------------------------------ grafema -> fonema
namespace detail {
inline bool vl(uint32_t c) {   // letra vogal
    switch (c) { case 'a': case 'e': case 'i': case 'o': case 'u': case 'y': case 0xE1: case 0xE0: case 0xE2: case 0xE3: case 0xE9: case 0xEA: case 0xED: case 0xF3: case 0xF4: case 0xF5: case 0xFA: case 0xFC: return true; default: return false; }
}
inline uint32_t base(uint32_t c) {
    switch (c) { case 0xE1: case 0xE0: case 0xE2: case 0xE3: return 'a'; case 0xE9: case 0xEA: return 'e'; case 0xED: case 'y': return 'i'; case 0xF3: case 0xF4: case 0xF5: return 'o'; case 0xFA: case 0xFC: return 'u'; default: return c; }
}
inline bool acute(uint32_t c) { return c == 0xE1 || c == 0xE9 || c == 0xED || c == 0xF3 || c == 0xFA || c == 0xE2 || c == 0xEA || c == 0xF4; }
inline bool tilde(uint32_t c) { return c == 0xE3 || c == 0xF5; }
inline bool front(uint32_t c) { uint32_t b = base(c); return b == 'e' || b == 'i'; }

// Converte uma palavra (pontos de codigo minusculos) em fonemas.
inline int word(const uint32_t* w, int n, Ph* out, int max) {
    // 1) nucleos silabicos: grupos de vogais, ditongos decrescentes (V + i/u atono) juntos;
    //    u de qu/gu e semivogal.
    int nuc_of[64]; int glide[64]; int nn = 0;
    if (n > 60) n = 60;
    for (int i = 0; i < n; ++i) { nuc_of[i] = -1; glide[i] = 0; }
    for (int i = 0; i < n; ++i) {
        if (!vl(w[i])) continue;
        if (w[i] == 'u' && i > 0 && (w[i - 1] == 'q' || w[i - 1] == 'g') && i + 1 < n && vl(w[i + 1])) { glide[i] = front(w[i + 1]) && w[i - 1] == 'g' ? 2 : (front(w[i + 1]) ? 2 : 1); continue; }
        bool join = false;
        if (i > 0 && nuc_of[i - 1] >= 0 && !glide[i - 1]) {
            uint32_t p = w[i - 1], c = w[i];
            bool falling = (c == 'i' || c == 'u') && (base(p) == 'a' || base(p) == 'e' || base(p) == 'o' || (base(p) == 'u' && c == 'i') || (base(p) == 'i' && c == 'u'));
            bool nasal_d = (p == 0xE3 || p == 0xF5) && (c == 'o' || c == 'e');
            bool after_glide = i >= 2 && nuc_of[i - 2] == nuc_of[i - 1];
            // "i"/"u" seguido de m/n/nh no fim ou "ui" de "ruim": hiato, nao ditongo
            bool hiatus = (c == 'i' || c == 'u') && i + 1 < n && (w[i + 1] == 'm' || w[i + 1] == 'n' || w[i + 1] == 'r' || w[i + 1] == 'z' || w[i + 1] == 'l') && (i + 2 >= n || !vl(w[i + 2]));
            if ((falling || nasal_d) && !after_glide && !hiatus) join = true;
        }
        if (join) { nuc_of[i] = nuc_of[i - 1]; glide[i] = 3; }
        else nuc_of[i] = nn++;
    }
    // 2) tonica
    int stress = -1;
    for (int i = 0; i < n; ++i) if (nuc_of[i] >= 0 && acute(w[i])) stress = nuc_of[i];
    if (stress < 0) for (int i = 0; i < n; ++i) if (nuc_of[i] >= 0 && tilde(w[i])) stress = nuc_of[i];
    if (stress < 0 && nn > 0) {
        uint32_t l = w[n - 1], l2 = n >= 2 ? w[n - 2] : 0;
        bool paroxytone = l == 'a' || l == 'e' || l == 'o' || ((l == 's') && (l2 == 'a' || l2 == 'e' || l2 == 'o')) || ((l == 'm') && (l2 == 'a' || l2 == 'e')) ||
                          (l == 's' && l2 == 'n' && n >= 3 && w[n - 3] == 'e');
        stress = paroxytone && nn >= 2 ? nn - 2 : nn - 1;
    }
    // monossilabos atonos comuns
    auto is_w = [&](const char* s) { size_t L = kstd::strlen(s); if (static_cast<int>(L) != n) return false; for (int k = 0; k < n; ++k) if (w[k] != static_cast<uint8_t>(s[k])) return false; return true; };
    bool clitic = is_w("o") || is_w("os") || is_w("a") || is_w("as") || is_w("e") || is_w("de") || is_w("do") || is_w("da") || is_w("dos") || is_w("das") || is_w("em") ||
                  is_w("no") || is_w("na") || is_w("um") || is_w("se") || is_w("que") || is_w("te") || is_w("me") || is_w("com") || is_w("por") || is_w("para");
    int last_nuc = nn - 1;
    int o = 0;
    auto emit = [&](char c, int st = 0, int nas = 0) { if (o < max) out[o++] = Ph{c, static_cast<uint8_t>(st), static_cast<uint8_t>(nas)}; };
    // som voc. de cada nucleo (para t/d + i)
    auto next_vowel_is_i = [&](int i) -> bool {   // a proxima letra (i) produz som de [i]?
        if (i >= n) return false;
        uint32_t c = w[i];
        if (base(c) == 'i') return true;
        if (c == 'e' && nuc_of[i] == last_nuc && nuc_of[i] != stress && (i == n - 1 || (i == n - 2 && w[n - 1] == 's'))) return true;
        return false;
    };
    for (int i = 0; i < n; ++i) {
        uint32_t c = w[i], nx = i + 1 < n ? w[i + 1] : 0, pv = i > 0 ? w[i - 1] : 0;
        if (vl(c)) {
            if (glide[i] == 1) { emit('w'); continue; }
            if (glide[i] == 2) continue;                 // u mudo de que/gui
            uint32_t b = base(c);
            int nu = nuc_of[i];
            bool st = nu == stress && !clitic;
            bool post_final = nu == last_nuc && nu != stress;
            // nasalidade: til, ou m/n seguido de consoante/fim
            bool nas = tilde(c);
            if ((nx == 'm' || nx == 'n') && (i + 2 >= n || (!vl(w[i + 2]) && w[i + 2] != 'h'))) nas = true;
            if (glide[i] == 3) { emit(b == 'i' || b == 'e' ? 'j' : 'w', 0, nas ? 1 : 0); continue; }
            char ph = 'a';
            if (b == 'a') ph = (post_final || (clitic && n <= 2)) && !nas ? '6' : 'a';
            else if (b == 'e') ph = c == 0xE9 ? 'E' : (post_final || (clitic && (is_w("e") || is_w("de") || is_w("se") || is_w("que") || is_w("te") || is_w("me")))) && !nas ? 'i' : 'e';
            else if (b == 'o') ph = c == 0xF3 ? 'O' : (post_final || (clitic && (is_w("o") || is_w("os") || is_w("do") || is_w("dos") || is_w("no")))) && !nas ? 'u' : 'o';
            else if (b == 'i') ph = 'i';
            else ph = 'u';
            if (ph == 'u' && clitic && is_w("um")) ph = 'u';
            emit(ph, st ? 1 : 0, nas ? 1 : 0);
            // "am"/"em" finais: ditongo nasal
            if ((nx == 'm' || nx == 'n') && i + 2 >= n && b == 'a' && nx == 'm') emit('w', 0, 1);
            else if ((nx == 'm') && i + 2 >= n && b == 'e') emit('j', 0, 1);
            else if (nx == 'n' && i + 3 == n && w[n - 1] == 's' && b == 'e') emit('j', 0, 1);
            continue;
        }
        switch (c) {
            case 'b': emit('b'); break;
            case 'c':
                if (nx == 'h') { emit('S'); ++i; }
                else if (front(nx)) emit('s');
                else emit('k');
                break;
            case 0xE7: emit('s'); break;
            case 'd': emit(next_vowel_is_i(i + 1) ? 'G' : 'd'); break;
            case 'f': emit('f'); break;
            case 'g': emit(front(nx) ? 'Z' : 'g'); break;
            case 'h': break;
            case 'j': emit('Z'); break;
            case 'k': emit('k'); break;
            case 'l':
                if (nx == 'h') { emit('L'); ++i; }
                else if (!vl(nx)) emit('w');
                else emit('l');
                break;
            case 'm': case 'n':
                if (c == 'n' && nx == 'h') { emit('J'); ++i; break; }
                if (vl(nx)) emit(static_cast<char>(c));
                else if (i == 0 || !vl(pv)) emit(static_cast<char>(c));   // consoante sem vogal antes
                break;                                                       // senao ja nasalizou a vogal
            case 'p': emit('p'); break;
            case 'q': emit('k'); break;
            case 'r':
                if (nx == 'r') { emit('R'); ++i; }
                else if (i == 0 || pv == 'n' || pv == 'l' || pv == 's') emit('R');
                else if (!vl(nx)) emit('R');
                else emit('r');
                break;
            case 's':
                if (nx == 's') { emit('s'); ++i; }
                else if (nx == 'c' && front(i + 2 < n ? w[i + 2] : 0)) { emit('s'); ++i; }
                else if (i > 0 && vl(pv) && vl(nx)) emit('z');
                else emit('s');
                break;
            case 't': emit(next_vowel_is_i(i + 1) ? 'C' : 't'); break;
            case 'v': emit('v'); break;
            case 'w': emit(vl(nx) ? 'w' : 'u'); break;
            case 'x':
                if (i == 0) emit('S');
                else if (pv == 'e' && i == 1 && vl(nx)) emit('z');
                else if (!vl(nx)) { emit('k'); emit('s'); }
                else emit('S');
                break;
            case 'z': emit(i == n - 1 ? 's' : 'z'); break;
            default: break;
        }
    }
    return o;
}
}  // namespace detail

// Texto (ja normalizado ou nao) -> fonemas. Retorna a quantidade.
inline int to_phonemes(const char* text, Ph* out, int max) {
    kbuf norm;
    normalize(text, norm);
    norm.append("", 1);
    static uint32_t cp[2048];
    int n = detail::decode(norm.data ? norm.data : "", cp, 2048);
    norm.release();
    int o = 0;
    for (int i = 0; i < n && o < max - 1;) {
        if (detail::letter(cp[i])) {
            int j = i; while (j < n && detail::letter(cp[j])) ++j;
            if (o > 0 && out[o - 1].c != ' ' && out[o - 1].c != ',' && out[o - 1].c != '.' && out[o - 1].c != '?') out[o++] = Ph{' ', 0, 0};
            o += detail::word(cp + i, j - i, out + o, max - 1 - o);
            i = j;
            continue;
        }
        uint32_t c = cp[i++];
        if (c == '.' || c == ',' || c == '?') {
            while (o > 0 && out[o - 1].c == ' ') --o;
            if (o > 0 && (out[o - 1].c == ',' || out[o - 1].c == '.' || out[o - 1].c == '?')) { if (c != ',') out[o - 1].c = static_cast<char>(c); }
            else if (o > 0) out[o++] = Ph{static_cast<char>(c), 0, 0};
        }
    }
    while (o > 0 && out[o - 1].c == ' ') --o;
    return o;
}
// Representacao legivel (testes): tonica com ' antes da vogal, nasal com ~ depois.
inline void phoneme_string(const char* text, char* out, size_t cap) {
    static Ph ph[1024];
    int n = to_phonemes(text, ph, 1024);
    size_t o = 0;
    for (int i = 0; i < n && o + 3 < cap; ++i) {
        if (ph[i].stress) out[o++] = '\'';
        out[o++] = ph[i].c;
        if (ph[i].nasal) out[o++] = '~';
    }
    out[o] = 0;
}

// ------------------------------------------------------------------ sintese
struct Voice {
    double f0 = 118;          // Hz (masculina ~118, feminina ~205)
    double rate = 1.0;        // velocidade (0,6 .. 2,0)
};

namespace detail {
struct Target { double F1, F2, F3, B1, B2, B3, av, aasp, afric, ffric, bfric, anas; };
inline Target vowel_t(char c, bool nasal) {
    Target t{};
    switch (c) {
        case 'a': t = {760, 1310, 2500, 90, 110, 160, 1, 0, 0, 0, 0, 0}; break;
        case '6': t = {600, 1380, 2500, 90, 110, 160, 0.85, 0, 0, 0, 0, 0}; break;
        case 'e': t = {420, 2020, 2650, 70, 110, 170, 1, 0, 0, 0, 0, 0}; break;
        case 'E': t = {570, 1820, 2550, 80, 110, 170, 1, 0, 0, 0, 0, 0}; break;
        case 'i': case 'j': t = {300, 2250, 3000, 60, 120, 200, c == 'j' ? 0.8 : 1, 0, 0, 0, 0, 0}; break;
        case 'o': t = {450, 860, 2450, 70, 90, 150, 1, 0, 0, 0, 0, 0}; break;
        case 'O': t = {590, 960, 2450, 80, 90, 150, 1, 0, 0, 0, 0, 0}; break;
        default: t = {330, 760, 2300, 70, 90, 150, c == 'w' ? 0.8 : 0.95, 0, 0, 0, 0, 0}; break;   // u, w
    }
    if (nasal) { t.F1 *= 0.92; t.B1 *= 1.8; t.av *= 0.85; t.anas = 0.55; }
    return t;
}
}  // namespace detail

// Sintetiza 'text' em PCM 16 bits mono a FS Hz. Retorna o numero de amostras (0 em falha).
inline size_t synth(const char* text, kbuf& pcm, const Voice& vc = Voice{}) {
    using detail::Target;
    static Ph ph[1024];
    int n = to_phonemes(text, ph, 1024);
    if (n <= 0) return 0;
    // ---- segmentos (alvo, duracao em quadros)
    struct Seg { Target t; int frames; bool stressed; char c; };
    static Seg seg[2400];
    int ns = 0;
    double rate = vc.rate < 0.5 ? 0.5 : vc.rate > 2.5 ? 2.5 : vc.rate;
    auto frames_of = [&](int ms) { int f = static_cast<int>(ms / rate / 5.0 + 0.5); return f < 1 ? 1 : f; };
    auto next_vowel = [&](int i) -> Target {
        for (int k = i + 1; k < n; ++k) { if (is_vowel_ph(ph[k].c) || ph[k].c == 'j' || ph[k].c == 'w') return detail::vowel_t(ph[k].c, ph[k].nasal); if (ph[k].c == ' ' || ph[k].c == ',' || ph[k].c == '.') break; }
        for (int k = i - 1; k >= 0; --k) if (is_vowel_ph(ph[k].c)) return detail::vowel_t(ph[k].c, ph[k].nasal);
        return detail::vowel_t('6', false);
    };
    auto add = [&](const Target& t, int ms, bool st, char c) { if (ns < 2400) seg[ns++] = Seg{t, frames_of(ms), st, c}; };
    for (int i = 0; i < n; ++i) {
        char c = ph[i].c;
        bool last_in_word = i + 1 >= n || ph[i + 1].c == ' ' || ph[i + 1].c == ',' || ph[i + 1].c == '.' || ph[i + 1].c == '?';
        if (is_vowel_ph(c) || c == 'j' || c == 'w') {
            int ms = c == 'j' || c == 'w' ? 55 : ph[i].stress ? 145 : last_in_word ? 80 : 85;
            if (ph[i].nasal) ms += 20;
            add(detail::vowel_t(c, ph[i].nasal), ms, ph[i].stress, c);
            continue;
        }
        Target v = next_vowel(i);
        Target t = v; t.av = 0; t.aasp = 0; t.afric = 0; t.anas = 0;
        switch (c) {
            case ' ': break;
            case ',': add(t, 170, false, ','); break;
            case '.': add(t, 300, false, '.'); break;
            case '?': add(t, 300, false, '?'); break;
            case 'p': case 't': case 'k': case 'b': case 'd': case 'g': {
                bool voiced = c == 'b' || c == 'd' || c == 'g';
                Target cl = t;
                // loci (Delattre): labial F2 baixo, alveolar ~1700, velar ~ F2 da vogal +
                cl.F2 = c == 'p' || c == 'b' ? 900 : c == 't' || c == 'd' ? 1700 : v.F2 * 1.05 + 150;
                cl.F1 = 220;
                if (voiced) { cl.av = 0.22; cl.B1 = 200; }
                add(cl, voiced ? 50 : 65, false, c);
                Target bu = cl; bu.av = voiced ? 0.25 : 0; bu.afric = voiced ? 0.35 : 0.6;
                bu.ffric = c == 'p' || c == 'b' ? 1100 : c == 't' || c == 'd' ? 4200 : 2300; bu.bfric = 1400;
                add(bu, 15, false, c);
                if (!voiced) { Target as = v; as.av = 0; as.aasp = 0.25; add(as, 20, false, c); }
                break;
            }
            case 'C': case 'G': {
                bool voiced = c == 'G';
                Target cl = t; cl.F1 = 220; cl.F2 = 1800; if (voiced) cl.av = 0.2;
                add(cl, 45, false, c);
                Target fr = cl; fr.afric = 0.75; fr.ffric = 3000; fr.bfric = 1600; fr.av = voiced ? 0.3 : 0;
                add(fr, 70, false, c);
                break;
            }
            case 'f': case 'v': case 's': case 'z': case 'S': case 'Z': {
                bool voiced = c == 'v' || c == 'z' || c == 'Z';
                Target fr = t; fr.F1 = 300;
                fr.afric = c == 'f' || c == 'v' ? 0.28 : 0.8;
                fr.ffric = c == 'f' || c == 'v' ? 6000 : c == 's' || c == 'z' ? 5600 : 3000;
                fr.bfric = c == 'f' || c == 'v' ? 4000 : c == 's' || c == 'z' ? 2200 : 1800;
                fr.F2 = c == 'S' || c == 'Z' ? 1900 : c == 's' || c == 'z' ? 1700 : 1000;
                if (voiced) { fr.av = 0.4; fr.afric *= 0.6; }
                add(fr, voiced ? 85 : 100, false, c);
                break;
            }
            case 'R': {   // fricativa posterior (carioca [x]/[h]): ruido de aspiracao nos formantes da vogal
                Target r = v; r.av = 0; r.aasp = 0.45; r.B1 *= 2; r.B2 *= 1.5;
                add(r, last_in_word ? 70 : 85, false, c);
                break;
            }
            case 'r': { Target r = v; r.F1 = 420; r.F2 = 1500; r.F3 = 2400; r.av = 0.45; add(r, 28, false, c); break; }
            case 'l': { Target l = v; l.F1 = 360; l.F2 = 1150; l.F3 = 2600; l.av = 0.75; l.B2 = 150; add(l, 60, false, c); break; }
            case 'L': { Target l = v; l.F1 = 300; l.F2 = 2050; l.F3 = 2750; l.av = 0.7; add(l, 80, false, c); break; }
            case 'm': case 'n': case 'J': {
                Target m = t; m.F1 = 260; m.B1 = 120; m.F2 = c == 'm' ? 1050 : c == 'n' ? 1550 : 2050; m.F3 = 2500; m.B2 = 300; m.av = 0.55; m.anas = 0.7;
                add(m, c == 'J' ? 80 : 65, false, c);
                break;
            }
            default: break;
        }
    }
    if (ns == 0) return 0;
    int total_frames = 0;
    for (int i = 0; i < ns; ++i) total_frames += seg[i].frames;
    total_frames += 8;   // cauda
    size_t N = static_cast<size_t>(total_frames) * FRAME;
    float* buf = static_cast<float*>(kmalloc(N * sizeof(float)));
    if (!buf) return 0;
    // ---- estado
    struct Res { double a = 0, b = 0, c = 0, y1 = 0, y2 = 0;
        void set(double F, double B) { double r = kmath::exp(-kmath::PI * B / FS); c = -r * r; b = 2 * r * kmath::cos(2 * kmath::PI * F / FS); a = 1 - b - c; }
        double run(double x) { double y = a * x + b * y1 + c * y2; y2 = y1; y1 = y; return y; } };
    Res r1, r2, r3, r4, rf, rn;
    Target cur = seg[0].t;
    double phase = 0, prev_g = 0;
    uint32_t rng = 0x12345u;
    auto noise = [&]() { rng = rng * 1664525u + 1013904223u; return (static_cast<double>(rng >> 8) / 8388608.0) - 1.0; };
    int fi = 0;
    bool question = false;
    for (int i = 0; i < ns; ++i) if (seg[i].c == '?') question = true;
    r4.set(3500, 250);
    size_t si = 0;
    for (int s = 0; s <= ns; ++s) {
        const Target& tg = s < ns ? seg[s].t : seg[ns - 1].t;
        int frames = s < ns ? seg[s].frames : 8;
        bool st = s < ns && seg[s].stressed;
        for (int f = 0; f < frames; ++f, ++fi) {
            double k = 0.35, ka = 0.5;
            cur.F1 += (tg.F1 - cur.F1) * k; cur.F2 += (tg.F2 - cur.F2) * k; cur.F3 += (tg.F3 - cur.F3) * k;
            cur.B1 += (tg.B1 - cur.B1) * k; cur.B2 += (tg.B2 - cur.B2) * k; cur.B3 += (tg.B3 - cur.B3) * k;
            double tav = s < ns ? tg.av : 0;
            cur.av += (tav - cur.av) * ka; cur.aasp += ((s < ns ? tg.aasp : 0) - cur.aasp) * ka;
            cur.afric += ((s < ns ? tg.afric : 0) - cur.afric) * 0.7; cur.anas += ((s < ns ? tg.anas : 0) - cur.anas) * ka;
            if (tg.ffric > 0) { cur.ffric = tg.ffric; cur.bfric = tg.bfric; }
            r1.set(cur.F1, cur.B1); r2.set(cur.F2, cur.B2); r3.set(cur.F3, cur.B3);
            rf.set(cur.ffric > 0 ? cur.ffric : 4000, cur.bfric > 0 ? cur.bfric : 2000);
            rn.set(270, 100);
            // entonacao: declinacao 1,12 -> 0,85; tonica +14 %; pergunta sobe no fim
            double prog = static_cast<double>(fi) / total_frames;
            double f0 = vc.f0 * (1.12 - 0.27 * prog) * (st ? 1.14 : 1.0);
            if (question && prog > 0.75) f0 *= 1.0 + (prog - 0.75) * 1.8;
            for (int q = 0; q < FRAME && si < N; ++q, ++si) {
                phase += f0 / FS;
                if (phase >= 1) phase -= 1;
                // pulso de Rosenberg (abertura 40 %, fechamento 16 %); derivada = radiacao labial
                double g = phase < 0.4 ? 0.5 * (1 - kmath::cos(kmath::PI * phase / 0.4)) : phase < 0.56 ? kmath::cos(kmath::PI * (phase - 0.4) / 0.32) : 0;
                double dg = (g - prev_g) * 18.0; prev_g = g;
                double nz = noise();
                double src = cur.av * dg + cur.aasp * nz * 0.6 + (cur.av > 0.05 ? cur.av * 0.04 * nz : 0);
                double y = r4.run(r3.run(r2.run(r1.run(src))));
                y += cur.anas * rn.run(cur.av * dg) * 0.6;
                // fricacao: ruido -> ressonador paralelo, filtrado em passa-alta de 1a ordem
                double fz = rf.run(nz);
                y += cur.afric * (fz - 0.6 * rf.y2) * 0.9;
                buf[si] = static_cast<float>(y);
            }
        }
    }
    // ---- normaliza em pico (-3 dB) e converte
    double peak = 1e-9;
    for (size_t i = 0; i < si; ++i) { double a = buf[i] < 0 ? -buf[i] : buf[i]; if (a > peak) peak = a; }
    double gain = 0.70 * 32767.0 / peak;
    size_t start = pcm.size;
    if (!pcm.reserve(start + si * 2)) { kfree(buf); return 0; }
    for (size_t i = 0; i < si; ++i) {
        double v = buf[i] * gain;
        // rampa de 5 ms nas bordas (sem estalo)
        if (i < 80) v *= static_cast<double>(i) / 80;
        if (si - i < 80) v *= static_cast<double>(si - i) / 80;
        int32_t s = static_cast<int32_t>(v);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        int16_t s16 = static_cast<int16_t>(s);
        pcm.append(&s16, 2);
    }
    kfree(buf);
    return si;
}

// WAV mono 16 bits (para exportar o que o narrador fala)
inline void wav(const int16_t* pcm, size_t n, kbuf& out, uint32_t rate = FS) {
    auto u32 = [&](uint32_t v) { uint8_t b[4] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 24)}; out.append(b, 4); };
    auto u16 = [&](uint16_t v) { uint8_t b[2] = {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)}; out.append(b, 2); };
    out.append("RIFF", 4); u32(static_cast<uint32_t>(36 + n * 2)); out.append("WAVEfmt ", 8);
    u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    out.append("data", 4); u32(static_cast<uint32_t>(n * 2)); out.append(pcm, n * 2);
}

}  // namespace tts

