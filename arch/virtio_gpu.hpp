#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — VirtIO-GPU: caminho 2D acelerado (controle por comandos).
//
// [v2.2-DRIVERS 2026-12-06] Alteracoes desta frente (o resto do arquivo e
// a v2.1 intacta):
//   * `present_rects()` NAO trunca mais em MAX_DIRTY_RECTS (16): processa
//     TODOS os retangulos sujos. O teto antigo descartava area suja em
//     silencio em 4K/8K (a DirtyList do compositor tem ate 32 retangulos).
//     A constante MAX_DIRTY_RECTS foi removida.
//   * `attach_backing_coalesced()`: anexa o backbuffer coalescendo
//     paginas fisicas consecutivas em poucos runs (uma entrada por run
//     contiguo, em vez de uma por pagina). Um framebuffer 8K contiguo
//     (7680x4320x4 = 132,7 MiB = 32.400 paginas) vira UMA entrada —
//     o `attach_backing()` original recusava acima de 1024 paginas,
//     o que inviabilizava 4K/8K. O metodo antigo continua existindo
//     para recursos pequenos.
//
// Implementa o protocolo de comandos 2D do virtio-gpu (especificacao
// VIRTIO 1.x, secao "GPU Device", e o header publico virtio_gpu.h do
// Linux) sobre um transporte abstrato. O transporte real no kernel e a
// virtqueue de controle (fila 0) do virtio::Device — ver QueueOps /
// QueueTransport abaixo e INTEGRACAO.md. Nos testes do hospedeiro o
// transporte e um FakeTransport que registra os comandos e devolve
// respostas prontas, o que exercita TODA a logica de protocolo aqui
// (montagem dos comandos, validacao das respostas, fences, retangulos)
// sem precisar de QEMU.
//
// O que existe aqui (e o que NAO existe):
//   * Comandos 2D completos: GET_DISPLAY_INFO, RESOURCE_CREATE_2D,
//     RESOURCE_ATTACH_BACKING, SET_SCANOUT, TRANSFER_TO_HOST_2D,
//     RESOURCE_FLUSH, RESOURCE_UNREF, RESOURCE_DETACH_BACKING.
//   * present_rect(): transfere e descarrega SOMENTE o retangulo sujo —
//     o compositor nao precisa reenviar o quadro inteiro.
//   * Validacao de TODA resposta: o tipo tem de ser o esperado
//     (OK_NODATA / OK_DISPLAY_INFO) e os tipos de erro 0x1200-0x1205
//     devolvem false com last_error() preenchido. Resposta errada nunca
//     e tratada como sucesso.
//   * NAO existe aqui: 3D (virgl), contextos 3D, blobs, EDID, capsets.
//     Esses comandos estao listados como constantes para referencia, mas
//     nenhum metodo os emite — o compositor 2D nao precisa deles.
//   * NAO foi validado contra um dispositivo virtio-gpu real em QEMU
//     neste ambiente (QEMU nao esta instalado aqui). O protocolo segue a
//     especificacao publica e os testes de host validam a logica; a
//     validacao em QEMU (-device virtio-gpu-pci) e o proximo passo,
//     documentado em TESTES.md.
//
// Formato de pixel: o backbuffer interno do GiraOS e 0xFFRRGGBB. Na
// memoria little-endian isso sao os bytes B, G, R, A — ou seja, o formato
// virtio-gpu VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM (1). E o formato padrao
// usado por create_resource_2d() aqui. Se o compositor um dia usar outro
// formato interno, o parametro `format` de create_2d() deve mudar junto.
//
// Fences: cada comando leva um fence_id crescente. No modelo sincrono
// (submit bloqueia ate a resposta), o fence e so um contador de ordem —
// nao ha espera assincrona aqui. Fencing assincrono (poll do used ring)
// e trabalho futuro, a declarar quando existir.
//
// Freestanding: so "../include/types.hpp". Sem headers da std. O
// transporte segue o mesmo padrao de pci::ConfigAccess (metodos virtuais,
// sem destrutor virtual).
#include "../include/types.hpp"

