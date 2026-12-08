#pragma once
// Contatos — v2.6.
//  * vCard 2.1 / 3.0 / 4.0 (RFC 2426 / RFC 6350): desdobramento de linhas,
//    grupos (item1.TEL), parametros TYPE em todas as grafias, escapes, e
//    QUOTED-PRINTABLE (exportacoes antigas de Android/Nokia);
//  * CSV do Google Contatos (formato novo e antigo) e do Outlook;
//  * exportacao vCard 3.0 (aceita por iCloud, Google, Outlook, Android, iOS);
//  * mesclagem de duplicados por telefone E.164 / e-mail;
//  * busca por nome sem acento, por digitos do telefone e por T9 (teclado do
//    discador: "2" = abc...), e identificacao de chamadas pelos 8 ultimos digitos.
// Sem E/S: o aplicativo le/grava os arquivos (ui/apps/app_contacts.hpp).
#include "../include/types.hpp"
#include "heap.hpp"
#include "telephony/operators_br.hpp"

namespace contatos {

struct Phone { char num[24]; char tipo[12]; };
struct Email { char addr[64]; char tipo[12]; };

struct Contact {
    uint32_t id = 0;
    char fn[64]{}, given[32]{}, family[32]{}, org[48]{}, title[32]{}, note[160]{}, bday[12]{}, uid[64]{};
    Phone tel[4]{}; uint8_t ntel = 0;
    Email email[3]{}; uint8_t nemail = 0;
    bool fav = false;
    char origem[12]{};     // "local", "icloud", "google", "carddav", "csv"
    char href[160]{};      // recurso CardDAV (para PUT/DELETE)
    char etag[64]{};
    uint32_t chamadas = 0;
    int64_t ultima = 0;    // epoch da ultima interacao
};

// ---------------------------------------------------------------- texto
inline char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

// Remove acentos de UTF-8 latino (a-acento -> a, c-cedilha -> c...) e baixa a caixa.
inline void fold(const char* s, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; s[i] && o + 1 < cap;) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c == 0xC3 && s[i + 1]) {
            uint8_t d = static_cast<uint8_t>(s[i + 1]) | 0x20;    // minuscula
            char r = '?';
            if (d >= 0xA0 && d <= 0xA5) r = 'a'; else if (d == 0xA7) r = 'c';
            else if (d >= 0xA8 && d <= 0xAB) r = 'e'; else if (d >= 0xAC && d <= 0xAF) r = 'i';
            else if (d == 0xB1) r = 'n'; else if ((d >= 0xB2 && d <= 0xB6) || d == 0xB8) r = 'o';
            else if (d >= 0xB9 && d <= 0xBC) r = 'u'; else if (d == 0xBD || d == 0xBF) r = 'y';
            out[o++] = r; i += 2; continue;
        }
        if (c >= 0x80) { ++i; while ((static_cast<uint8_t>(s[i]) & 0xC0) == 0x80) ++i; continue; }
        out[o++] = lower_ascii(static_cast<char>(c)); ++i;
    }
    out[o] = 0;
}
inline char t9(char c) {
    static constexpr char M[] = "22233344455566677778889999";
    return (c >= 'a' && c <= 'z') ? M[c - 'a'] : (c >= '0' && c <= '9') ? c : 0;
}
inline void digits_of(const char* s, char* out, size_t cap) {
    size_t o = 0;
    for (; *s && o + 1 < cap; ++s) if (*s >= '0' && *s <= '9') out[o++] = *s;
    out[o] = 0;
}
inline bool same_phone(const char* a, const char* b) {
    char x[24], y[24]; digits_of(a, x, sizeof(x)); digits_of(b, y, sizeof(y));
    size_t n = kstd::strlen(x), m = kstd::strlen(y);
    if (n < 8 || m < 8) return n && kstd::streq(x, y);
    return kstd::streq(x + n - 8, y + m - 8);                        // 8 ultimos digitos
}

// ---------------------------------------------------------------- vCard: leitura
inline int hexd(char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1; }

