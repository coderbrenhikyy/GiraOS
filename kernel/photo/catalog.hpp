#pragma once
// GiraOS Elite v2.1 — catalogo estilo Lightroom do Editor de Foto.
// (modules/editores/kernel/photo/catalog.hpp)
//
// O que este header FAZ (e o que NAO faz):
//  * Catalogo em memoria: colecoes, avaliacao 0-5 estrelas, flags
//    (escolhida/rejeitada), palavras-chave (32 slots) e referencia ao
//    arquivo de ajustes (.fotoedit) de cada foto. Busca/filtro por
//    colecao, nota minima, flag e palavra-chave.
//  * NAO ha persistencia em disco aqui (o .fotoedit ja existe no modulo
//    impl-photo; a serializacao do catalogo e trabalho do merge — ver
//    INTEGRACAO.md) e NAO ha deteccao de rosto nem "assunto por IA":
//    a mascara de assunto continua sendo a heuristica do Lume.
//  * Caminhos em buffers fixos (128 bytes), sem alocacao. Limites:
//    256 entradas, 16 colecoes, 32 palavras-chave.
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp

namespace edcat {

enum class Flag : uint8_t { NONE = 0, PICK = 1, REJECT = 2 };

struct Entry {
    char path[128] = {0};
    char edit_file[128] = {0};  // .fotoedit correspondente ("" = sem ajustes)
    int32_t collection = 0;     // indice da colecao (0 = sem colecao)
    int32_t rating = 0;         // 0..5 estrelas
    Flag flag = Flag::NONE;
    uint32_t keywords = 0;      // bitmask de 32 palavras-chave
    bool edited = false;
};

struct Collection {
    char name[32] = {0};
};

struct Catalog {
    static constexpr int32_t MAX_ENTRIES = 256;
    static constexpr int32_t MAX_COLLECTIONS = 16;
    static constexpr int32_t MAX_KEYWORDS = 32;
    Entry entries[MAX_ENTRIES];
    int32_t count = 0;
    Collection collections[MAX_COLLECTIONS];
    int32_t collection_count = 0;
    char keywords[MAX_KEYWORDS][24] = {};

    static bool streq(const char* a, const char* b) {
        if (!a || !b) return false;
        while (*a && *b) {
            if (*a != *b) return false;
            ++a;
            ++b;
        }
        return *a == *b;
    }
    static void strcopy(char* dst, int32_t cap, const char* src) {
        if (!dst || cap <= 0) return;
        int32_t i = 0;
        if (src)
            while (src[i] && i + 1 < cap) {
                dst[i] = src[i];
                ++i;
            }
        dst[i] = '\0';
    }

    int32_t add_collection(const char* name) {
        if (!name || !name[0] || collection_count >= MAX_COLLECTIONS) return -1;
        for (int32_t i = 0; i < collection_count; ++i)
            if (streq(collections[i].name, name)) return i;
        strcopy(collections[collection_count].name, 32, name);
        return collection_count++;
    }
    int32_t keyword_id(const char* kw) {
        if (!kw || !kw[0]) return -1;
        for (int32_t i = 0; i < MAX_KEYWORDS; ++i) {
            if (keywords[i][0] == '\0') {
                strcopy(keywords[i], 24, kw);
                return i;
            }
            if (streq(keywords[i], kw)) return i;
        }
        return -1;
    }
    bool add(const char* path, int32_t collection) {
        if (!path || !path[0] || count >= MAX_ENTRIES) return false;
        if (collection < 0 || collection >= MAX_COLLECTIONS) collection = 0;
        Entry& e = entries[count];
        e = Entry{};
        strcopy(e.path, 128, path);
        e.collection = collection;
        ++count;
        return true;
    }
    Entry* find(const char* path) {
        if (!path) return nullptr;
        for (int32_t i = 0; i < count; ++i)
            if (streq(entries[i].path, path)) return &entries[i];
        return nullptr;
    }
    bool rate(const char* path, int32_t stars) {
        Entry* e = find(path);
        if (!e) return false;
        e->rating = stars < 0 ? 0 : (stars > 5 ? 5 : stars);
        return true;
    }
    bool set_flag(const char* path, Flag f) {
        Entry* e = find(path);
        if (!e) return false;
        e->flag = f;
        return true;
    }
    bool tag(const char* path, const char* kw) {
        Entry* e = find(path);
        int32_t id = keyword_id(kw);
        if (!e || id < 0) return false;
        e->keywords |= (1u << id);
        return true;
    }
    // Conta entradas que passam no filtro. min_rating < 0 = qualquer nota;
    // collection < 0 = qualquer colecao; flag_filter = Flag::NONE conta
    // todas as flags; keyword < 0 = qualquer palavra-chave.
    int32_t count_filtered(int32_t collection, int32_t min_rating, Flag flag_filter,
                           int32_t keyword, bool only_edited) const {
        int32_t n = 0;
        for (int32_t i = 0; i < count; ++i) {
            const Entry& e = entries[i];
            if (collection >= 0 && e.collection != collection) continue;
            if (min_rating >= 0 && e.rating < min_rating) continue;
            if (flag_filter != Flag::NONE && e.flag != flag_filter) continue;
            if (keyword >= 0 && !(e.keywords & (1u << keyword))) continue;
            if (only_edited && !e.edited) continue;
            ++n;
        }
        return n;
    }
};

}  // namespace edcat