namespace virtio_gpu {

// ------------------------------------------------------------------ protocolo
// Tipos de comando (virtio_gpu.h, publico).
constexpr uint32_t CMD_GET_DISPLAY_INFO = 0x0100;
constexpr uint32_t CMD_RESOURCE_CREATE_2D = 0x0101;
constexpr uint32_t CMD_RESOURCE_UNREF = 0x0102;
constexpr uint32_t CMD_SET_SCANOUT = 0x0103;
constexpr uint32_t CMD_RESOURCE_FLUSH = 0x0104;
constexpr uint32_t CMD_TRANSFER_TO_HOST_2D = 0x0105;
constexpr uint32_t CMD_RESOURCE_ATTACH_BACKING = 0x0106;
constexpr uint32_t CMD_RESOURCE_DETACH_BACKING = 0x0107;
constexpr uint32_t CMD_GET_CAPSET_INFO = 0x0108;
constexpr uint32_t CMD_GET_CAPSET = 0x0109;
// 3D / contexto: constantes de referencia — nenhum metodo as emite.
constexpr uint32_t CMD_CTX_CREATE = 0x0200;
constexpr uint32_t CMD_CTX_DESTROY = 0x0201;
constexpr uint32_t CMD_RESOURCE_CREATE_3D = 0x0204;
constexpr uint32_t CMD_SUBMIT_3D = 0x0207;

// Tipos de resposta.
constexpr uint32_t RESP_OK_NODATA = 0x1100;
constexpr uint32_t RESP_OK_DISPLAY_INFO = 0x1101;
constexpr uint32_t RESP_OK_CAPSET_INFO = 0x1102;
constexpr uint32_t RESP_OK_CAPSET = 0x1103;
constexpr uint32_t RESP_OK_EDID = 0x1104;
constexpr uint32_t RESP_ERR_UNSPEC = 0x1200;
constexpr uint32_t RESP_ERR_OUT_OF_MEMORY = 0x1201;
constexpr uint32_t RESP_ERR_INVALID_SCANOUT_ID = 0x1202;
constexpr uint32_t RESP_ERR_INVALID_RESOURCE_ID = 0x1203;
constexpr uint32_t RESP_ERR_INVALID_CONTEXT_ID = 0x1204;
constexpr uint32_t RESP_ERR_INVALID_PARAMETER = 0x1205;

constexpr uint32_t FLAG_FENCE = 1u << 0;
constexpr uint32_t MAX_SCANOUTS = 16;
constexpr uint32_t PAGE_SIZE = 4096;
// Teto de entradas de backing por comando RESOURCE_ATTACH_BACKING
// (o buffer estatico do comando tem 32 + N*16 bytes).
constexpr uint32_t MAX_BACKING_ENTRIES = 1024;

// Formatos de pixel (virtio_gpu.h).
constexpr uint32_t FORMAT_B8G8R8A8_UNORM = 1; // bytes B,G,R,A — o do backbuffer GiraOS
constexpr uint32_t FORMAT_B8G8R8X8_UNORM = 2;
constexpr uint32_t FORMAT_A8R8G8B8_UNORM = 3;
constexpr uint32_t FORMAT_X8R8G8B8_UNORM = 4;
constexpr uint32_t FORMAT_R8G8B8A8_UNORM = 67;
constexpr uint32_t FORMAT_R8G8B8X8_UNORM = 68;

struct Rect {
    uint32_t x = 0, y = 0, width = 0, height = 0;
    bool empty() const { return width == 0 || height == 0; }
    Rect intersect(const Rect& o) const {
        uint32_t x0 = x > o.x ? x : o.x, y0 = y > o.y ? y : o.y;
        uint32_t x1 = (x + width) < (o.x + o.width) ? (x + width) : (o.x + o.width);
        uint32_t y1 = (y + height) < (o.y + o.height) ? (y + height) : (o.y + o.height);
        if (x1 <= x0 || y1 <= y0) return Rect{};
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }
};

// Cabecalho de todo comando/resposta: 24 bytes.
struct CtrlHdr {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t fence_id = 0;
    uint32_t ctx_id = 0;
    uint8_t ring_idx = 0;
    uint8_t padding[3] = {};
};

struct DisplayOne {
    Rect rect{};
    uint32_t enabled = 0;
    uint32_t flags = 0;
};

struct RespDisplayInfo {
    CtrlHdr hdr{};
    DisplayOne modes[MAX_SCANOUTS]{};
};

// ------------------------------------------------------------------ transporte
// Transporte sincrono: envia um comando e devolve a resposta no mesmo
// buffer de saida. Devolve false quando o dispositivo nao respondeu (o
// chamador NAO deve interpretar resp como valida nesse caso).
struct Transport {
    virtual bool submit(const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) = 0;
};

// Ligacao com a virtqueue real do kernel, sem incluir virtio.hpp aqui:
// o kernel preenche QueueOps com uma funcao que enfileira o comando na
// fila de controle (fila 0) do virtio::Device, notifica e espera a
// resposta no used ring. Ver INTEGRACAO.md, secao 3.
struct QueueOps {
    bool (*submit)(void* ctx, const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) = nullptr;
    void* ctx = nullptr;
};

class QueueTransport : public Transport {
public:
    explicit QueueTransport(const QueueOps& ops) : ops_(ops) {}
    bool submit(const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) override {
        if (!ops_.submit) return false;
        return ops_.submit(ops_.ctx, cmd, cmd_len, resp, resp_len);
    }
private:
    QueueOps ops_;
};

// ------------------------------------------------------------------ driver 2D
class VirtioGpu {
public:
    bool ready() const { return ready_; }
    uint64_t last_fence() const { return fence_; }
    const char* last_error() const { return error_; }
    int scanout_count() const { return scanouts_; }
    // Scanout `i` (limitado ao intervalo valido); sem scanout detectado
    // devolve um DisplayOne zerado (desabilitado), nunca indice invalido.
    const DisplayOne& scanout(int i) const {
        if (scanouts_ <= 0) return empty_;
        if (i < 0) return modes_[0];
        if (i >= scanouts_) return modes_[scanouts_ - 1];
        return modes_[i];
    }
    uint32_t width() const { return scanouts_ > 0 ? modes_[0].rect.width : 0; }
    uint32_t height() const { return scanouts_ > 0 ? modes_[0].rect.height : 0; }
    uint32_t resource_id() const { return resource_; }