inline void unescape(const char* v, size_t n, char* out, size_t cap, bool qp) {
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; ++i) {
        char c = v[i];
        if (qp && c == '=') {
            int hi = i + 1 < n ? hexd(v[i + 1]) : -1;
            int lo = i + 2 < n ? hexd(v[i + 2]) : -1;
            if (hi >= 0 && lo >= 0) { out[o++] = static_cast<char>(hi << 4 | lo); i += 2; continue; }
        }
        if (c == '\\' && i + 1 < n) {
            char d = v[++i];
            out[o++] = (d == 'n' || d == 'N') ? '\n' : d;
            continue;
        }
        out[o++] = c;
    }
    out[o] = 0;
}
// Componente k de um valor estruturado "a;b;c" (respeita "\;").
inline void component(const char* v, int k, char* out, size_t cap) {
    int i = 0; size_t o = 0;
    for (const char* p = v; *p; ++p) {
        if (*p == '\\' && p[1]) { if (i == k && o + 1 < cap) { out[o++] = p[1]; } ++p; continue; }
        if (*p == ';') { if (i == k) break; ++i; continue; }
        if (i == k && o + 1 < cap) out[o++] = *p;
    }
    out[o] = 0;
}
inline void tipo_de(const char* params, char* out, size_t cap) {
    char f[200]; fold(params, f, sizeof(f));
    const char* t = kstd::contains(f, "cell") ? "celular" : kstd::contains(f, "work") ? "trabalho" : kstd::contains(f, "home") ? "casa" :
                    kstd::contains(f, "fax") ? "fax" : kstd::contains(f, "main") ? "principal" : "outro";
    kstd::strcpy_safe(out, t, cap);
}

inline size_t parse_vcards(const char* src, size_t n, kvec<Contact>& out, const char* origem);

// ---------------------------------------------------------------- vCard: escrita
inline void put_escaped(kbuf& b, const char* s) {
    for (; *s; ++s) {
        if (*s == '\n') b.append("\\n", 2);
        else if (*s == ',' || *s == ';' || *s == '\\') { b.push('\\'); b.push(*s); }
        else if (*s != '\r') b.push(*s);
    }
}
// Dobra em 75 octetos sem partir sequencias UTF-8 (RFC 6350 sec. 3.2).
inline void put_line(kbuf& b, const char* line, size_t n) {
    size_t col = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = static_cast<uint8_t>(line[i]);
        if (col >= 74 && (c & 0xC0) != 0x80) { b.append("\r\n ", 3); col = 1; }
        b.push(static_cast<char>(c)); ++col;
    }
    b.append("\r\n", 2);
}
inline void serialize(const Contact& c, kbuf& b) {
    kbuf l;
    auto prop = [&](const char* name, const char* val, bool esc = true) {
        if (!val || !val[0]) return;
        l.clear(); l.append(name); l.push(':');
        if (esc) put_escaped(l, val); else l.append(val);
        put_line(b, l.data, l.size);
    };
    b.append("BEGIN:VCARD\r\nVERSION:3.0\r\n");
    prop("FN", c.fn[0] ? c.fn : "Sem nome");
    l.clear(); l.append("N:"); put_escaped(l, c.family); l.push(';'); put_escaped(l, c.given); l.append(";;;");
    put_line(b, l.data, l.size);
    prop("ORG", c.org); prop("TITLE", c.title); prop("BDAY", c.bday, false); prop("NOTE", c.note);
    for (int i = 0; i < c.ntel; ++i) {
        const char* t = kstd::streq(c.tel[i].tipo, "celular") ? "CELL" : kstd::streq(c.tel[i].tipo, "trabalho") ? "WORK" : kstd::streq(c.tel[i].tipo, "casa") ? "HOME" : "VOICE";
        l.clear(); l.append("TEL;TYPE="); l.append(t); if (i == 0) l.append(",pref"); l.push(':'); l.append(c.tel[i].num);
        put_line(b, l.data, l.size);
    }
    for (int i = 0; i < c.nemail; ++i) {
        l.clear(); l.append("EMAIL;TYPE=INTERNET"); if (kstd::streq(c.email[i].tipo, "trabalho")) l.append(",WORK"); l.push(':'); l.append(c.email[i].addr);
        put_line(b, l.data, l.size);
    }
    if (c.fav) b.append("CATEGORIES:starred\r\n");
    prop("UID", c.uid, false);
    b.append("END:VCARD\r\n");
    l.release();
}

