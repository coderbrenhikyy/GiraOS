#pragma once
// GiraLink L1 — transporte HTTP de producao (passo 4).
// MailboxTransport assincrono sobre net::http::Client + net::Stack.
// Uma bomba por poll(); deadline de 30 s por requisicao (igual ao timeout
// de job do PROTOCOL.md 1); em deadline, cancela e devolve -1 (o agente
// entra em backoff e tenta de novo — nunca reinicia o processo por falha
// de rede). O PAT do aparelho chega por set_pat() (o agente o abre do
// cofre depois de carregar a identidade). Incluido SO por kernel/main.cpp
// (o agente em si nao conhece net::Stack — ver agent.hpp).
//
// F18 (tradeoff PRE-EXISTENTE, documentado, nao corrigido na L1): nao ha
// pinning para api.github.com — o cliente confia em qualquer uma das 120
// raizes de roots.hpp (mais as ancoras de /disco/certificados/*.der).
// Pinning exigiria expor o SPKI da folha no TLS stack (net/tls.hpp nao
// expoe o certificado do peer); fica para a L2. A validacao de cadeia
// esta ligada e nao pode ser desligada por este caminho.
#include "../../include/types.hpp"
#include "../../kernel/heap.hpp"
#include "../http.hpp"
#include "mailbox_client.hpp"

namespace giralink {

class HttpMailboxTransport : public MailboxTransport {
public:
    HttpMailboxTransport(net::Stack& stack, const char* owner, const char* repo)
        : stack_(stack) {
        kstd::strcpy_safe(owner_, owner ? owner : "", sizeof(owner_));
        kstd::strcpy_safe(repo_, repo ? repo : "", sizeof(repo_));
    }

    void set_pat(const char* pat, size_t len) override {
        crypto::wipe(pat_, sizeof(pat_));  // F17: nunca deixar o PAT antigo na RAM
        if (!pat || len >= sizeof(pat_)) { pat_[0] = 0; return; }
        memcpy(pat_, pat, len);
        pat_[len] = 0;
    }
    // F17: apaga o PAT da RAM (kill switch). O transporte volta a enviar
    // requisicoes sem Authorization (que dao 401 -> DENIED, nunca com PAT
    // velho em memoria).
    void wipe_pat() override {
        crypto::wipe(pat_, sizeof(pat_));
        pat_[0] = 0;
    }
    // F2: cancela a requisicao em voo (o http::Client aborta o socket).
    void cancel() override {
        client_.cancel(stack_);
        busy_ = false;
        done_ = true;
        timed_out_ = false;
    }
    // Base de teste (H5): "http://198.51.100.10" faz o transporte falar com
    // o servidor HTTP local do roteador virtual em vez de api.github.com.
    // SO usada pelo teste de transporte; em producao fica vazia.
    void set_test_base(const char* base) {
        kstd::strcpy_safe(test_base_, base ? base : "", sizeof(test_base_));
    }
    bool has_pat() const { return pat_[0] != 0; }
    void set_repo(const char* owner, const char* repo) override {
        kstd::strcpy_safe(owner_, owner ? owner : "", sizeof(owner_));
        kstd::strcpy_safe(repo_, repo ? repo : "", sizeof(repo_));
    }
    bool has_repo() const { return owner_[0] != 0 && repo_[0] != 0; }

    bool start_get(const char* path, const char* if_none_match) override {
        if (busy_) return false;
        char url[512];
        if (!build_url(path, url, sizeof(url))) return false;
        char hdr[512];
        hdr[0] = 0;
        kstd::strcpy_safe(hdr, "Accept: application/vnd.github.raw\r\n", sizeof(hdr));
        if (pat_[0]) {
            kstd::strcat_safe(hdr, "Authorization: Bearer ", sizeof(hdr));
            kstd::strcat_safe(hdr, pat_, sizeof(hdr));
            kstd::strcat_safe(hdr, "\r\n", sizeof(hdr));
        }
        if (if_none_match && if_none_match[0]) {
            kstd::strcat_safe(hdr, "If-None-Match: ", sizeof(hdr));
            kstd::strcat_safe(hdr, if_none_match, sizeof(hdr));
            kstd::strcat_safe(hdr, "\r\n", sizeof(hdr));
        }
        client_.start_ex(stack_, url, "GET", hdr, nullptr, 0, "GiraOS-GiraLink/1.0");
        begin_request();
        return true;
    }

    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        char url[512];
        if (!build_url(path, url, sizeof(url))) return false;
        char hdr[512];
        hdr[0] = 0;
        kstd::strcpy_safe(hdr, "Accept: application/vnd.github+json\r\nContent-Type: application/json\r\n", sizeof(hdr));
        if (pat_[0]) {
            kstd::strcat_safe(hdr, "Authorization: Bearer ", sizeof(hdr));
            kstd::strcat_safe(hdr, pat_, sizeof(hdr));
            kstd::strcat_safe(hdr, "\r\n", sizeof(hdr));
        }
        client_.start_ex(stack_, url, "PUT", hdr, body, body_len, "GiraOS-GiraLink/1.0");
        begin_request();
        return true;
    }

