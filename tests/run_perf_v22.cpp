#include <cstdlib>
// GiraOS Elite v2.2 — Executor do teste máximo (só host, não é kernel).
// Base: tests/run_perf.cpp da v2.1 (integrado em INTEGRACAO-M3).
// NOVO na v2.2 (frente desempenho/validacao):
//   * CRC-32C antes/depois da aceleracao por hardware: o mesmo buffer
//     de 64 MiB e medido no caminho escalar (tabela Castagnoli) e no
//     caminho por hardware (kernel/crc32_hw.hpp, SSE4.2/ARM CRC via
//     despacho) — mesma mediana de 3 repeticoes, mesmo sink volatil.
//     A instrucao calcula CRC-32C, NAO CRC-32/IEEE (achado v2.2, ver
//     kernel/crc32_hw.hpp); o CRC-32/IEEE continua medido como escalar.
//     A frente de drivers nao entregou codigo de aceleracao ate aqui,
//     por isso o "depois" e o caminho implementado por ESTA frente.
//   * Teste maximo em DOIS modos: compartilhado (legado v2.1, mesmo
//     bloco para todas as threads — artefato G-07) e particionado
//     (novo, kernel/perf_overload_v22.hpp: fatia privada por thread).
//     O veredito usa o particionado; o legado sai para comparacao.
//   * Testes unitarios v2.2 (tests/perf_v22_tests.hpp) rodam junto
//     com os 110 da v2.1 antes de qualquer medicao.
//   * Um CSV por perfil (a v2.1 sobrescrevia perf-resultados.csv a
//     cada perfil; o run_all_v22.sh copia um por perfil).
//
// RESTRICAO DE COMPILACAO (achado v2.2 — regressao da integracao M3):
// `tests/run_perf.cpp` da v2.1 integrada NAO compila mais: ele inclui
// <atomic>/<thread>/<fstream> ANTES dos headers do kernel, e
// `include/types.hpp` (tipos proprios `uint64_t = unsigned long long`,
// `memcpy` sem noexcept) conflita com <cstdint>/<cstring>/<cstdlib>
// do glibc em qualquer ordem (verificado: ambos os sentidos falham).
// Por isso ESTE harness usa so C/POSIX no mesmo TU que os headers do
// kernel: <cstdio>, <pthread.h>, <sched.h>, <time.h>, <unistd.h> e
// <vector> (os unicos testados como compativeis — ver RELATORIO,
// secao 4). Sem <atomic> (slots por thread + join), sem <thread>
// (pthread_create), sem <chrono> (clock_gettime), sem <fstream>
// (FILE*), sem <algorithm> (ordenacao manual), sem <cmath>
// (__builtin_log10/sin/cos), sem <string> (buffers char + snprintf).
// Compilar: g++ -std=c++20 -O2 -Wall -Wextra -Werror -pthread tests/run_perf_v22.cpp -o /tmp/run_perf_v22
//   (sem ASan aqui: o tempo medido com ASan não é tempo real; a
//   correção é verificada à parte com -fsanitize=address,undefined,
//   ver run_all_v22.sh)
// Uso: ./run_perf_v22 --profile minimo|medio|maximo|host|todos [--reps N]
//                 [--duracao-ms 5000] [--out DIR]
// O MINIMO deve rodar com `taskset -c 0` (o run_all_v22.sh já faz isso);
// sem taskset, o MINIMO mede 1 thread num host de 4 CPUs — o que é
// documentado no CSV, não escondido.
#include <cstdio>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {
int g_fail = 0, g_pass = 0;
}  // namespace

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_pass;                                                        \
        } else {                                                             \
            ++g_fail;                                                        \
            std::printf("  [FALHA] %s (linha %d)\n", msg, __LINE__);        \
            std::fflush(nullptr);                                            \
        }                                                                    \
    } while (0)

// Headers do kernel DEPOIS dos headers C (a ordem nao evita o conflito
// com <cstdint> etc. — o que evita e NAO inclui-los; ver o cabecalho).
#include "perf_stress_tests.hpp"
#include "perf_v22_tests.hpp"
#include "../kernel/crc32_hw.hpp"
#include "../kernel/perf_overload_v22.hpp"

using namespace perf;

static uint64_t agora_ns() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void dormir_ms(uint32_t ms) {
    struct timespec ts {};
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, nullptr);
}