// ---------------------------------------------------------------- agenda
class Book {
public:
    kvec<Contact> v;

    void clear() { v.clear(); next_id_ = 1; }
    void release() { v.release(); }
    size_t size() const { return v.size; }

    Contact* add(const Contact& c) {
        Contact x = c;
        x.id = next_id_++;
        if (!x.uid[0]) make_uid(x);
        if (!x.fn[0]) derive_fn(x);
        normalize(x);
        if (!v.push(x)) return nullptr;
        return &v.back();
    }
    Contact* by_id(uint32_t id) { for (size_t i = 0; i < v.size; ++i) if (v[i].id == id) return &v[i]; return nullptr; }
    bool remove(uint32_t id) { for (size_t i = 0; i < v.size; ++i) if (v[i].id == id) { v.erase(i); return true; } return false; }

    // Importa e MESCLA (duplicados por telefone/e-mail/UID viram um so).
    struct ImportResult { size_t lidos = 0, novos = 0, mesclados = 0; };
    ImportResult import_vcf(const char* src, size_t n, const char* origem) {
        kvec<Contact> tmp;
        ImportResult r;
        r.lidos = parse_vcards(src, n, tmp, origem);
        merge_all(tmp, r);
        tmp.release();
        return r;
    }
    ImportResult import_csv(const char* src, size_t n) {
        kvec<Contact> tmp;
        ImportResult r;
        r.lidos = parse_csv(src, n, tmp);
        merge_all(tmp, r);
        tmp.release();
        return r;
    }
    void export_vcf(kbuf& out) const { for (size_t i = 0; i < v.size; ++i) serialize(v[i], out); }

