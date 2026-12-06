#pragma once
// GiraOS Elite v1.11: historico da area de transferencia (Win+V, como no Windows 11 e One UI).
// Observa a area de transferencia global a cada quadro (hash FNV-1a + tamanho), guarda os
// ultimos MAX textos distintos (o repetido sobe para o topo), permite fixar itens, que nao
// saem quando a lista enche, e recoloca um item na area de transferencia.
//
// v1.12: os itens fixados sobrevivem ao reinicio (como no Windows 11): vao para
// /disco/uso/area_transferencia.dat no formato "GCLIP1\n" + repeticoes de "<bytes>\n<texto>\n".
// Itens nao fixados ficam so na RAM (privacidade: senhas copiadas nao vao para o disco).
#include "app_base.hpp"

class ClipHistory {
public:
    static constexpr int MAX = 12;
    static constexpr size_t MAX_BYTES = 8192;   // textos maiores sao truncados no historico

    static uint64_t hash(const char* d, size_t n) {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) { h ^= static_cast<uint8_t>(d[i]); h *= 1099511628211ull; }
        return h ^ n;
    }
    // Chamado a cada quadro. true se a lista mudou.
    bool observe(const kbuf& cb) {
        if (!cb.size) return false;
        uint64_t h = hash(cb.data, cb.size);
        if (h == last_) return false;
        last_ = h;
        push(cb.data, cb.size, h);
        return true;
    }
    int  count() const { return n_; }
    const char* text(int i) const { return (i >= 0 && i < n_ && it_[i].t.data) ? it_[i].t.data : ""; }
    size_t size(int i) const { return (i >= 0 && i < n_) ? it_[i].t.size : 0; }
    bool pinned(int i) const { return i >= 0 && i < n_ && it_[i].pin; }
    void toggle_pin(int i) { if (i >= 0 && i < n_) { it_[i].pin = !it_[i].pin; dirty = true; } }
    // Recoloca o item i na area de transferencia (e no topo do historico).
    void paste_to(int i, kbuf& cb) {
        if (i < 0 || i >= n_) return;
        cb.clear(); cb.append(it_[i].t.data, it_[i].t.size);
        last_ = hash(cb.data, cb.size);
        push(cb.data, cb.size, last_);
    }
    void remove(int i) {
        if (i < 0 || i >= n_) return;
        if (it_[i].pin) dirty = true;
        it_[i].t.release();
        for (int k = i; k < n_ - 1; ++k) it_[k] = it_[k + 1];
        it_[n_ - 1] = Item{};
        --n_;
    }
    // Limpa tudo, menos os fixados.
    void clear_unpinned() { for (int i = n_ - 1; i >= 0; --i) if (!it_[i].pin) remove(i); }
    // Primeira linha (ate cap-1 bytes, sem cortar UTF-8) para a lista.
    void preview(int i, char* out, size_t cap) const {
        out[0] = 0;
        if (i < 0 || i >= n_ || !cap) return;
        const kbuf& t = it_[i].t;
        size_t k = 0;
        for (size_t j = 0; j < t.size && k + 1 < cap; ++j) {
            char c = t.data[j];
            if (c == '\n' || c == '\r') { if (k) break; continue; }
            if (c == '\t') c = ' ';
            out[k++] = c;
        }
        while (k > 0 && (static_cast<uint8_t>(out[k - 1]) & 0xC0) == 0x80) --k;   // continuacao UTF-8 solta
        if (k > 0 && static_cast<uint8_t>(out[k - 1]) >= 0xC0) --k;              // inicio sem continuacao
        out[k] = 0;
    }
    void release_all() { for (int i = 0; i < n_; ++i) it_[i].t.release(); for (auto& x : it_) x = Item{}; n_ = 0; last_ = 0; }

    // ---- v1.12: persistencia dos fixados
    bool dirty = false;
    int pinned_count() const { int c = 0; for (int i = 0; i < n_; ++i) c += it_[i].pin ? 1 : 0; return c; }
    void serialize(kbuf& out) const {
        out.clear();
        out.append("GCLIP1\n", 7);
        for (int i = n_ - 1; i >= 0; --i) {   // do mais antigo ao mais novo: o parse reconstroi a ordem
            if (!it_[i].pin) continue;
            char num[24] = "";
            kstd::cat_u64(num, it_[i].t.size, sizeof(num));
            kstd::strcat_safe(num, "\n", sizeof(num));
            out.append(num, kstd::strlen(num));
            out.append(it_[i].t.data, it_[i].t.size);
            out.append("\n", 1);
        }
    }
    // Carrega fixados salvos (antes dos itens ja presentes). Arquivo invalido ou truncado: para no
    // primeiro registro ruim, sem ler fora do buffer. Retorna quantos itens entraram.
    int parse(const char* d, size_t n) {
        if (!d || n < 7 || memcmp(d, "GCLIP1\n", 7) != 0) return 0;
        size_t p = 7;
        int added = 0;
        while (p < n && n_ < MAX) {
            size_t len = 0, q = p;
            while (q < n && d[q] >= '0' && d[q] <= '9' && q - p < 6) { len = len * 10 + static_cast<size_t>(d[q] - '0'); ++q; }
            if (q == p || q >= n || d[q] != '\n' || len == 0 || len > MAX_BYTES) break;
            ++q;
            if (len > n - q || q + len >= n || d[q + len] != '\n') break;
            uint64_t h = hash(d + q, len);
            push(d + q, len, h);
            for (int i = 0; i < n_; ++i) if (it_[i].h == h) it_[i].pin = true;
            ++added;
            p = q + len + 1;
        }
        dirty = false;
        return added;
    }

private:
    struct Item { kbuf t{}; uint64_t h = 0; bool pin = false; };
    void push(const char* d, size_t n, uint64_t h) {
        for (int i = 0; i < n_; ++i) if (it_[i].h == h) {   // repetido: sobe para o topo
            Item x = it_[i];
            for (int k = i; k > 0; --k) it_[k] = it_[k - 1];
            it_[0] = x;
            return;
        }
        if (n_ == MAX) {   // cheio: sai o mais antigo nao fixado
            int v = -1;
            for (int i = n_ - 1; i >= 0; --i) if (!it_[i].pin) { v = i; break; }
            if (v < 0) return;    // tudo fixado
            remove(v);
        }
        for (int k = n_; k > 0; --k) it_[k] = it_[k - 1];
        it_[0] = Item{};
        it_[0].t.append(d, n > MAX_BYTES ? MAX_BYTES : n);
        it_[0].h = h;
        ++n_;
    }
    Item it_[MAX]{};
    int  n_ = 0;
    uint64_t last_ = 0;
};