    // GET_DISPLAY_INFO. Preenche modes_[] e scanouts_. Sem transporte ou
    // com resposta errada devolve false e NAO marca ready_.
    bool init(Transport* t) {
        transport_ = t;
        ready_ = false;
        scanouts_ = 0;
        if (!t) { set_error("sem transporte virtio"); return false; }
        CtrlHdr cmd{};
        cmd.type = CMD_GET_DISPLAY_INFO;
        cmd.flags = FLAG_FENCE;
        cmd.fence_id = ++fence_;
        RespDisplayInfo resp{};
        if (!t->submit(&cmd, sizeof(cmd), &resp, sizeof(resp))) {
            set_error("GET_DISPLAY_INFO sem resposta");
            return false;
        }
        if (resp.hdr.type == RESP_ERR_UNSPEC || resp.hdr.type >= RESP_ERR_UNSPEC) {
            set_error("GET_DISPLAY_INFO recusado pelo dispositivo");
            return false;
        }
        if (resp.hdr.type != RESP_OK_DISPLAY_INFO) {
            set_error("GET_DISPLAY_INFO: tipo de resposta inesperado");
            return false;
        }
        int n = 0;
        for (uint32_t i = 0; i < MAX_SCANOUTS; ++i) {
            if (resp.modes[i].enabled) modes_[n++] = resp.modes[i];
        }
        scanouts_ = n;
        ready_ = true;
        return true;
    }