    // Busca com pontuacao: nome (prefixo de palavra > contido), T9, digitos.
    // Retorna ate `max` ids ordenados por relevancia (favoritos e frequentes primeiro no empate).
    int search(const char* q, uint32_t* ids, int max) const {
        char fq[64]; fold(q, fq, sizeof(fq));
        bool numeric = fq[0] != 0;
        for (const char* p = fq; *p; ++p) if (!((*p >= '0' && *p <= '9') || *p == ' ' || *p == '+' || *p == '-' || *p == '(' || *p == ')')) numeric = false;
        char dq[32]; digits_of(fq, dq, sizeof(dq));
        struct Hit { uint32_t id; int score; };
        static Hit hits[512];
        int nh = 0;
        for (size_t i = 0; i < v.size && nh < 512; ++i) {
            const Contact& c = v[i];
            int s = 0;
            char fn[64]; fold(c.fn, fn, sizeof(fn));
            if (!fq[0]) s = 1;
            else if (!numeric) {
                if (kstd::starts_with(fn, fq)) s = 100;
                else if (word_prefix(fn, fq)) s = 80;
                else if (kstd::contains(fn, fq)) s = 50;
                else { char fo[48]; fold(c.org, fo, sizeof(fo)); if (fq[1] && kstd::contains(fo, fq)) s = 30; }
                for (int k = 0; !s && k < c.nemail; ++k) { char fe[64]; fold(c.email[k].addr, fe, sizeof(fe)); if (kstd::contains(fe, fq)) s = 25; }
            } else if (dq[0]) {
                // T9 no nome
                char t[64]; size_t o = 0; bool wstart = true; char tw[64]; size_t tn = 0;
                for (const char* p = fn; *p && o + 1 < sizeof(t); ++p) { char d = t9(*p); if (d) { t[o++] = d; if (wstart && tn + 1 < sizeof(tw)) tw[tn++] = '|'; if (tn + 1 < sizeof(tw)) tw[tn++] = d; wstart = false; } else wstart = true; }
                t[o] = 0; tw[tn] = 0;
                char pat[40] = "|"; kstd::strcat_safe(pat, dq, sizeof(pat));
                if (kstd::starts_with(t, dq)) s = 90;
                else if (kstd::contains(tw, pat)) s = 70;
                for (int k = 0; k < c.ntel; ++k) { char d[24]; digits_of(c.tel[k].num, d, sizeof(d)); if (kstd::contains(d, dq)) { int sc = kstd::ends_with(d, dq) ? 95 : 60; if (sc > s) s = sc; } }
            }
            if (s) {
                s = s * 16 + (c.fav ? 8 : 0) + (c.chamadas > 7 ? 7 : static_cast<int>(c.chamadas));
                hits[nh++] = {c.id, s};
            }
        }
        // ordenacao estavel por pontuacao (insercao: listas pequenas)
        for (int i = 1; i < nh; ++i) { Hit h = hits[i]; int j = i - 1; while (j >= 0 && hits[j].score < h.score) { hits[j + 1] = hits[j]; --j; } hits[j + 1] = h; }
        int k = nh < max ? nh : max;
        for (int i = 0; i < k; ++i) ids[i] = hits[i].id;
        return k;
    }
    // Identificador de chamadas/mensagens.
    const Contact* caller(const char* num) const {
        for (size_t i = 0; i < v.size; ++i) for (int k = 0; k < v[i].ntel; ++k) if (same_phone(v[i].tel[k].num, num)) return &v[i];
        return nullptr;
    }
    // Ordem alfabetica sem acento (para a lista).
    void sort_by_name() {
        for (size_t i = 1; i < v.size; ++i) {
            Contact c = v[i]; char a[64]; fold(c.fn, a, sizeof(a));
            size_t j = i;
            while (j > 0) { char b[64]; fold(v[j - 1].fn, b, sizeof(b)); if (kstd::strcmp(b, a) <= 0) break; v[j] = v[j - 1]; --j; }
            v[j] = c;
        }
    }

private:
    static bool word_prefix(const char* s, const char* q) {
        for (const char* p = s; *p; ++p) if ((p == s || p[-1] == ' ') && kstd::starts_with(p, q)) return true;
        return false;
    }
    void make_uid(Contact& c) {
        // UID estavel derivado do conteudo (FNV-1a), formato de UUID
        uint64_t h = 0xcbf29ce484222325ULL;
        auto mix = [&](const char* s) { for (; *s; ++s) { h ^= static_cast<uint8_t>(*s); h *= 0x100000001b3ULL; } };
        mix(c.fn); mix(c.given); mix(c.family); for (int i = 0; i < c.ntel; ++i) mix(c.tel[i].num); for (int i = 0; i < c.nemail; ++i) mix(c.email[i].addr);
        h ^= next_id_ * 0x9E3779B97F4A7C15ULL;
        static constexpr char HX[] = "0123456789abcdef";
        char u[40]; size_t o = 0;
        kstd::strcpy_safe(u, "giraos-", sizeof(u)); o = 7;
        for (int i = 0; i < 16; ++i) { u[o++] = HX[(h >> (60 - 4 * i)) & 15]; }
        u[o] = 0;
        kstd::strcpy_safe(c.uid, u, sizeof(c.uid));
    }
    static void derive_fn(Contact& c) {
        c.fn[0] = 0;
        kstd::strcat_safe(c.fn, c.given, sizeof(c.fn));
        if (c.given[0] && c.family[0]) kstd::strcat_safe(c.fn, " ", sizeof(c.fn));
        kstd::strcat_safe(c.fn, c.family, sizeof(c.fn));
        if (!c.fn[0]) kstd::strcpy_safe(c.fn, c.org[0] ? c.org : (c.ntel ? c.tel[0].num : (c.nemail ? c.email[0].addr : "Sem nome")), sizeof(c.fn));
    }
    static void normalize(Contact& c) {
        for (int i = 0; i < c.ntel; ++i) {
            char e[24];
            if (operadoras::normaliza_e164(c.tel[i].num, "21", e, sizeof(e)) && e[0] == '+') kstd::strcpy_safe(c.tel[i].num, e, sizeof(c.tel[i].num));
        }
        for (int i = 0; i < c.nemail; ++i) for (char* p = c.email[i].addr; *p; ++p) *p = lower_ascii(*p);
    }
    Contact* find_dup(const Contact& c) {
        for (size_t i = 0; i < v.size; ++i) {
            Contact& o = v[i];
            if (c.uid[0] && kstd::streq(c.uid, o.uid)) return &o;
            for (int a = 0; a < c.ntel; ++a) for (int b = 0; b < o.ntel; ++b) if (same_phone(c.tel[a].num, o.tel[b].num)) return &o;
            for (int a = 0; a < c.nemail; ++a) for (int b = 0; b < o.nemail; ++b) if (kstd::streq(c.email[a].addr, o.email[b].addr)) return &o;
        }
        return nullptr;
    }
    static void fill(char* dst, const char* src, size_t cap) { if (!dst[0] && src[0]) kstd::strcpy_safe(dst, src, cap); }
    void merge_all(kvec<Contact>& tmp, ImportResult& r) {
        for (size_t i = 0; i < tmp.size; ++i) {
            Contact c = tmp[i];
            normalize(c);
            Contact* d = find_dup(c);
            if (!d) { if (add(c)) ++r.novos; continue; }
            ++r.mesclados;
            if (kstd::strlen(c.fn) > kstd::strlen(d->fn)) kstd::strcpy_safe(d->fn, c.fn, sizeof(d->fn));
            fill(d->given, c.given, sizeof(d->given)); fill(d->family, c.family, sizeof(d->family));
            fill(d->org, c.org, sizeof(d->org)); fill(d->title, c.title, sizeof(d->title));
            fill(d->note, c.note, sizeof(d->note)); fill(d->bday, c.bday, sizeof(d->bday));
            for (int a = 0; a < c.ntel; ++a) {
                bool have = false; for (int b = 0; b < d->ntel; ++b) have = have || same_phone(c.tel[a].num, d->tel[b].num);
                if (!have && d->ntel < 4) d->tel[d->ntel++] = c.tel[a];
            }
            for (int a = 0; a < c.nemail; ++a) {
                bool have = false; for (int b = 0; b < d->nemail; ++b) have = have || kstd::streq(c.email[a].addr, d->email[b].addr);
                if (!have && d->nemail < 3) d->email[d->nemail++] = c.email[a];
            }
            d->fav = d->fav || c.fav;
        }
    }

