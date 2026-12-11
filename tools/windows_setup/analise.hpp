#pragma once
// GiraOS Setup para Windows ‚Äî leitura das saidas das ferramentas do Windows, sem depender do idioma.
// Funcoes puras (so std::wstring): cobertas pelo --autoteste com saidas reais em pt-BR, en-US, es-ES e de-DE.
#include <string>
#include <vector>
#include <cstdint>
#include <cwctype>
#include <cwchar>

namespace gs {

// ---------------------------------------------------------------- numeros com unidade
// "1538 MB", "1.538 MB", "1 538 MB", "12,5 GB", "12.5 GB" -> bytes. `p` aponta para o primeiro digito.
inline bool parse_size_at(const std::wstring& s, size_t p, uint64_t& bytes, size_t* end = nullptr) {
    bytes = 0;
    if (p >= s.size() || !iswdigit(s[p])) return false;

    std::wstring tok;
    size_t i = p;
    while (i < s.size() && (iswdigit(s[i]) || s[i] == L'.' || s[i] == L',' || s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F)) {
        if ((s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F) && !(i + 1 < s.size() && iswdigit(s[i + 1]))) break;
        tok += s[i++];
    }
    while (i < s.size() && (s[i] == L' ' || s[i] == 0xA0 || s[i] == 0x202F)) ++i;
    if (i >= s.size() || i + 1 >= s.size()) return false;

    const wchar_t u0 = (wchar_t)towupper(s[i]);
    const wchar_t u1 = (wchar_t)towupper(s[i + 1]);
    if (u1 != L'B') return false;
    const uint64_t mul = u0 == L'K' ? 1024ull : u0 == L'M' ? (1024ull * 1024ull) :
                         u0 == L'G' ? (1024ull * 1024ull * 1024ull) :
                         u0 == L'T' ? (1024ull * 1024ull * 1024ull * 1024ull) : 0ull;
    if (mul == 0) return false;

    // O √∫ltimo separador com exatamente tr√™s d√≠gitos √† direita √© agrupamento de milhar;
    // os demais casos s√£o decimais. O c√°lculo abaixo √© inteiro e saturado: nunca converte
    // double fora da faixa de uint64_t.
    std::wstring digits;
    int dec_pos = -1;
    size_t last_sep = std::wstring::npos;
    for (size_t k = 0; k < tok.size(); ++k)
        if (tok[k] == L'.' || tok[k] == L',') last_sep = k;
    for (size_t k = 0; k < tok.size(); ++k) {
        if (iswdigit(tok[k])) digits += tok[k];
        else if (k == last_sep) {
            size_t after = 0;
            for (size_t j = k + 1; j < tok.size() && iswdigit(tok[j]); ++j©~◊´˚Ëüi˚^Øw^rö,ä{]ä≠≤»≥z'›ä≠±È©∑*ﬁ∂ÍÁ}©ly '≤€"ÕÎpÜâ^zw