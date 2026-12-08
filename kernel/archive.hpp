#pragma once
#include "vfs.hpp"
#include "../arch/hash_accel.hpp"  // [FASE2-R2 dedup Nota 7] CRC-32/IEEE canonico

// GiraOS Elite 1.0 — reconhecimento universal de arquivos e descompactadores
// nativos: DEFLATE (RFC 1951), ZIP (diretorio central), GZIP (RFC 1952),
// TAR (USTAR/GNU/PAX), RAR4/RAR5 (cabecalhos + blocos armazenados com CRC).
namespace archive {

// ------------------------------------------------------------------ CRC32 / Adler32
// [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-07: tabelas preguicosas construidas sem sincronizacao
// (mesmo padrao da race do MP3, A-06): dois threads descomprimindo ao
// mesmo tempo escreviam table[]/lc/dc juntos. Spinlock atomico freestanding.
inline void archive_lock_acquire(uint32_t& lk) {
    while (__atomic_exchange_n(&lk, 1u, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lk, __ATOMIC_RELAXED)) { }
    }
}
inline void archive_lock_release(uint32_t& lk) { __atomic_store_n(&lk, 0u, __ATOMIC_RELEASE); }

// [FASE2-R2 dedup Nota 7] CRC-32/IEEE canonico em `arch/hash_accel.hpp`
// (`hashaccel::crc32_ieee_update`: tabelas constexpr, sem estado estatico
// mutavel — elimina a tabela preguicosa + spinlock A-07 que havia aqui).
// Mesma convencao de estado acumulado (0 no inicio) e mesmos valores bit
// a bit. (Os helpers archive_lock_* ficam: o Inflater os usa nas tabelas
// de Huffman, abaixo.)
inline uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n) {
    return hashaccel::crc32_ieee_update(crc, p, n);
}
inline uint32_t crc32(const void* p, size_t n) { return crc32_update(0, static_cast<const uint8_t*>(p), n); }

inline uint32_t adler32(const uint8_t* p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) { a = (a + p[i]) % 65521; b = (b + a) % 65521; }
    return (b << 16) | a;
}

inline uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t le32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }
inline uint64_t le64(const uint8_t* p) { return le32(p) | (static_cast<uint64_t>(le32(p + 4)) << 32); }

// ------------------------------------------------------------------ INFLATE
class Inflater {
public:
    // Descomprime um fluxo DEFLATE bruto. `limit` protege contra bombas de compressao.
    bool run(const uint8_t* in, size_t len, kbuf& out, size_t limit, size_t* consumed = nullptr) {
        in_ = in; len_ = len; pos_ = 0; bit_ = 0; bits_ = 0; out_ = &out; limit_ = limit; err_ = nullptr;
        int final_block;
        do {
            final_block = static_cast<int>(getbits(1));
            uint32_t type = getbits(2);
            if (err_) return false;
            bool ok = (type == 0) ? stored() : (type == 1) ? fixed() : (type == 2) ? dynamic() : fail("tipo de bloco invalido");
            if (!ok) return false;
        } while (!final_block);
        if (consumed) *consumed = pos_;
        return true;
    }
    const char* error() const { return err_ ? err_ : "ok"; }

private:
    struct Huff { uint16_t count[16]; uint16_t symbol[320]; };

    bool fail(const char* e) { if (!err_) err_ = e; return false; }

    uint32_t getbits(int need) {
        uint32_t val = bit_;
        while (bits_ < need) {
            if (pos_ >= len_) { fail("fluxo DEFLATE truncado"); return 0; }
            val |= static_cast<uint32_t>(in_[pos_++]) << bits_;
            bits_ += 8;
        }
        bit_ = val >> need;
        bits_ -= need;
        return val & ((1u << need) - 1);
    }

    bool emit(uint8_t b) {
        if (out_->size >= limit_) return fail("limite de saida excedido");
        if (out_->size + 1 >= out_->cap && !out_->reserve(out_->size + 1 + (out_->size >> 1) + 4096)) return fail("sem memoria");
        out_->data[out_->size++] = static_cast<char>(b);
        return true;
    }

    bool stored() {
        bit_ = 0; bits_ = 0;
        if (pos_ + 4 > len_) return fail("bloco stored truncado");
        uint32_t n = le16(in_ + pos_), nn = le16(in_ + pos_ + 2);
        pos_ += 4;
        if ((n ^ 0xFFFF) != nn) return fail("LEN/NLEN inconsistentes");
        if (pos_ + n > len_) return fail("bloco stored truncado");
        if (out_->size + n > limit_) return fail("limite de saida excedido");
        if (!out_->append(in_ + pos_, n)) return fail("sem memoria");
        pos_ += n;
        return true;
    }