    // CSV RFC 4180 (aspas, "" escapado, quebras de linha dentro de aspas).
    static size_t csv_fields(const char* s, size_t n, size_t& pos, kvec<kbuf>& f) {
        for (size_t i = 0; i < f.size; ++i) f[i].clear();
        size_t k = 0;
        if (pos >= n) return 0;
        bool q = false;
        auto cur = [&]() -> kbuf& { while (f.size <= k) { kbuf b; f.push(b); } return f[k]; };
        cur();
        while (pos < n) {
            char c = s[pos++];
            if (q) {
                if (c == '"') { if (pos < n && s[pos] == '"') { cur().push('"'); ++pos; } else q = false; }
                else cur().push(c);
            } else if (c == '"') q = true;
            else if (c == (semicolon_ ? ';' : ',')) { ++k; cur(); }
            else if (c == '\n') break;
            else if (c != '\r') cur().push(c);
        }
        return k + 1;
    }
    static inline bool semicolon_ = false;
    static int col(kvec<kbuf>& head, size_t nh, const char* name) {
        for (size_t i = 0; i < nh; ++i) if (head[i].size && kstd::strcasecmp(head[i].data, name) == 0) return static_cast<int>(i);
        return -1;
    }
    static const char* val(kvec<kbuf>& row, size_t nr, int c) { return (c >= 0 && static_cast<size_t>(c) < nr && row[static_cast<size_t>(c)].size) ? row[static_cast<size_t>(c)].data : ""; }
    size_t parse_csv(const char* s, size_t n, kvec<Contact>& out) {
        // BOM UTF-8
        size_t pos = (n >= 3 && static_cast<uint8_t>(s[0]) == 0xEF && static_cast<uint8_t>(s[1]) == 0xBB && static_cast<uint8_t>(s[2]) == 0xBF) ? 3 : 0;
        // separador: ";" se a primeira linha tiver mais ";" que "," (Excel pt-BR)
        size_t commas = 0, semis = 0;
        for (size_t i = pos; i < n && s[i] != '\n'; ++i) { commas += s[i] == ','; semis += s[i] == ';'; }
        semicolon_ = semis > commas;
        kvec<kbuf> head, row;
        size_t nh = csv_fields(s, n, pos, head);
        // garante terminador nulo nos campos
        for (size_t i = 0; i < nh; ++i) head[i].push(0);
        int c_name = col(head, nh, "Name"), c_first = col(head, nh, "First Name"), c_given = col(head, nh, "Given Name");
        int c_last = col(head, nh, "Last Name"), c_family = col(head, nh, "Family Name");
        int c_org = col(head, nh, "Organization Name"); if (c_org < 0) c_org = col(head, nh, "Organization 1 - Name"); if (c_org < 0) c_org = col(head, nh, "Company");
        int c_title = col(head, nh, "Organization Title"); if (c_title < 0) c_title = col(head, nh, "Organization 1 - Title"); if (c_title < 0) c_title = col(head, nh, "Job Title");
        int c_bday = col(head, nh, "Birthday"), c_notes = col(head, nh, "Notes");
        int c_labels = col(head, nh, "Labels"); if (c_labels < 0) c_labels = col(head, nh, "Group Membership");
        int c_tel[6], c_tel_t[6], c_mail[3];
        static constexpr const char* TV[] = {"Phone 1 - Value", "Phone 2 - Value", "Phone 3 - Value", "Mobile Phone", "Home Phone", "Business Phone"};
        static constexpr const char* TT[] = {"Phone 1 - Label", "Phone 2 - Label", "Phone 3 - Label", "", "", ""};
        static constexpr const char* TT_OLD[] = {"Phone 1 - Type", "Phone 2 - Type", "Phone 3 - Type", "", "", ""};
        static constexpr const char* MV[] = {"E-mail 1 - Value", "E-mail 2 - Value", "E-mail Address"};
        for (int i = 0; i < 6; ++i) { c_tel[i] = col(head, nh, TV[i]); c_tel_t[i] = TT[i][0] ? col(head, nh, TT[i]) : -1; if (c_tel_t[i] < 0 && TT_OLD[i][0]) c_tel_t[i] = col(head, nh, TT_OLD[i]); }
        for (int i = 0; i < 3; ++i) c_mail[i] = col(head, nh, MV[i]);
        size_t got = 0;
        while (pos < n) {
            size_t nr = csv_fields(s, n, pos, row);
            for (size_t i = 0; i < nr; ++i) row[i].push(0);
            if (nr <= 1 && (!nr || !row[0].size || !row[0].data[0])) continue;
            Contact c{};
            kstd::strcpy_safe(c.origem, "csv", sizeof(c.origem));
            kstd::strcpy_safe(c.fn, val(row, nr, c_name), sizeof(c.fn));
            kstd::strcpy_safe(c.given, *val(row, nr, c_first) ? val(row, nr, c_first) : val(row, nr, c_given), sizeof(c.given));
            kstd::strcpy_safe(c.family, *val(row, nr, c_last) ? val(row, nr, c_last) : val(row, nr, c_family), sizeof(c.family));
            kstd::strcpy_safe(c.org, val(row, nr, c_org), sizeof(c.org));
            kstd::strcpy_safe(c.title, val(row, nr, c_title), sizeof(c.title));
            kstd::strcpy_safe(c.bday, val(row, nr, c_bday), sizeof(c.bday));
            kstd::strcpy_safe(c.note, val(row, nr, c_notes), sizeof(c.note));
            c.fav = kstd::contains(val(row, nr, c_labels), "Starred");
            for (int i = 0; i < 6; ++i) {
                const char* tv = val(row, nr, c_tel[i]);
                // Google junta varios numeros no mesmo campo com " ::: "
                while (*tv && c.ntel < 4) {
                    const char* sep = tv; while (*sep && !(sep[0] == ' ' && sep[1] == ':' && sep[2] == ':' && sep[3] == ':')) ++sep;
                    size_t l = static_cast<size_t>(sep - tv);
                    if (l) {
                        Phone& p = c.tel[c.ntel++];
                        size_t k = l < sizeof(p.num) - 1 ? l : sizeof(p.num) - 1; memcpy(p.num, tv, k); p.num[k] = 0;
                        const char* tt = val(row, nr, c_tel_t[i]);
                        tipo_de(i == 3 ? "cell" : i == 4 ? "home" : i == 5 ? "work" : (*tt ? tt : "cell"), p.tipo, sizeof(p.tipo));
                    }
                    tv = *sep ? sep + 5 : sep;
                }
            }
            for (int i = 0; i < 3; ++i) {
                const char* m = val(row, nr, c_mail[i]);
                if (*m && c.nemail < 3) { kstd::strcpy_safe(c.email[c.nemail].addr, m, sizeof(c.email[0].addr)); kstd::strcpy_safe(c.email[c.nemail].tipo, "casa", 12); ++c.nemail; }
            }
            if (!c.fn[0] && !c.given[0] && !c.family[0] && !c.ntel && !c.nemail) continue;
            if (out.push(c)) ++got;
        }
        for (size_t i = 0; i < head.size; ++i) head[i].release();
        for (size_t i = 0; i < row.size; ++i) row[i].release();
        head.release(); row.release();
        return got;
    }
    uint32_t next_id_ = 1;
};