    // RESOURCE_CREATE_2D. `format` padrao e B8G8R8A8 (backbuffer GiraOS).
    // Guarda o resource_id para os metodos seguintes.
    bool create_2d(uint32_t resource_id, uint32_t w, uint32_t h,
                   uint32_t format = FORMAT_B8G8R8A8_UNORM) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        if (w == 0 || h == 0) { set_error("RESOURCE_CREATE_2D com tamanho zero"); return false; }
        struct Cmd {
            CtrlHdr hdr;
            uint32_t resource_id, format, width, height;
        } cmd{};
        cmd.hdr.type = CMD_RESOURCE_CREATE_2D;
        cmd.hdr.flags = FLAG_FENCE;
        cmd.hdr.fence_id = ++fence_;
        cmd.resource_id = resource_id;
        cmd.format = format;
        cmd.width = w;
        cmd.height = h;
        CtrlHdr resp{};
        if (!submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "RESOURCE_CREATE_2D"))
            return false;
        resource_ = resource_id;
        width_ = w;
        height_ = h;
        return true;
    }

    // RESOURCE_ATTACH_BACKING: liga as paginas fisicas do backbuffer ao
    // recurso. `pages` sao enderecos fisicos (identidade fisica = virtual
    // sob UEFI, como nas outras filas virtio do GiraOS); `count` e o
    // numero de paginas de 4 KiB (o recurso tem w*h*4 bytes).
    bool attach_backing(uint32_t resource_id, const uint64_t* pages, uint32_t count) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        if (!pages || count == 0 || count > 1024) {
            set_error("RESOURCE_ATTACH_BACKING: paginas invalidas");
            return false;
        }
        // Comando de tamanho variavel: cabecalho + nr_entries + entradas.
        // Monta num buffer estatico (maximo 1024 entradas * 16 B + 32 B).
        // Uso de thread unica (inicializacao do compositor): nao chame
        // attach_backing() de duas threads ao mesmo tempo.
        static uint8_t buf[32 + 1024 * 16];
        struct Hdr {
            CtrlHdr hdr;
            uint32_t resource_id, nr_entries;
        };
        auto* h = reinterpret_cast<Hdr*>(buf);
        *h = Hdr{};
        h->hdr.type = CMD_RESOURCE_ATTACH_BACKING;
        h->hdr.flags = FLAG_FENCE;
        h->hdr.fence_id = ++fence_;
        h->resource_id = resource_id;
        h->nr_entries = count;
        struct Entry { uint64_t addr; uint32_t length; uint32_t padding; };
        auto* entries = reinterpret_cast<Entry*>(buf + sizeof(Hdr));
        for (uint32_t i = 0; i < count; ++i) {
            entries[i].addr = pages[i];
            entries[i].length = PAGE_SIZE;
            entries[i].padding = 0;
        }
        CtrlHdr resp{};
        return submit_ok(buf, static_cast<uint32_t>(sizeof(Hdr) + count * sizeof(Entry)),
                         &resp, RESP_OK_NODATA, "RESOURCE_ATTACH_BACKING");
    }

    // [v2.2-DRIVERS] RESOURCE_ATTACH_BACKING com coalescencia: paginas
    // fisicas consecutivas viram UMA entrada (addr = primeira pagina,
    // length = run * 4096). Um backbuffer 8K contiguo (32.400 paginas)
    // vira 1 entrada; um backbuffer fragmentado em ate 1024 runs
    // tambem cabe num unico comando. Acima de 1024 runs, recusa (o
    // chamador deve compactar o backbuffer — nunca trunca em silencio).
    // Devolve em `runs_out` (quando nao nulo) quantas entradas foram
    // emitidas. O `attach_backing()` original continua para recursos
    // pequenos; o compositor 4K/8K usa este.
    bool attach_backing_coalesced(uint32_t resource_id, const uint64_t* pages, uint32_t count,
                                  uint32_t* runs_out = nullptr) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        if (!pages || count == 0) {
            set_error("RESOURCE_ATTACH_BACKING: paginas invalidas");
            return false;
        }
        // Conta os runs primeiro (sem montar o comando).
        uint32_t runs = 1;
        for (uint32_t i = 1; i < count; ++i)
            if (pages[i] != pages[i - 1] + PAGE_SIZE) ++runs;
        if (runs > MAX_BACKING_ENTRIES) {
            set_error("RESOURCE_ATTACH_BACKING: backbuffer fragmentado demais");
            return false;
        }
        static uint8_t buf[32 + MAX_BACKING_ENTRIES * 16];
        struct Hdr {
            CtrlHdr hdr;
            uint32_t resource_id, nr_entries;
        };
        auto* h = reinterpret_cast<Hdr*>(buf);
        *h = Hdr{};
        h->hdr.type = CMD_RESOURCE_ATTACH_BACKING;
        h->hdr.flags = FLAG_FENCE;
        h->hdr.fence_id = ++fence_;
        h->resource_id = resource_id;
        h->nr_entries = runs;
        struct Entry { uint64_t addr; uint32_t length; uint32_t padding; };
        auto* entries = reinterpret_cast<Entry*>(buf + sizeof(Hdr));
        uint32_t run = 0;
        uint64_t run_start = pages[0];
        uint32_t run_pages = 1;
        for (uint32_t i = 1; i < count; ++i) {
            if (pages[i] == pages[i - 1] + PAGE_SIZE) {
                ++run_pages;
            } else {
                entries[run].addr = run_start;
                entries[run].length = run_pages * PAGE_SIZE;
                entries[run].padding = 0;
                ++run;
                run_start = pages[i];
                run_pages = 1;
            }
        }
        entries[run].addr = run_start;
        entries[run].length = run_pages * PAGE_SIZE;
        entries[run].padding = 0;
        if (runs_out) *runs_out = runs;
        CtrlHdr resp{};
        return submit_ok(buf, static_cast<uint32_t>(sizeof(Hdr) + runs * sizeof(Entry)),
                         &resp, RESP_OK_NODATA, "RESOURCE_ATTACH_BACKING");
    }

    // SET_SCANOUT: mostra o recurso no scanout `scanout_id` (0 = o
    // primeiro). O retangulo e a area visivel (em geral a tela inteira).
    bool set_scanout(uint32_t scanout_id, uint32_t resource_id, const Rect& r) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        if (scanout_id >= MAX_SCANOUTS) { set_error("SET_SCANOUT: scanout invalido"); return false; }
        struct Cmd {
            CtrlHdr hdr;
            Rect r;
            uint32_t scanout_id, resource_id;
        } cmd{};
        cmd.hdr.type = CMD_SET_SCANOUT;
        cmd.hdr.flags = FLAG_FENCE;
        cmd.hdr.fence_id = ++fence_;
        cmd.r = r;
        cmd.scanout_id = scanout_id;
        cmd.resource_id = resource_id;
        CtrlHdr resp{};
        return submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "SET_SCANOUT");
    }

    // TRANSFER_TO_HOST_2D + RESOURCE_FLUSH para UM retangulo (ja cortado
    // para dentro do recurso). E o que present_rect() usa por retangulo
    // sujo; o quadro inteiro passa por aqui uma vez em present_full().
    bool transfer_and_flush(uint32_t resource_id, const Rect& r) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        Rect clip = r.intersect(Rect{0, 0, width_, height_});
        if (clip.empty()) return true; // nada a transferir: nao e erro
        {
            struct Cmd {
                CtrlHdr hdr;
                Rect r;
                uint64_t offset;
                uint32_t resource_id, padding;
            } cmd{};
            cmd.hdr.type = CMD_TRANSFER_TO_HOST_2D;
            cmd.hdr.flags = FLAG_FENCE;
            cmd.hdr.fence_id = ++fence_;
            cmd.r = clip;
            cmd.offset = 0;
            cmd.resource_id = resource_id;
            CtrlHdr resp{};
            if (!submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "TRANSFER_TO_HOST_2D"))
                return false;
        }
        {
            struct Cmd {
                CtrlHdr hdr;
                Rect r;
                uint32_t resource_id, padding;
            } cmd{};
            cmd.hdr.type = CMD_RESOURCE_FLUSH;
            cmd.hdr.flags = FLAG_FENCE;
            cmd.hdr.fence_id = ++fence_;
            cmd.r = clip;
            cmd.resource_id = resource_id;
            CtrlHdr resp{};
            if (!submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "RESOURCE_FLUSH"))
                return false;
        }
        return true;
    }

    // Apresenta os retangulos sujos (TODOS os `count` retangulos, sem
    // teto — a v2.1 truncava em 16 e descartava area suja em silencio).
    // Cada retangulo vazio ou fora da tela e ignorado, nao e erro.
    bool present_rects(uint32_t resource_id, const Rect* rects, int count) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        if (!rects || count <= 0) return true;
        for (int i = 0; i < count; ++i) {
            if (!transfer_and_flush(resource_id, rects[i])) return false;
        }
        return true;
    }

    // Apresenta o quadro inteiro (um unico transfer+flush).
    bool present_full(uint32_t resource_id) {
        return transfer_and_flush(resource_id, Rect{0, 0, width_, height_});
    }

    // RESOURCE_DETACH_BACKING + RESOURCE_UNREF: libera o recurso. Mesmo
    // com falha num passo, tenta o outro e devolve false se algum falhou.
    bool destroy(uint32_t resource_id) {
        if (!ready_ || !transport_) { set_error("virtio-gpu nao inicializado"); return false; }
        bool ok = true;
        {
            struct Cmd { CtrlHdr hdr; uint32_t resource_id, padding; } cmd{};
            cmd.hdr.type = CMD_RESOURCE_DETACH_BACKING;
            cmd.hdr.flags = FLAG_FENCE;
            cmd.hdr.fence_id = ++fence_;
            cmd.resource_id = resource_id;
            CtrlHdr resp{};
            if (!submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "RESOURCE_DETACH_BACKING"))
                ok = false;
        }
        {
            struct Cmd { CtrlHdr hdr; uint32_t resource_id, padding; } cmd{};
            cmd.hdr.type = CMD_RESOURCE_UNREF;
            cmd.hdr.flags = FLAG_FENCE;
            cmd.hdr.fence_id = ++fence_;
            cmd.resource_id = resource_id;
            CtrlHdr resp{};
            if (!submit_ok(&cmd, sizeof(cmd), &resp, RESP_OK_NODATA, "RESOURCE_UNREF"))
                ok = false;
        }
        if (ok && resource_ == resource_id) resource_ = 0;
        return ok;
    }