    static bool construct(Huff& h, const uint8_t* lengths, int n) {
        for (int i = 0; i < 16; ++i) h.count[i] = 0;
        for (int s = 0; s < n; ++s) h.count[lengths[s]]++;
        if (h.count[0] == n) return true; // codigo vazio
        int left = 1;
        for (int len = 1; len < 16; ++len) { left <<= 1; left -= h.count[len]; if (left < 0) return false; }
        uint16_t offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s) if (lengths[s]) h.symbol[offs[lengths[s]]++] = static_cast<uint16_t>(s);
        return true;
    }

    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>(getbits(1));
            if (err_) return -1;
            int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        fail("codigo Huffman invalido");
        return -1;
    }

    bool codes(const Huff& lencode, const Huff& distcode) {
        static constexpr uint16_t LBASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static constexpr uint16_t LEXT[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static constexpr uint16_t DBASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static constexpr uint16_t DEXT[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 256) { if (!emit(static_cast<uint8_t>(sym))) return false; continue; }
            if (sym == 256) return true;
            sym -= 257;
            if (sym >= 29) return fail("comprimento invalido");
            uint32_t length = LBASE[sym] + getbits(LEXT[sym]);
            int ds = decode(distcode);
            if (ds < 0 || ds >= 30) return fail("distancia invalida");
            uint32_t dist = DBASE[ds] + getbits(DEXT[ds]);
            if (err_) return false;
            if (dist > out_->size) return fail("distancia antes do inicio");
            if (out_->size + length > limit_) return fail("limite de saida excedido");
            if (!out_->reserve(out_->size + length + 1)) return fail("sem memoria");
            size_t from = out_->size - dist;
            for (uint32_t i = 0; i < length; ++i) out_->data[out_->size++] = out_->data[from + i];
        }
    }

    bool fixed() {
        static Huff lc, dc;
        static uint32_t lk = 0;
        static bool built = false;
        archive_lock_acquire(lk);  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-07: idem crc32_update()
        if (!built) {
            uint8_t l[320];
            int s = 0;
            for (; s < 144; ++s) l[s] = 8;
            for (; s < 256; ++s) l[s] = 9;
            for (; s < 280; ++s) l[s] = 7;
            for (; s < 288; ++s) l[s] = 8;
            construct(lc, l, 288);
            for (s = 0; s < 30; ++s) l[s] = 5;
            construct(dc, l, 30);
            built = true;
        }
        archive_lock_release(lk);
        return codes(lc, dc);
    }

    bool dynamic() {
        static constexpr uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        uint32_t nlen = getbits(5) + 257, ndist = getbits(5) + 1, ncode = getbits(4) + 4;
        if (err_) return false;
        if (nlen > 286 || ndist > 30) return fail("contagens invalidas");
        uint8_t lengths[320] = {0};
        for (uint32_t i = 0; i < ncode; ++i) lengths[ORDER[i]] = static_cast<uint8_t>(getbits(3));
        Huff lencode, distcode;
        if (!construct(lencode, lengths, 19)) return fail("codigo de comprimentos invalido");
        uint32_t index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 16) { lengths[index++] = static_cast<uint8_t>(sym); continue; }
            uint8_t len = 0;
            uint32_t rep;
            if (sym == 16) { if (index == 0) return fail("repeticao sem anterior"); len = lengths[index - 1]; rep = 3 + getbits(2); }
            else if (sym == 17) rep = 3 + getbits(3);
            else rep = 11 + getbits(7);
            if (index + rep > nlen + ndist) return fail("repeticao excede");
            while (rep--) lengths[index++] = len;
        }
        if (lengths[256] == 0) return fail("sem simbolo de fim");
        if (!construct(lencode, lengths, static_cast<int>(nlen))) return fail("codigo literal invalido");
        if (!construct(distcode, lengths + nlen, static_cast<int>(ndist))) return fail("codigo de distancia invalido");
        return codes(lencode, distcode);
    }

    const uint8_t* in_ = nullptr;
    size_t len_ = 0, pos_ = 0;
    uint32_t bit_ = 0;
    int bits_ = 0;
    kbuf* out_ = nullptr;
    size_t limit_ = 0;
    const char* err_ = nullptr;
};

constexpr size_t MAX_OUTPUT = 64ULL << 20;

inline bool inflate(const uint8_t* in, size_t len, kbuf& out, const char** err = nullptr, size_t limit = MAX_OUTPUT) {
    Inflater f;
    bool ok = f.run(in, len, out, limit);
    if (err) *err = f.error();
    return ok;
}

inline bool zlib_decompress(const uint8_t* in, size_t len, kbuf& out, const char** err = nullptr) {
    if (len < 6 || (in[0] & 0x0F) != 8 || ((in[0] << 8) | in[1]) % 31 != 0) { if (err) *err = "cabecalho zlib invalido"; return false; }
    if (!inflate(in + 2, len - 6, out, err)) return false;
    uint32_t want = (static_cast<uint32_t>(in[len - 4]) << 24) | (in[len - 3] << 16) | (in[len - 2] << 8) | in[len - 1];
    if (adler32(reinterpret_cast<const uint8_t*>(out.data), out.size) != want) { if (err) *err = "Adler-32 invalido"; return false; }
    return true;
}

// ------------------------------------------------------------------ DEFLATE (compressao)
// Codificador DEFLATE com codigos de Huffman fixos (RFC 1951 3.2.6) e LZ77
// guloso com cadeias de hash (janela de 32 KiB, ate 32 candidatos). Usado
// pelos gravadores PNG. Nao e o menor arquivo possivel (sem Huffman dinamico),
// mas e valido para qualquer descompactador.
class Deflater {
public:
    bool run(const uint8_t* in, size_t n, kbuf& out) {
        out_ = &out; bits_ = 0; nbits_ = 0; ok_ = true;
        put(1, 1); put(1, 2);                                   // BFINAL = 1, BTYPE = 01 (fixo)
        int32_t* head = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * HSIZE));
        int32_t* prev = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * WIN));
        if (!head || !prev) { if (head) kfree(head); if (prev) kfree(prev); return false; }
        for (size_t i = 0; i < HSIZE; ++i) head[i] = -1;
        auto insert = [&](size_t p) {
            if (p + 2 >= n) return;
            uint32_t h = hash3(in + p);
            prev[p & (WIN - 1)] = head[h];
            head[h] = static_cast<int32_t>(p);
        };
        size_t i = 0;
        while (i < n && ok_) {
            size_t best = 0, dist = 0;
            if (i + 2 < n) {
                size_t maxl = n - i < 258 ? n - i : 258;
                int32_t cand = head[hash3(in + i)];
                for (int chain = 0; cand >= 0 && chain < 32; ++chain) {
                    size_t c = static_cast<size_t>(cand);
                    if (c >= i || i - c > WIN) break;
                    if (in[c + best] == in[i + best]) {
                        size_t l = 0;
                        while (l < maxl && in[c + l] == in[i + l]) ++l;
                        if (l > best) { best = l; dist = i - c; if (l == maxl) break; }
                    }
                    cand = prev[c & (WIN - 1)];
                }
            }
            if (best >= 3) {
                emit_length(best);
                emit_distance(dist);
                for (size_t k = 0; k < best; ++k) insert(i + k);
                i += best;
            } else {
                insert(i);
                emit_symbol(in[i]);
                ++i;
            }
        }
        emit_symbol(256);
        if (nbits_) out_->push(static_cast<char>(bits_ & 0xFF));
        kfree(head); kfree(prev);
        return ok_;
    }