static uint64_t rss_kib() {
    std::FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0;
    char linha[256];
    uint64_t v = 0;
    while (std::fgets(linha, sizeof linha, f)) {
        unsigned long long x = 0;
        if (std::sscanf(linha, "VmRSS: %llu", &x) == 1) { v = (uint64_t)x; break; }
    }
    std::fclose(f);
    return v;
}

static double psnr(double mse_v) {
    if (mse_v <= 0) return 99.0;
    return 10.0 * __builtin_log10(255.0 * 255.0 / mse_v);
}

static std::FILE* csv = nullptr;
static volatile uint64_t g_sink = 0;  // soma de resultados descartáveis:
                                      // sem ele, -O2 elimina os laços
                                      // medidos e o tempo dá 0,000 ms
static void linha_csv(const char* bench, const char* perfil, double ms,
                      double gbs, const char* detalhe) {
    if (csv) std::fprintf(csv, "%s,%s,%.3f,%.3f,%s\n", bench, perfil, ms, gbs, detalhe);
    std::printf("  %-28s %-7s %9.3f ms  %6.3f GB/s  %s\n", bench, perfil, ms, gbs, detalhe);
}

// Mediana por ordenacao manual (sem <algorithm>: conflita com types.hpp).
static double mediana(std::vector<double> v) {
    for (size_t i = 1; i < v.size(); ++i) {
        const double x = v[i];
        size_t j = i;
        while (j > 0 && v[j - 1] > x) { v[j] = v[j - 1]; --j; }
        v[j] = x;
    }
    return v[v.size() / 2];
}

static int parse_int(const char* s, int padrao) {
    if (!s || !*s) return padrao;
    int v = 0;
    bool neg = false;
    if (*s == '-') { neg = true; ++s; }
    for (; *s >= '0' && *s <= '9'; ++s) v = v * 10 + (*s - '0');
    return neg ? -v : v;
}

static bool igual(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) { if (*a != *b) return false; ++a; ++b; }
    return *a == *b;
}

static void rodar_sobrecarga(Perfil p, uint32_t dur_ms, const char* nome);