private:
    void set_error(const char* msg) { kstd::strcpy_safe(error_, msg, sizeof(error_)); }

    // Envia um comando e exige resposta OK_NODATA (ou o tipo esperado).
    // Respostas de erro 0x1200-0x1205 sao recusas do dispositivo, nao
    // sucesso. `what` e o nome do comando, para last_error().
    bool submit_ok(const void* cmd, uint32_t cmd_len, CtrlHdr* resp,
                   uint32_t want, const char* what) {
        if (!transport_->submit(cmd, cmd_len, resp, sizeof(CtrlHdr))) {
            char buf[96] = "";
            kstd::strcpy_safe(buf, what, sizeof(buf));
            kstd::strcat_safe(buf, " sem resposta", sizeof(buf));
            set_error(buf);
            return false;
        }
        if (resp->type >= RESP_ERR_UNSPEC) {
            char buf[96] = "";
            kstd::strcpy_safe(buf, what, sizeof(buf));
            kstd::strcat_safe(buf, " recusado pelo dispositivo (erro 0x", sizeof(buf));
            char tmp[8] = "";
            kstd::u64_to_hex(resp->type, tmp, 4);
            kstd::strcat_safe(buf, tmp + 2, sizeof(buf));
            kstd::strcat_safe(buf, ")", sizeof(buf));
            set_error(buf);
            return false;
        }
        if (resp->type != want) {
            char buf[96] = "";
            kstd::strcpy_safe(buf, what, sizeof(buf));
            kstd::strcat_safe(buf, ": tipo de resposta inesperado", sizeof(buf));
            set_error(buf);
            return false;
        }
        return true;
    }

    Transport* transport_ = nullptr;
    DisplayOne modes_[MAX_SCANOUTS]{};
    DisplayOne empty_{}; // devolvido por scanout() quando nao ha scanout
    int scanouts_ = 0;
    bool ready_ = false;
    uint64_t fence_ = 0;
    uint32_t resource_ = 0;
    uint32_t width_ = 0, height_ = 0;
    char error_[96] = "";
};

} // namespace virtio_gpu