private:
    static constexpr size_t HSIZE = 1u << 15, WIN = 32768;
    static uint32_t hash3(const uint8_t* p) { return ((static_cast<uint32_t>(p[0]) << 10) ^ (static_cast<uint32_t>(p[1]) << 5) ^ p[2]) & (HSIZE - 1); }
    void put(uint32_t v, int n) {
        bits_ |= static_cast<uint64_t>(v) << nbits_;
        nbits_ += n;
        while (nbits_ >= 8) { if (!out_->push(static_cast<char>(bits_ & 0xFF))) ok_ = false; bits_ >>= 8; nbits_ -= 8; }
    }
    void put_rev(uint32_t code, int n) {                      // codigos de Huffman vao do bit mais alto
        uint32_t r = 0;
        for (int k = 0; k < n; ++k) r |= ((code >> k) & 1u) << (n - 1 - k);
        put(r, n);
    }
    void emit_symbol(uint32_t s) {
        if (s < 144) put_rev(0x30 + s, 8);
        else if (s < 256) put_rev(0x190 + (s - 144), 9);
        else if (s < 280) put_rev(s - 256, 7);
        else put_rev(0xC0 + (s - 280), 8);
    }
    void emit_length(size_t len) {
        static constexpr uint16_t BASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr uint8_t EXT[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        int c = 28;
        while (c > 0 && BASE[c] > len) --c;
        emit_symbol(257 + static_cast<uint32_t>(c));
        if (EXT[c]) put(static_cast<uint32_t>(len - BASE[c]), EXT[c]);
    }
    void emit_distance(size_t d) {
        static constexpr uint16_t BASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static constexpr uint8_t EXT[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        int c = 29;
        while (c > 0 && BASE[c] > d) --c;
        put_rev(static_cast<uint32_t>(c), 5);
        if (EXT[c]) put(static_cast<uint32_t>(d - BASE[c]), EXT[c]);
    }
    kbuf*    out_ = nullptr;
    uint64_t bits_ = 0;
    int      nbits_ = 0;
    bool     ok_ = true;
};

// zlib (RFC 1950): cabecalho 78 9C, DEFLATE e Adler-32.
inline bool zlib_compress(const uint8_t* in, size_t n, kbuf& out) {
    out.clear();
    out.push(static_cast<char>(0x78));
    out.push(static_cast<char>(0x9C));
    Deflater d;
    if (!d.run(in, n, out)) return false;
    uint32_t a = adler32(in, n);
    for (int k = 3; k >= 0; --k) out.push(static_cast<char>((a >> (k * 8)) & 0xFF));
    return true;
}

// GZIP (RFC 1952) com verificacao de CRC32 e ISIZE.
inline bool gunzip(const uint8_t* in, size_t len, kbuf& out, const char** err = nullptr, char* orig_name = nullptr, size_t name_cap = 0) {
    auto e = [&](const char* m) { if (err) *err = m; return false; };
    if (len < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8) return e("cabecalho gzip invalido");
    uint8_t flg = in[3];
    size_t p = 10;
    if (flg & 4) { if (p + 2 > len) return e("FEXTRA truncado"); p += 2 + le16(in + p); }
    if (flg & 8) {
        size_t s = p;
        while (p < len && in[p]) ++p;
        if (orig_name && name_cap) { size_t n = kstd::min_u64(p - s, name_cap - 1); memcpy(orig_name, in + s, n); orig_name[n] = 0; }
        ++p;
    }
    if (flg & 16) { while (p < len && in[p]) ++p; ++p; }
    if (flg & 2) p += 2;
    if (p + 8 > len) return e("gzip truncado");
    Inflater f;
    size_t used = 0;
    if (!f.run(in + p, len - p - 8, out, MAX_OUTPUT, &used)) { if (err) *err = f.error(); return false; }
    uint32_t crc = le32(in + len - 8), isize = le32(in + len - 4);
    if (crc32(out.data, out.size) != crc) return e("CRC32 do gzip invalido");
    if (static_cast<uint32_t>(out.size) != isize) return e("ISIZE do gzip invalido");
    return true;
}

// ------------------------------------------------------------------ deteccao de tipo
enum class Kind : uint8_t {
    UNKNOWN, TEXT, MARKDOWN, JSON, CSV, WAV, MP3, FLAC, OGG, ZIP, TAR, GZIP, TARGZ, RAR, PE, ELF, MACHO, APK, DEX,
    DISK_IMAGE, VIDEO, GAPP, SRC_PY, SRC_JS, SRC_C, SRC_CPP, SRC_H, SRC_JAVA, SRC_KOTLIN, SRC_SWIFT, SRC_SHELL, MANIFEST, BINARY,
    AAC, M4A
};

struct TypeInfo { Kind kind; const char* label; const char* category; };

inline bool ends_with_ci(const char* s, const char* suf) {
    size_t a = kstd::strlen(s), b = kstd::strlen(suf);
    if (b > a) return false;
    for (size_t i = 0; i < b; ++i) if (kstd::to_lower(s[a - b + i]) != kstd::to_lower(suf[i])) return false;
    return true;
}

inline bool looks_text(const uint8_t* d, size_t n) {
    size_t check = kstd::min_u64(n, 4096), bad = 0;
    for (size_t i = 0; i < check; ++i) {
        uint8_t c = d[i];
        if (c == 0) return false;
        if (c < 0x09 || (c > 0x0D && c < 0x20)) ++bad;
    }
    return bad * 50 <= check;
}

inline TypeInfo detect(const char* name, const uint8_t* d, size_t n) {
    auto magic = [&](size_t off, const char* m, size_t len) { return n >= off + len && memcmp(d + off, m, len) == 0; };
    // 1) Assinaturas (magic bytes) tem prioridade sobre a extensao.
    if (magic(0, "PK\x03\x04", 4) || magic(0, "PK\x05\x06", 4)) {
        if (ends_with_ci(name, ".apk")) return {Kind::APK, "Pacote Android (APK)", "aplicativo"};
        if (ends_with_ci(name, ".gapp")) return {Kind::GAPP, "Aplicativo GiraOS (.gapp)", "aplicativo"};
        return {Kind::ZIP, "Arquivo ZIP", "compactado"};
    }
    if (magic(0, "GAPP", 4)) return {Kind::GAPP, "Aplicativo GiraOS (.gapp)", "aplicativo"};
    if (magic(0, "RIFF", 4) && magic(8, "WAVE", 4)) return {Kind::WAV, "Áudio WAV/PCM", "audio"};
    if (magic(0, "fLaC", 4)) return {Kind::FLAC, "Áudio FLAC", "audio"};
    if (magic(0, "OggS", 4)) return {Kind::OGG, "Áudio Ogg Vorbis", "audio"};
    // AAC em ADTS: sincronismo 0xFFF com camada 00 (o MP3 usa camada != 00) e cabecalho coerente
    auto adts_at = [&](size_t p) {
        if (p > n || n - p < 7 || d[p] != 0xFF || (d[p + 1] & 0xF6) != 0xF0) return static_cast<size_t>(0);
        size_t fl = (static_cast<size_t>(d[p + 3] & 3) << 11) | (static_cast<size_t>(d[p + 4]) << 3) | (d[p + 5] >> 5);
        return ((d[p + 2] >> 2) & 0xF) < 13 && fl >= 7 ? fl : static_cast<size_t>(0);
    };
    if (magic(0, "ID3", 3)) {
        size_t tag = n >= 10 ? 10 + ((static_cast<size_t>(d[6] & 0x7F) << 21) | (static_cast<size_t>(d[7] & 0x7F) << 14) | (static_cast<size_t>(d[8] & 0x7F) << 7) | (d[9] & 0x7F)) + ((d[5] & 0x10) ? 10 : 0) : n;
        if (adts_at(tag) || ends_with_ci(name, ".aac")) return {Kind::AAC, "Áudio AAC", "audio"};
        return {Kind::MP3, "Áudio MP3", "audio"};
    }
    if (size_t fl = adts_at(0); fl && (ends_with_ci(name, ".aac") || ends_with_ci(name, ".adts") || fl == n || adts_at(fl))) return {Kind::AAC, "Áudio AAC", "audio"};
    if (n >= 2 && d[0] == 0xFF && (d[1] & 0xE0) == 0xE0 && ends_with_ci(name, ".mp3")) return {Kind::MP3, "Áudio MP3", "audio"};
    if (magic(0, "Rar!\x1a\x07", 6)) return {Kind::RAR, "Arquivo RAR", "compactado"};
    if (magic(0, "GVQ1", 4)) return {Kind::VIDEO, "Vídeo GVQ (GiraOS)", "video"};
    if (magic(4, "ftyp", 4)) {
        if (ends_with_ci(name, ".mov") || magic(8, "qt  ", 4)) return {Kind::VIDEO, "Vídeo QuickTime (MOV)", "video"};
        if (ends_with_ci(name, ".m4a") || ends_with_ci(name, ".m4b") || magic(8, "M4A ", 4) || magic(8, "M4B ", 4)) return {Kind::M4A, "Áudio MP4 (M4A)", "audio"};
        return {Kind::VIDEO, "Vídeo MP4", "video"};
    }
    if (n >= 2 && d[0] == 0x1F && d[1] == 0x8B) {
        if (ends_with_ci(name, ".tar.gz") || ends_with_ci(name, ".tgz")) return {Kind::TARGZ, "TAR compactado (tar.gz)", "compactado"};
        return {Kind::GZIP, "Arquivo GZIP", "compactado"};
    }
    if (magic(0, "\x7f" "ELF", 4)) return {Kind::ELF, "Executável Linux (ELF)", "executavel"};
    if (magic(0, "MZ", 2) && n >= 0x40) {
        uint64_t pe = le32(d + 0x3C);                               // 64 bits: pe + 4 nao da a volta
        if (pe + 4 <= n && memcmp(d + pe, "PE\0\0", 4) == 0) return {Kind::PE, "Executável Windows (PE)", "executavel"};
    }
    if (n >= 4 && (le32(d) == 0xFEEDFACF || le32(d) == 0xFEEDFACE || le32(d) == 0xBEBAFECA)) return {Kind::MACHO, "Executável macOS (Mach-O)", "executavel"};
    if (magic(0, "dex\n", 4)) return {Kind::DEX, "Bytecode Android (DEX)", "aplicativo"};
    if (magic(257, "ustar", 5)) return {Kind::TAR, "Arquivo TAR", "compactado"};
    if (n >= 512 && d[510] == 0x55 && d[511] == 0xAA && (magic(54, "FAT", 3) || magic(82, "FAT32", 5))) return {Kind::DISK_IMAGE, "Imagem de disco FAT", "disco"};
    // 2) Extensao.
    struct Ext { const char* ext; Kind k; const char* label; const char* cat; };
    static constexpr Ext EXTS[] = {
        {".md", Kind::MARKDOWN, "Documento Markdown", "documento"}, {".json", Kind::JSON, "Dados JSON", "documento"},
        {".txt", Kind::TEXT, "Texto simples", "documento"}, {".csv", Kind::CSV, "Planilha CSV", "documento"},
        {".py", Kind::SRC_PY, "Código Python", "codigo"}, {".js", Kind::SRC_JS, "Código JavaScript", "codigo"},
        {".c", Kind::SRC_C, "Código C", "codigo"}, {".cpp", Kind::SRC_CPP, "Código C++", "codigo"},
        {".cc", Kind::SRC_CPP, "Código C++", "codigo"}, {".h", Kind::SRC_H, "Cabeçalho C/C++", "codigo"},
        {".hpp", Kind::SRC_H, "Cabeçalho C++", "codigo"}, {".java", Kind::SRC_JAVA, "Código Java", "codigo"},
        {".kt", Kind::SRC_KOTLIN, "Código Kotlin", "codigo"}, {".swift", Kind::SRC_SWIFT, "Código Swift", "codigo"},
        {".sh", Kind::SRC_SHELL, "Script shell", "codigo"}, {".tar", Kind::TAR, "Arquivo TAR", "compactado"},
        {".img", Kind::DISK_IMAGE, "Imagem de disco", "disco"}, {".wav", Kind::WAV, "Áudio WAV", "audio"},
        {".mp3", Kind::MP3, "Áudio MP3", "audio"}, {".flac", Kind::FLAC, "Áudio FLAC", "audio"}, {".ogg", Kind::OGG, "Áudio Ogg", "audio"},
        {".aac", Kind::AAC, "Áudio AAC", "audio"}, {".m4a", Kind::M4A, "Áudio MP4 (M4A)", "audio"},
    };
    for (const auto& e : EXTS) if (ends_with_ci(name, e.ext)) return {e.k, e.label, e.cat};
    if (kstd::streq(name, "Makefile") || kstd::streq(name, "CMakeLists.txt") || kstd::streq(name, "package.json") ||
        kstd::streq(name, "requirements.txt")) return {Kind::MANIFEST, "Manifesto de build", "codigo"};
    if (n == 0 || looks_text(d, n)) return {Kind::TEXT, "Texto", "documento"};
    return {Kind::BINARY, "Binário", "binario"};
}

// ------------------------------------------------------------------ catalogo de entradas
struct Entry {
    char     name[256];
    uint64_t size;        // tamanho descompactado
    uint64_t packed;
    uint64_t data_off;    // inicio dos dados no arquivo
    uint32_t crc;
    uint16_t method;      // ZIP: 0/8; RAR: 0 = armazenado; TAR: 0
    bool     is_dir;
    bool     supported;   // false: metodo nao suportado (ex.: RAR comprimido)
};

struct Listing {
    kvec<Entry> entries;
    Kind        kind = Kind::UNKNOWN;
    const char* error = nullptr;
    void release() { entries.release(); }
};

inline void normalize_name(char* s) {
    for (char* p = s; *p; ++p) if (*p == '\\') *p = '/';
}

// ZIP: le o diretorio central (EOCD encontrado do fim para o inicio).
inline bool list_zip(const uint8_t* d, size_t n, Listing& L) {
    L.kind = Kind::ZIP;
    if (n < 22) { L.error = "ZIP pequeno demais"; return false; }
    size_t eocd = n;
    size_t stop = n > 22 + 65535 ? n - 22 - 65535 : 0;
    for (size_t i = n - 22 + 1; i-- > stop;) if (le32(d + i) == 0x06054b50) { eocd = i; break; }
    if (eocd == n) { L.error = "fim do diretorio central nao encontrado"; return false; }
    uint32_t count = le16(d + eocd + 10);
    uint32_t cd_off = le32(d + eocd + 16);
    size_t p = cd_off;
    for (uint32_t i = 0; i < count; ++i) {
        if (p + 46 > n || le32(d + p) != 0x02014b50) { L.error = "diretorio central corrompido"; return false; }
        Entry e{};
        uint16_t flags = le16(d + p + 8);
        e.method = le16(d + p + 10);
        e.crc = le32(d + p + 16);
        e.packed = le32(d + p + 20);
        e.size = le32(d + p + 24);
        uint16_t nlen = le16(d + p + 28), xlen = le16(d + p + 30), clen = le16(d + p + 32);
        uint32_t local = le32(d + p + 42);
        if (p + 46 + nlen > n) { L.error = "nome truncado"; return false; }
        size_t take = kstd::min_u64(nlen, sizeof(e.name) - 1);
        memcpy(e.name, d + p + 46, take);
        e.name[take] = 0;
        normalize_name(e.name);
        size_t nl = kstd::strlen(e.name);
        e.is_dir = nl > 0 && e.name[nl - 1] == '/';
        if (e.is_dir) e.name[nl - 1] = 0;
        // em 64 bits: com 'local' perto de 4 GiB a soma em 32 bits dava a volta e passava no teste
        bool local_ok = false;
        if (static_cast<uint64_t>(local) + 30 <= n && le32(d + local) == 0x04034b50) {
            e.data_off = static_cast<uint64_t>(local) + 30 + le16(d + local + 26) + le16(d + local + 28);
            local_ok = e.data_off <= n && e.packed <= n - e.data_off;
        }
        e.supported = local_ok && !(flags & 1) && (e.method == 0 || e.method == 8);
        L.entries.push(e);
        p += 46 + nlen + xlen + clen;
    }
    return true;
}

inline uint64_t tar_octal(const uint8_t* p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n && p[i]; ++i) {
        if (p[i] == ' ') continue;
        if (p[i] < '0' || p[i] > '7') break;
        v = v * 8 + (p[i] - '0');
    }
    return v;
}