// A linha (ainda sem terminador) declara QUOTED-PRINTABLE antes do ':'?
inline bool has_qp(const kbuf& l) {
    static constexpr char K[] = "QUOTED-PRINTABLE";
    for (size_t i = 0; i + 16 <= l.size; ++i) {
        if (l.data[i] == ':') return false;
        size_t k = 0;
        while (k < 16 && (l.data[i + k] & ~0x20) == (K[k] & ~0x20)) ++k;
        if (k == 16) return true;
    }
    return false;
}

// Le todos os BEGIN:VCARD..END:VCARD de um texto.
inline size_t parse_vcards(const char* src, size_t n, kvec<Contact>& out, const char* origem) {
    kbuf line;
    Contact c{};
    bool in = false;
    size_t got = 0;
    size_t i = 0;
    while (i < n) {
        // junta linhas dobradas: CRLF + espaco/tab continua a linha anterior;
        // em QUOTED-PRINTABLE, "=" no fim da linha tambem continua (soft break)
        line.clear();
        while (i < n) {
            char ch = src[i];
            if (ch == '\r' || ch == '\n') {
                size_t j = i;
                if (src[j] == '\r') ++j;
                if (j < n && src[j] == '\n') ++j;
                bool soft = line.size && line.data[line.size - 1] == '=' && has_qp(line);
                if (soft) { line.size--; i = j; continue; }
                if (j < n && (src[j] == ' ' || src[j] == '\t')) { i = j + 1; continue; }
                i = j;
                break;
            }
            line.push(ch); ++i;
        }
        line.push(0);
        char* l = line.data;
        if (!l || !l[0]) continue;
        // nome[;params]:valor
        char* colon = nullptr; bool q = false;
        for (char* p = l; *p; ++p) { if (*p == '"') q = !q; else if (*p == ':' && !q) { colon = p; break; } }
        if (!colon) continue;
        *colon = 0;
        char* val = colon + 1;
        char* name = l;
        for (char* p = l; *p && *p != ';'; ++p) if (*p == '.') name = p + 1;      // grupo item1.
        char* params = name; while (*params && *params != ';') ++params;
        bool has_params = *params == ';';
        if (has_params) *params++ = 0;
        char up[24]; size_t k = 0;
        for (char* p = name; *p && k + 1 < sizeof(up); ++p) up[k++] = (*p >= 'a' && *p <= 'z') ? static_cast<char>(*p - 32) : *p;
        up[k] = 0;
        char pu[160]; size_t pk = 0;
        if (has_params) for (char* p = params; *p && pk + 1 < sizeof(pu); ++p) pu[pk++] = (*p >= 'a' && *p <= 'z') ? static_cast<char>(*p - 32) : *p;
        pu[pk] = 0;
        bool qp = kstd::contains(pu, "QUOTED-PRINTABLE");
        size_t vn = kstd::strlen(val);
        if (kstd::streq(up, "BEGIN") && kstd::strcasecmp(val, "VCARD") == 0) { c = Contact{}; in = true; kstd::strcpy_safe(c.origem, origem, sizeof(c.origem)); continue; }
        if (!in) continue;
        if (kstd::streq(up, "END")) {
            in = false;
            for (int t = 0; t < c.ntel; ++t) {
                char e[24];
                if (operadoras::normaliza_e164(c.tel[t].num, "21", e, sizeof(e)) && e[0] == '+') kstd::strcpy_safe(c.tel[t].num, e, sizeof(c.tel[t].num));
            }
            if (c.fn[0] || c.given[0] || c.family[0] || c.ntel || c.nemail || c.org[0]) { if (out.push(c)) ++got; }
            continue;
        }
        char tmp[512];
        if (kstd::streq(up, "FN")) { unescape(val, vn, tmp, sizeof(tmp), qp); kstd::strcpy_safe(c.fn, tmp, sizeof(c.fn)); }
        else if (kstd::streq(up, "N")) {
            unescape(val, vn, tmp, sizeof(tmp), qp);     // ja sem escapes de \; -> use o bruto para componentes
            char raw[512]; kstd::strcpy_safe(raw, val, sizeof(raw));
            if (qp) kstd::strcpy_safe(raw, tmp, sizeof(raw));
            char a[64]; component(raw, 0, a, sizeof(a)); kstd::strcpy_safe(c.family, a, sizeof(c.family));
            component(raw, 1, a, sizeof(a)); kstd::strcpy_safe(c.given, a, sizeof(c.given));
        }
        else if (kstd::streq(up, "TEL") && c.ntel < 4) {
            const char* v2 = val;
            if (kstd::starts_with(v2, "tel:")) v2 += 4;
            unescape(v2, kstd::strlen(v2), tmp, sizeof(tmp), false);
            Phone& p = c.tel[c.ntel++];
            kstd::strcpy_safe(p.num, tmp, sizeof(p.num));
            tipo_de(pu, p.tipo, sizeof(p.tipo));
        }
        else if (kstd::streq(up, "EMAIL") && c.nemail < 3) {
            unescape(val, vn, tmp, sizeof(tmp), false);
            Email& e = c.email[c.nemail++];
            kstd::strcpy_safe(e.addr, tmp, sizeof(e.addr));
            tipo_de(pu, e.tipo, sizeof(e.tipo));
        }
        else if (kstd::streq(up, "ORG")) { char a[64]; component(val, 0, a, sizeof(a)); unescape(a, kstd::strlen(a), tmp, sizeof(tmp), qp); kstd::strcpy_safe(c.org, tmp, sizeof(c.org)); }
        else if (kstd::streq(up, "TITLE")) { unescape(val, vn, tmp, sizeof(tmp), qp); kstd::strcpy_safe(c.title, tmp, sizeof(c.title)); }
        else if (kstd::streq(up, "NOTE")) { unescape(val, vn, tmp, sizeof(tmp), qp); kstd::strcpy_safe(c.note, tmp, sizeof(c.note)); }
        else if (kstd::streq(up, "BDAY")) { kstd::strcpy_safe(c.bday, val, sizeof(c.bday)); }
        else if (kstd::streq(up, "UID")) { kstd::strcpy_safe(c.uid, kstd::starts_with(val, "urn:uuid:") ? val + 9 : val, sizeof(c.uid)); }
        else if (kstd::streq(up, "CATEGORIES") || kstd::streq(up, "X-STARRED")) { char f[128]; fold(val, f, sizeof(f)); if (kstd::contains(f, "starred") || kstd::contains(f, "favorit") || kstd::streq(f, "1") || kstd::streq(f, "true")) c.fav = true; }
    }
    line.release();
    return got;
}

} // namespace contatos