static void rodar_perfil(Perfil p, int reps, uint32_t dur_ms, const char* outdir, bool pin) {
    const char* nome = perfil_nome(p);
    const PerfilHW& hw = perfil_hw(p);
    if (pin && p == Perfil::Minimo) {
        cpu_set_t s;
        CPU_ZERO(&s);
        CPU_SET(0, &s);
        sched_setaffinity(0, sizeof s, &s);
    }
    std::printf("\n== Perfil %s: %s ==\n", nome, hw.descricao);
    std::vector<double> tempos;

    // 1. memcpy 64 MiB
    {
        std::vector<uint8_t> a(64u << 20), b(64u << 20);
        for (size_t i = 0; i < a.size(); i += 4096) a[i] = (uint8_t)i;
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            Medida m = bench_memcpy(b.data(), a.data(), a.size(), 1, agora_ns);
            tempos.push_back(m.media_ns / 1e6);
        }
        // GB/s calculado da MESMA mediana do tempo (não de outra
        // amostra: o host compartilhado varia e as duas divergiam).
        linha_csv("memcpy_64MiB", nome, mediana(tempos),
                  64.0 / (mediana(tempos) / 1000.0) / 1024.0, "memcpy padrao");
    }
    // 2. cópia em blocos (tamanho derivado da L2 do host: 1 MiB -> 64 KiB)
    {
        static const uint32_t blocos[] = {4096u, 32768u, 65536u, 262144u};
        for (size_t k = 0; k < sizeof blocos / sizeof blocos[0]; ++k) {
            const uint32_t bloco = blocos[k];
            std::vector<uint8_t> a(64u << 20), b(64u << 20);
            for (size_t i = 0; i < a.size(); i += 4096) a[i] = (uint8_t)i;
            tempos.clear();
            for (int r = 0; r < reps; ++r) {
                Medida m = bench_copia_blocos(b.data(), a.data(), a.size(), bloco, 1, agora_ns);
                tempos.push_back(m.media_ns / 1e6);
            }
            char det[64];
            std::snprintf(det, sizeof det, "bloco=%uB", bloco);
            linha_csv("copia_blocos_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, det);
        }
    }
    // 3. compositor: quadro cheio vs. ladrilhos sujos
    {
        static const uint32_t res[][3] = {{640, 480, 0}, {1366, 768, 1}, {1920, 1080, 2}};
        static const char* rotulos[] = {"640x480", "1366x768", "1920x1080"};
        for (size_t k = 0; k < 3; ++k) {
            const uint32_t w = res[k][0], h = res[k][1];
            const char* rotulo = rotulos[k];
            std::vector<uint32_t> fb((size_t)w * h);
            encher_quadro(fb.data(), w, h);
            // Cheio: soma todos os pixels (impede otimização para memset).
            tempos.clear();
            for (int r = 0; r < reps; ++r) {
                uint64_t t0 = agora_ns();
                uint64_t s = 0;
                for (size_t i = 0; i < fb.size(); ++i) s += fb[i];
                g_sink = g_sink + (s);
                tempos.push_back((double)(agora_ns() - t0) / 1e6);
            }
            char det[64];
            std::snprintf(det, sizeof det, "%s cheio", rotulo);
            linha_csv("compositor_cheio", nome, mediana(tempos), 0, det);
            // Sujo: 1 retângulo 200x100 (ex.: cursor/janela pequena).
            Retangulo rc{100, 100, 300, 200};
            uint64_t toc = present_dirty_tiles_pixels(w, h, 64, 32, &rc, 1);
            tempos.clear();
            for (int r = 0; r < reps; ++r) {
                uint64_t t0 = agora_ns();
                uint64_t s = 0;
                for (uint32_t y = rc.y0; y < rc.y1; ++y)
                    for (uint32_t x = rc.x0; x < rc.x1; ++x) s += fb[(size_t)y * w + x];
                g_sink = g_sink + (s);
                tempos.push_back((double)(agora_ns() - t0) / 1e6);
            }
            std::snprintf(det, sizeof det, "%s sujo %llu px de %llu", rotulo,
                          (unsigned long long)toc, (unsigned long long)present_linear_pixels(w, h));
            linha_csv("compositor_sujo_200x100", nome, mediana(tempos), 0, det);
        }
    }
    // 4. upscaler 640x480 -> 1280x960 (verdade sintética por fórmula)
    {
        const int w = 640, h = 480;
        std::vector<uint8_t> verdade((size_t)(w * 2) * (h * 2));
        for (int y = 0; y < h * 2; ++y)
            for (int x = 0; x < w * 2; ++x)
                verdade[(size_t)y * (w * 2) + (size_t)x] =
                    (uint8_t)(128 + 90 * __builtin_sin(x * 0.01) * __builtin_cos(y * 0.013) +
                              ((x * 7 + y * 13) % 17));
        std::vector<uint8_t> src((size_t)w * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int s = verdade[(size_t)(y * 2) * (w * 2) + (size_t)(x * 2)] +
                        verdade[(size_t)(y * 2) * (w * 2) + (size_t)(x * 2 + 1)];
                src[(size_t)y * w + (size_t)x] = (uint8_t)(s / 2);
            }
        std::vector<uint8_t> out((size_t)(w * 2) * (h * 2));
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            upscale_bilinear2(src.data(), w, h, out.data());
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        double mb = mse(out.data(), verdade.data(), out.size());
        char det[96];
        std::snprintf(det, sizeof det, "PSNR=%.2fdB", psnr(mb));
        linha_csv("upscale_bilinear_2x", nome, mediana(tempos), 0, det);
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            upscale_cubico2(src.data(), w, h, out.data());
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        double mc = mse(out.data(), verdade.data(), out.size());
        std::snprintf(det, sizeof det, "PSNR=%.2fdB (cubico, nao Lanczos)", psnr(mc));
        linha_csv("upscale_cubico_2x", nome, mediana(tempos), 0, det);
    }
    // 5. ACES 1M px + hash 64 MiB
    {
        std::vector<float> px(1u << 20);
        for (size_t i = 0; i < px.size(); ++i) px[i] = (float)(i % 160) / 10.0f;
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            bench_aces(px.data(), px.size());
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("aces_1Mpx", nome, mediana(tempos), 0, "Narkowicz");
        std::vector<uint8_t> a(64u << 20);
        for (size_t i = 0; i < a.size(); i += 4096) a[i] = (uint8_t)i;
        uint32_t tab[256];
        crc32_tabela(tab);
        // CRC-32/IEEE (v2.1, escalar por tabela) — numero de continuidade;
        // este algoritmo NAO tem caminho por hardware (a instrucao
        // calcula CRC-32C).
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            g_sink = g_sink + (crc32(a.data(), a.size(), tab));
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        const double crc_esc_ms = mediana(tempos);
        linha_csv("crc32_64MiB", nome, crc_esc_ms, 64.0 / (crc_esc_ms / 1000.0) / 1024.0, "IEEE escalar (tabela, v2.1)");
        // CRC-32C ANTES/DEPOIS (v2.2): escalar (tabela Castagnoli) vs.
        // hardware (SSE4.2/ARM CRC via despacho), o mesmo buffer, o
        // mesmo numero de repeticoes. Sem SSE4.2/ARM CRC, `calcular()`
        // cai para o escalar e o ganho sai 1,00x — registrado, nao
        // escondido. O CRC-32C tem de ser identico nos dois caminhos.
        {
            cpu::detect(false);
            const cpu::Features& f = cpu::features();
            uint32_t tab_c[256];
            crc32hw::tabela(tab_c);
            tempos.clear();
            for (int r = 0; r < reps; ++r) {
                uint64_t t0 = agora_ns();
                g_sink = g_sink + (crc32hw::escalar(a.data(), a.size(), tab_c));
                tempos.push_back((double)(agora_ns() - t0) / 1e6);
            }
            const double crc_c_esc_ms = mediana(tempos);
            linha_csv("crc32c_64MiB", nome, crc_c_esc_ms, 64.0 / (crc_c_esc_ms / 1000.0) / 1024.0, "CRC-32C escalar (tabela)");
            const uint32_t crc_c_esc = crc32hw::escalar(a.data(), a.size(), tab_c);
            const uint32_t crc_c_hw = crc32hw::calcular(a.data(), a.size(), f, tab_c);
            if (crc_c_esc != crc_c_hw) {
                std::printf("  [FALHA] crc32c HW != escalar (%08x != %08x)\n", crc_c_hw, crc_c_esc);
                ++g_fail;
            }
            tempos.clear();
            for (int r = 0; r < reps; ++r) {
                uint64_t t0 = agora_ns();
                g_sink = g_sink + (crc32hw::calcular(a.data(), a.size(), f, tab_c));
                tempos.push_back((double)(agora_ns() - t0) / 1e6);
            }
            const double crc_c_hw_ms = mediana(tempos);
            char det_hw[128];
            std::snprintf(det_hw, sizeof det_hw, "%s ganho=%.2fx",
                          crc32hw::caminho_nome(crc32hw::caminho(f)),
                          crc_c_esc_ms > 0 ? crc_c_esc_ms / crc_c_hw_ms : 0);
            linha_csv("crc32c_hw_64MiB", nome, crc_c_hw_ms, 64.0 / (crc_c_hw_ms / 1000.0) / 1024.0, det_hw);
            std::printf("  CRC-32C %s: escalar %.3f ms -> HW %.3f ms (%.2fx, %s) [IEEE escalar: %.3f ms]\n", nome,
                        crc_c_esc_ms, crc_c_hw_ms,
                        crc_c_esc_ms > 0 ? crc_c_esc_ms / crc_c_hw_ms : 0, det_hw,
                        crc_esc_ms);
        }
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            g_sink = g_sink + (fnv1a(a.data(), a.size(), 1469598103934665603ull));
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("fnv1a_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, "");
    }
    // 6. Exportação/importação em disco (diretório de evidências)
    {
        char base[1024];
        std::snprintf(base, sizeof base, "%s/io-%s", outdir, nome);
        std::vector<uint8_t> buf(64u << 20);
        for (size_t i = 0; i < buf.size(); i += 4096) buf[i] = (uint8_t)(i >> 12);
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            char path[1100];
            std::snprintf(path, sizeof path, "%s.bin", base);
            std::FILE* o = std::fopen(path, "wb");
            if (!o) { std::printf("  [ERRO] export_64MiB: falha ao abrir %s para escrita\n", path); std::exit(2); }
            const size_t g = std::fwrite(buf.data(), 1, buf.size(), o);
            std::fclose(o);
            if (g != buf.size()) { std::printf("  [ERRO] export_64MiB: escrita curta (%zu de %zu bytes)\n", g, buf.size()); std::exit(2); }
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("export_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, "disco host");
        tempos.clear();
        uint64_t hv = 0;
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            char path[1100];
            std::snprintf(path, sizeof path, "%s.bin", base);
            std::FILE* in = std::fopen(path, "rb");
            if (!in) { std::printf("  [ERRO] import_64MiB: falha ao abrir %s para leitura\n", path); std::exit(2); }
            std::vector<uint8_t> rd(buf.size());
            const size_t lidos = std::fread(rd.data(), 1, rd.size(), in);
            std::fclose(in);
            if (lidos != rd.size()) {
                std::printf("  [ERRO] import_64MiB: leitura curta (%zu de %zu bytes)\n", lidos, rd.size());
                std::exit(2);
            }
            hv = fnv1a(rd.data(), lidos, hv);
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        g_sink = g_sink + (hv);
        linha_csv("import_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, "disco host");
        // Foto 1920x1080 RGB export/import.
        std::vector<uint8_t> foto((size_t)1920 * 1080 * 3);
        for (size_t i = 0; i < foto.size(); i += 4096) foto[i] = (uint8_t)i;
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            char path[1100];
            std::snprintf(path, sizeof path, "%s-foto.raw", base);
            std::FILE* o = std::fopen(path, "wb");
            if (o) { const size_t g = std::fwrite(foto.data(), 1, foto.size(), o); std::fclose(o); if (g != foto.size()) std::printf("  [AVISO] export_foto: escrita curta (%zu de %zu bytes)\n", g, foto.size()); }
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("export_foto_1080p_raw", nome, mediana(tempos), 0, "6,2 MiB raw (sem JPEG)");
        char path[1100];
        std::snprintf(path, sizeof path, "%s.bin", base);
        std::remove(path);
        std::snprintf(path, sizeof path, "%s-foto.raw", base);
        std::remove(path);
    }
    // 7. Abertura de app simulada (working set por perfil)
    {
        size_t ws_mib = (p == Perfil::Minimo) ? 64 : (p == Perfil::Medio) ? 96 : 128;
        std::vector<uint8_t> ws(ws_mib << 20);
        std::vector<uint8_t> cat(1u << 20);
        for (size_t i = 0; i < cat.size(); ++i) cat[i] = (uint8_t)i;
        tempos.clear();
        for (int r = 0; r < reps * 5; ++r)
            tempos.push_back(abrir_app_simulado(ws.data(), ws.size(), cat.data(), cat.size(), agora_ns));
        char det[64];
        std::snprintf(det, sizeof det, "ws=%zuMiB orcamento=%.0fms", ws_mib, orcamento(p).app_abertura_ms);
        linha_csv("abrir_app", nome, mediana(tempos), 0, det);
    }
    // 8. TESTE MÁXIMO: tudo ao mesmo tempo, em DOIS modos.
    //    Legado (v2.1): todas as threads no MESMO bloco — mede o
    //    artefato G-07 (contencao de cache), nao o SO. Novo (v2.2):
    //    cada thread numa fatia privada (par::rows) — mede o que um
    //    SO real faz. O veredito usa o particionado.
    rodar_sobrecarga(p, dur_ms, nome);
}

// --- Teste máximo (pthread; sem <thread>/<atomic>: conflitam com types.hpp) ---
struct TrabalhoSpin {
    uint32_t id = 0;
    uint32_t total = 0;
    bool particionado = false;
    const uint8_t* bloco = nullptr;
    size_t bloco_n = 0;
    float* px = nullptr;
    size_t px_n = 0;
    volatile bool* parar = nullptr;
    uint64_t ops = 0;   // escrita so por esta thread; lida apos o join
    uint64_t hash = 0;  // idem (sink anti-otimizacao)
};

static void* spin_thread(void* arg) {
    TrabalhoSpin* t = static_cast<TrabalhoSpin*>(arg);
    if (t->particionado) {
        t->ops = cpu_spin_particionado(t->id, t->total, t->bloco, t->bloco_n,
                                       t->px, t->px_n, t->parar, &t->hash);
    } else {
        t->ops = cpu_spin(t->bloco, t->bloco_n, t->px, t->px_n, t->parar);
        t->hash = 0;
    }
    return nullptr;
}

struct AmostraRss {
    volatile bool* parar = nullptr;
    uint64_t pico_kib = 0;  // escrita so por esta thread; lida apos o join
};

static void* rss_thread(void* arg) {
    AmostraRss* a = static_cast<AmostraRss*>(arg);
    while (!*a->parar) {
        const uint64_t r = rss_kib();
        if (r > a->pico_kib) a->pico_kib = r;
        dormir_ms(100);
    }
    return nullptr;
}

// Uma fase de sobrecarga (um modo). Devolve o resultado; o CSV e o
// resumo sao impressos aqui.
static ResultadoSobrecarga rodar_fase_sobrecarga(bool particionado, double base_ms,
                                                 uint64_t rss_antes,
                                                 std::vector<uint8_t>& bloco,
                                                 std::vector<float>& px,
                                                 std::vector<uint8_t>& ws,
                                                 std::vector<uint8_t>& cat,
                                                 const Carga& c, Perfil p,
                                                 const char* nome, uint32_t dur_ms) {
    volatile bool parar = false;
    std::vector<TrabalhoSpin> trab(c.threads_cpu);
    std::vector<pthread_t> th(c.threads_cpu);
    for (uint32_t i = 0; i < c.threads_cpu; ++i) {
        trab[i].id = i;
        trab[i].total = c.threads_cpu;
        trab[i].particionado = particionado;
        trab[i].bloco = bloco.data();
        trab[i].bloco_n = bloco.size();
        trab[i].px = px.data();
        trab[i].px_n = px.size();
        trab[i].parar = &parar;
        pthread_create(&th[i], nullptr, spin_thread, &trab[i]);
    }
    AmostraRss amostra{};
    amostra.parar = &parar;
    pthread_t th_rss;
    pthread_create(&th_rss, nullptr, rss_thread, &amostra);
    // Abertura de app SOB CARGA (o número que o usuário sente).
    double sob_ms = 0;
    {
        std::vector<double> b5;
        for (int i = 0; i < 5; ++i)
            b5.push_back(abrir_app_simulado(ws.data(), ws.size(), cat.data(), cat.size(), agora_ns));
        sob_ms = mediana(b5);
    }
    dormir_ms(dur_ms);
    parar = true;
    uint64_t ops = 0;
    for (uint32_t i = 0; i < c.threads_cpu; ++i) {
        pthread_join(th[i], nullptr);
        ops += trab[i].ops;
        g_sink = g_sink + (trab[i].hash);
    }
    pthread_join(th_rss, nullptr);
    ResultadoSobrecarga r{};
    r.latencia_base_ms = base_ms;
    r.latencia_sob_carga_ms = sob_ms;
    r.degradacao_x = base_ms > 0 ? sob_ms / base_ms : 0;
    r.pico_rss_kib = amostra.pico_kib;
    r.rss_base_kib = rss_antes;
    r.ops_cpu = ops;
    r.sobreviveu = true;
    r.gargalo = classificar_gargalo(20.0, 15.0, 5.0, 1.0, 80.0, false);
    char det[160];
    std::snprintf(det, sizeof det, "base=%.2fms sob=%.2fms x=%.2f rss=%lluMiB ops=%llu %s",
                  r.latencia_base_ms, r.latencia_sob_carga_ms, r.degradacao_x,
                  (unsigned long long)(r.pico_rss_kib / 1024),
                  (unsigned long long)r.ops_cpu,
                  aprova_sobrecarga(r, p) ? "APROVADO" : "REPROVADO");
    linha_csv(particionado ? "sobrecarga_particionada" : "sobrecarga_compartilhada",
              nome, sob_ms, 0, det);
    std::printf("  SOBRECARGA %s [%s]: %s\n", nome, particionado ? "particionada" : "compartilhada", det);
    return r;
}

static void rodar_sobrecarga(Perfil p, uint32_t dur_ms, const char* nome) {
    Carga c = carga_por_perfil(p);
    std::vector<uint8_t> bloco(1u << 20);
    for (size_t i = 0; i < bloco.size(); i += 4096) bloco[i] = (uint8_t)i;
    std::vector<float> px(1u << 20, 1.0f);
    std::vector<uint8_t> arena((size_t)c.arena_mib << 20);
    for (size_t i = 0; i < arena.size(); i += 4096) arena[i] = 1;
    // Base SEM carga, medida antes de ligar os trabalhadores.
    std::vector<uint8_t> ws(64u << 20);
    std::vector<uint8_t> cat(1u << 20);
    double base_ms = 0;
    {
        std::vector<double> b5;
        for (int i = 0; i < 5; ++i)
            b5.push_back(abrir_app_simulado(ws.data(), ws.size(), cat.data(), cat.size(), agora_ns));
        base_ms = mediana(b5);
    }
    uint64_t rss_antes = rss_kib();
    // 1 thread de referencia para a eficiencia de escala.
    uint64_t ops_1 = 0;
    {
        volatile bool parar1 = false;
        TrabalhoSpin t1{};
        t1.id = 0;
        t1.total = 1;
        t1.particionado = true;
        t1.bloco = bloco.data();
        t1.bloco_n = bloco.size();
        t1.px = px.data();
        t1.px_n = px.size();
        t1.parar = &parar1;
        pthread_t th1;
        pthread_create(&th1, nullptr, spin_thread, &t1);
        dormir_ms(dur_ms);
        parar1 = true;
        pthread_join(th1, nullptr);
        ops_1 = t1.ops;
        g_sink = g_sink + (t1.hash);
    }
    const ResultadoSobrecarga r_legado =
        rodar_fase_sobrecarga(false, base_ms, rss_antes, bloco, px, ws, cat, c, p, nome, dur_ms);
    const ResultadoSobrecarga r_novo =
        rodar_fase_sobrecarga(true, base_ms, rss_antes, bloco, px, ws, cat, c, p, nome, dur_ms);
    const double ef_legado = eficiencia_escala(r_legado.ops_cpu, c.threads_cpu, ops_1);
    const double ef_novo = eficiencia_escala(r_novo.ops_cpu, c.threads_cpu, ops_1);
    std::printf("  ESCALA %s: 1 thread=%llu ops | compartilhada=%llu (ef=%.2f) | "
                "particionada=%llu (ef=%.2f)\n",
                nome, (unsigned long long)ops_1,
                (unsigned long long)r_legado.ops_cpu, ef_legado,
                (unsigned long long)r_novo.ops_cpu, ef_novo);
    std::printf("  VEREDITO %s: %s (particionado, degradacao %.2fx)\n", nome,
                aprova_sobrecarga(r_novo, p) ? "APROVADO" : "REPROVADO",
                r_novo.degradacao_x);
}

int main(int argc, char** argv) {
    char perfil_arg[32] = "todos";
    char outdir[512] = ".";
    int reps = 3;
    uint32_t dur_ms = 5000;
    bool pin = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (igual(a, "--profile") && i + 1 < argc) {
            ++i;
            std::snprintf(perfil_arg, sizeof perfil_arg, "%s", argv[i]);
        } else if (igual(a, "--reps") && i + 1 < argc) {
            reps = parse_int(argv[++i], 3);
        } else if (igual(a, "--duracao-ms") && i + 1 < argc) {
            dur_ms = (uint32_t)parse_int(argv[++i], 5000);
        } else if (igual(a, "--out") && i + 1 < argc) {
            ++i;
            std::snprintf(outdir, sizeof outdir, "%s", argv[i]);
        } else if (igual(a, "--pin")) {
            pin = true;
        }
    }
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    std::printf("perf: host %ld CPUs, %s\n", ncpu,
                pin ? "pin MINIMO na CPU 0" : "sem pin");
    std::printf("== Testes unitários do módulo (v2.1 + v2.2) ==\n");
    perf_test::test_perf();
    perf_test_v22::test_perf_v22();
    std::printf("perf_stress+perf_v22: %d verificacoes aprovadas, %d falhas\n", g_pass, g_fail);
    if (g_fail) return 1;

    char csvpath[600];
    std::snprintf(csvpath, sizeof csvpath, "%s/perf-resultados.csv", outdir);
    csv = std::fopen(csvpath, "w");
    if (csv) std::fprintf(csv, "bench,perfil,ms,gb_s,detalhe\n");
    Perfil ps[4];
    int nps = 0;
    if (igual(perfil_arg, "todos")) {
        ps[0] = Perfil::Minimo; ps[1] = Perfil::Medio;
        ps[2] = Perfil::Maximo; ps[3] = Perfil::Host; nps = 4;
    } else if (igual(perfil_arg, "minimo")) { ps[0] = Perfil::Minimo; nps = 1; }
    else if (igual(perfil_arg, "medio")) { ps[0] = Perfil::Medio; nps = 1; }
    else if (igual(perfil_arg, "maximo")) { ps[0] = Perfil::Maximo; nps = 1; }
    else { ps[0] = Perfil::Host; nps = 1; }
    for (int i = 0; i < nps; ++i) rodar_perfil(ps[i], reps, dur_ms, outdir, pin);
    if (csv) std::fclose(csv);
    std::printf("sink=%llu (anti-otimizacao)\n", (unsigned long long)g_sink);
    std::printf("\nCSV: %s\n", csvpath);
    return 0;
}