inline bool list_tar(const uint8_t* d, size_t n, Listing& L) {
    L.kind = Kind::TAR;
    char longname[256] = {0};
    for (size_t p = 0; p + 512 <= n;) {
        const uint8_t* h = d + p;
        bool zero = true;
        for (int i = 0; i < 512 && zero; ++i) if (h[i]) zero = false;
        if (zero) break;
        uint64_t chk = tar_octal(h + 148, 8), sum = 0;
        for (int i = 0; i < 512; ++i) sum += (i >= 148 && i < 156) ? 32 : h[i];
        if (chk != sum) { L.error = "checksum TAR invalido"; return false; }
        uint64_t size = tar_octal(h + 124, 12);
        char type = static_cast<char>(h[156]);
        size_t data = p + 512;
        size_t next = data + ((size + 511) & ~511ULL);
        if (type == 'L') { // GNU nome longo
            size_t k = kstd::min_u64(size, sizeof(longname) - 1);
            if (data + k <= n) { memcpy(longname, d + data, k); longname[k] = 0; }
            p = next;
            continue;
        }
        if (type == 'x' || type == 'g') { // PAX: procura "path="
            for (size_t i = data; i + 5 < data + size && i + 5 < n; ++i) {
                if (memcmp(d + i, "path=", 5) == 0) {
                    size_t k = 0;
                    while (i + 5 + k < n && d[i + 5 + k] != '\n' && k < sizeof(longname) - 1) { longname[k] = static_cast<char>(d[i + 5 + k]); ++k; }
                    longname[k] = 0;
                    break;
                }
            }
            p = next;
            continue;
        }
        Entry e{};
        if (longname[0]) { kstd::strcpy_safe(e.name, longname, sizeof(e.name)); longname[0] = 0; }
        else {
            char nm[101], prefix[156];
            memcpy(nm, h, 100); nm[100] = 0;
            memcpy(prefix, h + 345, 155); prefix[155] = 0;
            if (memcmp(h + 257, "ustar", 5) == 0 && prefix[0]) { kstd::strcpy_safe(e.name, prefix, sizeof(e.name)); kstd::strcat_safe(e.name, "/", sizeof(e.name)); }
            kstd::strcat_safe(e.name, nm, sizeof(e.name));
        }
        size_t nl = kstd::strlen(e.name);
        while (nl && e.name[nl - 1] == '/') e.name[--nl] = 0;
        e.is_dir = (type == '5');
        e.size = e.packed = e.is_dir ? 0 : size;
        e.data_off = data;
        e.supported = (type == '0' || type == '\0' || type == '5' || type == '7') && data + e.size <= n;
        if (type == '0' || type == '\0' || type == '5' || type == '7') L.entries.push(e);
        p = next;
    }
    return true;
}