    // F6: listagem compacta via GET /git/trees/<branch>?recursive=1.
    // O corpo e bem menor que o da listagem contents (~110 B/entrada).
    bool start_get_tree(const char* path, const char* if_none_match) override {
        if (busy_) return false;
        char url[512];
        url[0] = 0;
        if (!owner_[0] || !repo_[0]) return false;
        if (test_base_[0]) {
            kstd::strcpy_safe(url, test_base_, sizeof(url));
            kstd::strcat_safe(url, "/repos/", sizeof(url));
            kstd::strcat_safe(url, owner_, sizeof(url));
            kstd::strcat_safe(url, "/", sizeof(url));
            kstd::strcat_safe(url, repo_, sizeof(url));
            kstd::strcat_safe(url, "/git/trees/main?recursive=1", sizeof(url));
        } else {
            kstd::strcpy_safe(url, "https://api.github.com/repos/", sizeof(url));
            kstd::strcat_safe(url, owner_, sizeof(url));
            kstd::strcat_safe(url, "/", sizeof(url));
            kstd::strcat_safe(url, repo_, sizeof(url));
            kstd::strcat_safe(url, "/git/trees/", sizeof(url));
            kstd::strcat_safe(url, branch_, sizeof(url));
            kstd::strcat_safe(url, "?recursive=1", sizeof(url));
        }
        (void)path; (void)if_none_match;  // a arvore vem inteira; o filtro por diretorio e no cliente
        char hdr[512];
        hdr[0] = 0;
        kstd::strcpy_safe(hdr, "Accept: application/vnd.github+json\r\n", sizeof(hdr));
        if (pat_[0]) {
            kstd::strcat_safe(hdr, "Authorization: Bearer ", sizeof(hdr));
            kstd::strcat_safe(hdr, pat_, sizeof(hdr));
            kstd::strcat_safe(hdr, "\r\n", sizeof(hdr));
        }
        client_.start_ex(stack_, url, "GET", hdr, nullptr, 0, "GiraOS-GiraLink/1.0");
        begin_request();
        return true;
    }

    void poll() override {
        if (!busy_) return;
        client_.poll(stack_);
        if (client_.state() == net::http::Client::State::DONE ||
            client_.state() == net::http::Client::State::FAILED) {
            done_ = true;
            busy_ = false;
            // Date: da resposta -> refinamento do relogio (R3).
            const char* d = client_.header("date");
            if (d && d[0]) {
                int64_t ep = 0;
                if (parse_http_date(d, ep)) last_date_ = ep;
            }
            return;
        }
        if (stack_.now_us() > deadline_us_) {
            client_.cancel(stack_);
            done_ = true;
            busy_ = false;
            timed_out_ = true;
        }
    }

    bool done() const override { return done_; }
    bool busy() const override { return busy_; }

    int finish(char* body, size_t cap, size_t& body_len,
               char* etag_out, size_t etag_cap,
               char* retry_after_out, size_t ra_cap) override {
        body_len = 0;
        if (etag_out && etag_cap) etag_out[0] = 0;
        if (retry_after_out && ra_cap) retry_after_out[0] = 0;
        if (!done_) return -1;
        done_ = false;
        if (timed_out_) { timed_out_ = false; return -1; }
        if (client_.state() != net::http::Client::State::DONE) return -1;
        const char* et = client_.header("etag");
        if (et && etag_out && etag_cap) kstd::strcpy_safe(etag_out, et, etag_cap);
        const char* ra = client_.header("retry-after");
        if (ra && retry_after_out && ra_cap) kstd::strcpy_safe(retry_after_out, ra, ra_cap);
        size_t n = client_.body().size;
        if (n > cap) return -2;  // corpo maior que o buffer do chamador
        if (n) memcpy(body, client_.body().data, n);
        body_len = n;
        return client_.status();
    }

    int64_t last_date_epoch() const override { return last_date_; }

private:
    bool build_url(const char* path, char* out, size_t cap) const {
        out[0] = 0;
        if (!owner_[0] || !repo_[0]) return false;  // sem repo configurado: sem rede
        if (test_base_[0]) {
            kstd::strcpy_safe(out, test_base_, cap);
            kstd::strcat_safe(out, "/repos/", cap);
            kstd::strcat_safe(out, owner_, cap);
            kstd::strcat_safe(out, "/", cap);
            kstd::strcat_safe(out, repo_, cap);
            kstd::strcat_safe(out, "/contents/", cap);
            kstd::strcat_safe(out, path, cap);
            return out[0] != 0;
        }
        kstd::strcpy_safe(out, "https://api.github.com/repos/", cap);
        kstd::strcat_safe(out, owner_, cap);
        kstd::strcat_safe(out, "/", cap);
        kstd::strcat_safe(out, repo_, cap);
        kstd::strcat_safe(out, "/contents/", cap);
        kstd::strcat_safe(out, path, cap);
        return out[0] != 0;
    }
    void begin_request() {
        busy_ = true;
        done_ = false;
        timed_out_ = false;
        deadline_us_ = stack_.now_us() + 30ULL * net::Stack::SEC;
    }

    net::Stack& stack_;
    net::http::Client client_{};
    char owner_[64] = "";
    char repo_[64] = "";
    char branch_[32] = "main";
    char test_base_[128] = "";  // so para o teste de transporte (H5)
    char pat_[128] = "";
    bool busy_ = false;
    bool done_ = false;
    bool timed_out_ = false;
    uint64_t deadline_us_ = 0;
    int64_t last_date_ = 0;
};

} // namespace giralink