// RAR5: inteiros de tamanho variavel (vint).
inline bool rar_vint(const uint8_t* d, size_t n, size_t& p, uint64_t& v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (p >= n) return false;
        uint8_t b = d[p++];
        v |= static_cast<uint64_t>(b & 0x7F) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

inline bool list_rar5(const uint8_t* d, size_t n, Listing& L) {
    size_t p = 8;
    while (p + 7 <= n) {
        uint32_t crc = le32(d + p);
        size_t hs = p + 4;
        uint64_t hsize;
        if (!rar_vint(d, n, hs, hsize) || hsize > n - hs) { L.error = "cabecalho RAR5 truncado"; return false; }   // sem somar: hsize vem de 64 bits
        if (crc32(d + p + 4, (hs - (p + 4)) + hsize) != crc) { L.error = "CRC de cabecalho RAR5 invalido"; return false; }
        size_t q = hs, hend = hs + hsize;
        uint64_t type = 0, hflags = 0, extra = 0, dsize = 0;
        if (!rar_vint(d, hend, q, type) || !rar_vint(d, hend, q, hflags) ||
            ((hflags & 1) && !rar_vint(d, hend, q, extra)) ||
            ((hflags & 2) && !rar_vint(d, hend, q, dsize))) {
            L.error = "cabecalho RAR5 truncado";
            return false;
        }
        if (type == 2) {
            uint64_t fflags = 0, usize = 0, attr = 0, comp = 0, host = 0, nlen = 0;
            if (!rar_vint(d, hend, q, fflags) || !rar_vint(d, hend, q, usize) || !rar_vint(d, hend, q, attr)) {
                L.error = "cabecalho RAR5 truncado";
                return false;
            }
            if (fflags & 2) {
                if (q + 4 > hend) { L.error = "cabecalho RAR5 truncado"; return false; }
                q += 4;
            }
            uint32_t fcrc = 0;
            if (fflags & 4) {
                if (q + 4 > hend) { L.error = "cabecalho RAR5 truncado"; return false; }
                fcrc = le32(d + q);
                q += 4;
            }
            if (!rar_vint(d, hend, q, comp) || !rar_vint(d, hend, q, host) || !rar_vint(d, hend, q, nlen) || nlen > hend - q) {
                L.error = "cabecalho RAR5 truncado";
                return false;
            }
            Entry e{};
            size_t take = kstd::min_u64(nlen, sizeof(e.name) - 1);
            memcpy(e.name, d + q, take);
            e.name[take] = 0;
            normalize_name(e.name);
            e.is_dir = fflags & 1;
            e.size = e.is_dir ? 0 : usize;
            e.packed = dsize;
            e.crc = fcrc;
            e.method = static_cast<uint16_t>((comp >> 7) & 7);
            e.data_off = hend;
            e.supported = e.is_dir || (e.method == 0 && !(comp & 0x40) && e.size == e.packed && dsize <= n - hend);
            L.entries.push(e);
        } else if (type == 5) {
            return true;
        } else if (type == 4) {
            L.error = "RAR5 criptografado (nao suportado)";
            return false;
        }
        if (dsize > n - hend) break;                                       // dados alem do fim: para (sem voltar o cursor)
        p = hend + dsize;
    }
    return true;
}

inline bool list_rar4(const uint8_t* d, size_t n, Listing& L) {
    size_t p = 7;
    while (p + 7 <= n) {
        uint16_t crc = le16(d + p);
        uint8_t type = d[p + 2];
        uint16_t flags = le16(d + p + 3), hsize = le16(d + p + 5);
        if (hsize < 7 || p + hsize > n) { L.error = "cabecalho RAR4 truncado"; return false; }
        if ((crc32(d + p + 2, hsize - 2) & 0xFFFF) != crc) { L.error = "CRC de cabecalho RAR4 invalido"; return false; }
        uint64_t add = 0;
        if ((flags & 0x8000) && hsize >= 11) add = le32(d + p + 7);
        if (type == 0x74 && hsize >= 32) {
            const uint8_t* h = d + p;
            Entry e{};
            e.packed = le32(h + 7);
            e.size = le32(h + 11);
            e.crc = le32(h + 16);
            uint8_t method = h[25];
            uint16_t nsize = le16(h + 26);
            size_t take = kstd::min_u64(nsize, sizeof(e.name) - 1);
            if (32 + take <= hsize) memcpy(e.name, h + 32, take);
            e.name[take] = 0;
            normalize_name(e.name);
            e.is_dir = (flags & 0xE0) == 0xE0;
            e.method = method == 0x30 ? 0 : method;
            e.data_off = p + hsize;
            if (e.is_dir) e.size = 0;
            e.supported = e.is_dir || (method == 0x30 && !(flags & 0x04) && e.size == e.packed && e.data_off <= n && e.packed <= n - e.data_off);
            L.entries.push(e);
        } else if (type == 0x7B) {
            return true;
        }
        p += hsize + add;
    }
    return true;
}

inline bool list_rar(const uint8_t* d, size_t n, Listing& L) {
    L.kind = Kind::RAR;
    if (n >= 8 && memcmp(d, "Rar!\x1a\x07\x01\x00", 8) == 0) return list_rar5(d, n, L);
    if (n >= 7 && memcmp(d, "Rar!\x1a\x07\x00", 7) == 0) return list_rar4(d, n, L);
    L.error = "assinatura RAR desconhecida";
    return false;
}

// Extrai uma entrada para um buffer (com verificacao de CRC quando disponivel).
inline bool extract_entry(const uint8_t* d, size_t n, Kind kind, const Entry& e, kbuf& out, const char** err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (e.is_dir) return true;
    if (!e.supported) return fail(kind == Kind::RAR ? "metodo RAR comprimido nao suportado (somente blocos armazenados)" : "metodo nao suportado");
    if (e.data_off > n || e.packed > n - e.data_off) return fail("dados truncados");
    if (kind == Kind::ZIP || kind == Kind::APK || kind == Kind::GAPP) {
        if (e.method == 0) { if (!out.append(d + e.data_off, e.packed)) return fail("sem memoria"); }
        else {
            const char* ie = nullptr;
            if (!inflate(d + e.data_off, e.packed, out, &ie, kstd::min_u64(MAX_OUTPUT, e.size + 1))) return fail(ie);
        }
        if (out.size != e.size) return fail("tamanho descompactado divergente");
        if (crc32(out.data, out.size) != e.crc) return fail("CRC32 invalido");
        return true;
    }
    if (e.size > n - e.data_off) return fail("tamanho fora dos limites");
    if (!out.append(d + e.data_off, e.size)) return fail("sem memoria");
    if (kind == Kind::RAR && crc32(out.data, out.size) != e.crc) return fail("CRC32 invalido");
    return true;
}

// Lista qualquer formato suportado (tar.gz e descompactado em `scratch`).
inline bool list_any(const char* name, const uint8_t* d, size_t n, Listing& L, kbuf& scratch, const uint8_t*& base, size_t& base_len) {
    base = d; base_len = n;
    TypeInfo t = detect(name, d, n);
    switch (t.kind) {
        case Kind::ZIP: case Kind::APK: case Kind::GAPP: { bool ok = list_zip(d, n, L); L.kind = t.kind; return ok; }
        case Kind::TAR: return list_tar(d, n, L);
        case Kind::RAR: return list_rar(d, n, L);
        case Kind::TARGZ: case Kind::GZIP: {
            const char* err = nullptr;
            char orig[128] = {0};
            if (!gunzip(d, n, scratch, &err, orig, sizeof(orig))) { L.error = err; return false; }
            base = reinterpret_cast<const uint8_t*>(scratch.data);
            base_len = scratch.size;
            if (base_len >= 262 && memcmp(base + 257, "ustar", 5) == 0) return list_tar(base, base_len, L);
            L.kind = Kind::GZIP;
            Entry e{};
            if (orig[0]) kstd::strcpy_safe(e.name, orig, sizeof(e.name));
            else {
                kstd::strcpy_safe(e.name, name, sizeof(e.name));
                size_t l = kstd::strlen(e.name);
                if (l > 3 && ends_with_ci(e.name, ".gz")) e.name[l - 3] = 0;
            }
            normalize_name(e.name);
            e.size = e.packed = base_len;
            e.supported = true;
            L.entries.push(e);
            return true;
        }
        default: L.error = "formato nao e um arquivo compactado"; return false;
    }
}

struct ExtractResult { uint32_t files = 0, dirs = 0, failed = 0; uint64_t bytes = 0; const char* last_error = nullptr; };

// Verifica que o caminho da entrada e estritamente relativo e sem ".." ou barras iniciais (anti Zip-Slip).
inline bool is_safe_archive_path(const char* p) {
    if (!p || !*p || p[0] == '/' || p[0] == '\\') return false;
    const char* s = p;
    while (*s) {
        const char* e = s;
        while (*e && *e != '/') ++e;
        size_t len = static_cast<size_t>(e - s);
        if (len == 0 || len >= 64) return false;
        char seg[64];
        memcpy(seg, s, len);
        seg[len] = 0;
        if (!OmniFS::valid_name(seg)) return false;
        s = *e ? e + 1 : e;
    }
    return true;
}

// Normaliza segmentos "." (ex.: "./arq.txt" -> "arq.txt", "./" -> ""), rejeitando caminhos absolutos, "\\" e "..".
// Retorna true se seguro; is_root_self=true quando o caminho resolve para o proprio diretorio destino ("./").
inline bool normalize_archive_relpath(const char* raw, char* out, size_t cap, bool& is_root_self) {
    is_root_self = false;
    if (!raw || !*raw || raw[0] == '/' || raw[0] == '\\') return false;
    size_t o = 0;
    const char* s = raw;
    bool saw_dot = false;
    while (*s) {
        while (*s == '/') ++s;
        if (!*s) break;
        const char* e = s;
        while (*e && *e != '/') {
            if (*e == '\\' || static_cast<uint8_t>(*e) < 0x20) return false;
            ++e;
        }
        size_t len = static_cast<size_t>(e - s);
        if (len == 1 && s[0] == '.') { saw_dot = true; s = *e ? e + 1 : e; continue; }
        if (len == 2 && s[0] == '.' && s[1] == '.') return false;
        if (len == 0 || len >= 64) return false;
        char seg[64];
        memcpy(seg, s, len);
        seg[len] = 0;
        if (!OmniFS::valid_name(seg)) return false;
        if (o > 0) {
            if (o + 1 >= cap) return false;
            out[o++] = '/';
        }
        if (o + len >= cap) return false;
        memcpy(out + o, seg, len);
        o += len;
        s = *e ? e + 1 : e;
    }
    out[o] = 0;
    if (o == 0) {
        if (saw_dot) { is_root_self = true; return true; }
        return false;
    }
    return is_safe_archive_path(out);
}

constexpr uint32_t MAX_EXTRACT_ENTRIES = 4096;
constexpr uint64_t MAX_EXTRACT_TOTAL_BYTES = 64ULL << 20;

// Extrai tudo para `dest` no OmniFS, recriando a hierarquia sem permitir escapes.
inline ExtractResult extract_all(OmniFS& fs, int dest, const char* name, const uint8_t* d, size_t n) {
    ExtractResult r;
    Listing L;
    kbuf scratch;
    const uint8_t* base;
    size_t blen;
    if (!list_any(name, d, n, L, scratch, base, blen)) { r.last_error = L.error; ++r.failed; L.release(); scratch.release(); return r; }
    kbuf out;
    for (size_t i = 0; i < L.entries.size; ++i) {
        if (i >= MAX_EXTRACT_ENTRIES || r.files + r.dirs >= MAX_EXTRACT_ENTRIES) {
            ++r.failed;
            r.last_error = "limite de entradas na extracao excedido";
            break;
        }
        const Entry& e = L.entries[i];
        char dir[256], leaf[64];
        bool is_root_self = false;
        if (!normalize_archive_relpath(e.name, dir, sizeof(dir), is_root_self)) {
            ++r.failed;
            r.last_error = "caminho invalido/traversal bloqueado";
            continue;
        }
        if (is_root_self) {
            // Entrada "./" refere-se ao proprio diretorio destino: no-op valido.
            continue;
        }
        char* slash = nullptr;
        for (char* p = dir; *p; ++p) if (*p == '/') slash = p;
        int parent = dest;
        if (slash) { *slash = 0; kstd::strcpy_safe(leaf, slash + 1, sizeof(leaf)); parent = fs.mkdirs_rel(dest, dir); }
        else kstd::strcpy_safe(leaf, dir, sizeof(leaf));
        if (parent < 0 || !OmniFS::valid_name(leaf)) { ++r.failed; r.last_error = "nome invalido"; continue; }
        if (e.is_dir) {
            int existing = fs.find_child(parent, leaf);
            if (existing < 0) {
                if (fs.create(parent, leaf, true) < 0) { ++r.failed; r.last_error = "falha ao criar pasta no OmniFS"; continue; }
            } else if (!fs.node(existing).is_dir) {
                ++r.failed; r.last_error = "conflito entre arquivo e pasta"; continue;
            }
            ++r.dirs;
            continue;
        }
        if (e.size > MAX_EXTRACT_TOTAL_BYTES || r.bytes > MAX_EXTRACT_TOTAL_BYTES - e.size) {
            ++r.failed;
            r.last_error = "limite total de extracao excedido";
            break;
        }
        out.clear();
        const char* err = nullptr;
        if (L.kind == Kind::GZIP) {
            if (blen > MAX_EXTRACT_TOTAL_BYTES || r.bytes > MAX_EXTRACT_TOTAL_BYTES - blen) {
                ++r.failed; r.last_error = "limite total de extracao excedido"; break;
            }
            if (!out.append(base, blen)) { ++r.failed; r.last_error = "sem memoria"; continue; }
        } else if (!extract_entry(base, blen, L.kind, e, out, &err)) {
            ++r.failed; r.last_error = err; continue;
        }
        if (out.size > MAX_EXTRACT_TOTAL_BYTES || r.bytes > MAX_EXTRACT_TOTAL_BYTES - out.size) {
            ++r.failed;
            r.last_error = "limite total de extracao excedido";
            break;
        }
        int f = fs.find_child(parent, leaf);
        if (f < 0) {
            f = fs.create_bin(parent, leaf, false, out.data ? out.data : "", out.size);
            if (f < 0) { ++r.failed; r.last_error = "falha ao gravar no OmniFS"; continue; }
        } else if (fs.write_bin(f, out.data ? out.data : "", out.size, false) != FsError::OK) {
            ++r.failed; r.last_error = "falha ao gravar no OmniFS"; continue;
        }
        ++r.files;
        r.bytes += out.size;
    }
    out.release();
    L.release();
    scratch.release();
    return r;
}
} // namespace archive

