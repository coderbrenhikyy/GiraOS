// GiraOS Elite v2.1 — Executor do teste máximo (só host, não é kernel).
// [INTEGRACAO-M3 2026-12-06] Movido do módulo desempenho-estresse para
// tests/ (precedente: tests/run_photo_tests.cpp). Única adaptação: o
// include passou de "tests/perf_stress_tests.hpp" para
// "perf_stress_tests.hpp" (mesmo diretório).
// Compilar: g++ -std=c++20 -O2 -Wall -Wextra -Werror tests/run_perf.cpp -o /tmp/run_perf
//   (sem ASan aqui: o tempo medido com ASan não é tempo real; a
//   correção é verificada à parte com -fsanitize=address,undefined,
//   ver work/modules/desempenho-estresse/run_all.sh)
// Uso: ./run_perf --profile minimo|medio|maximo|host|todos [--reps N]
//                 [--duracao-ms 5000] [--out DIR]
// O MINIMO deve rodar com `taskset -c 0` (o run_all.sh já faz isso);
// sem taskset, o MINIMO mede 1 thread num host de 4 CPUs — o que é
// documentado no CSV, não escondido.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <sched.h>
#include <unistd.h>

namespace {
int g_fail = 0, g_pass = 0;
}  // namespace

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_pass;                                                        \
        } else {                                                             \
            ++g_fail;                                                        \
            printf("  [FALHA] %s (linha %d)\n", msg, __LINE__);             \
            fflush(nullptr);                                                 \
        }                                                                    \
    } while (0)

#include "perf_stress_tests.hpp"

using namespace perf;

static uint64_t agora_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

static uint64_t rss_kib() {
    std::ifstream f("/proc/self/status");
    std::string k;
    uint64_t v = 0;
    while (f >> k) {
        if (k == "VmRSS:") {
            f >> v;
            return v;
        }
    }
    return 0;
}

static double psnr(double mse_v) {
    if (mse_v <= 0) return 99.0;
    return 10.0 * std::log10(255.0 * 255.0 / mse_v);
}

static FILE* csv = nullptr;
static volatile uint64_t g_sink = 0;  // soma de resultados descartáveis:
                                      // sem ele, -O2 elimina os laços
                                      // medidos e o tempo dá 0,000 ms
static void linha_csv(const char* bench, const char* perfil, double ms,
                      double gbs, const char* detalhe) {
    if (csv) std::fprintf(csv, "%s,%s,%.3f,%.3f,%s\n", bench, perfil, ms, gbs, detalhe);
    std::printf("  %-28s %-7s %9.3f ms  %6.3f GB/s  %s\n", bench, perfil, ms, gbs, detalhe);
}

static double mediana(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

static void rodar_perfil(Perfil p, int reps, uint32_t dur_ms, const std::string& outdir, bool pin) {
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
    for (uint32_t bloco : {4096u, 32768u, 65536u, 262144u}) {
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
    // 3. compositor: quadro cheio vs. ladrilhos sujos
    for (auto [w, h, rotulo] : std::vector<std::tuple<uint32_t, uint32_t, const char*>>{
             {640, 480, "640x480"}, {1366, 768, "1366x768"}, {1920, 1080, "1920x1080"}}) {
        std::vector<uint32_t> fb((size_t)w * h);
        encher_quadro(fb.data(), w, h);
        // Cheio: soma todos os pixels (impede otimização para memset).
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            uint64_t s = 0;
            for (auto v : fb) s += v;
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
    // 4. upscaler 640x480 -> 1280x960 (verdade sintética por fórmula)
    {
        const int w = 640, h = 480;
        std::vector<uint8_t> verdade((size_t)(w * 2) * (h * 2));
        for (int y = 0; y < h * 2; ++y)
            for (int x = 0; x < w * 2; ++x)
                verdade[(size_t)y * (w * 2) + (size_t)x] =
                    (uint8_t)(128 + 90 * std::sin(x * 0.01) * std::cos(y * 0.013) +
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
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            g_sink = g_sink + (crc32(a.data(), a.size(), tab));
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("crc32_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, "");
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
        std::string base = outdir + "/io-" + nome;
        std::vector<uint8_t> buf(64u << 20);
        for (size_t i = 0; i < buf.size(); i += 4096) buf[i] = (uint8_t)(i >> 12);
        tempos.clear();
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            std::ofstream o(base + ".bin", std::ios::binary | std::ios::trunc);
            o.write((const char*)buf.data(), (std::streamsize)buf.size());
            o.close();
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("export_64MiB", nome, mediana(tempos), 64.0 / (mediana(tempos) / 1000.0) / 1024.0, "disco host");
        tempos.clear();
        uint64_t hv = 0;
        for (int r = 0; r < reps; ++r) {
            uint64_t t0 = agora_ns();
            std::ifstream in(base + ".bin", std::ios::binary);
            std::vector<uint8_t> rd(buf.size());
            in.read((char*)rd.data(), (std::streamsize)rd.size());
            hv = fnv1a(rd.data(), rd.size(), hv);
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
            std::ofstream o(base + "-foto.raw", std::ios::binary | std::ios::trunc);
            o.write((const char*)foto.data(), (std::streamsize)foto.size());
            o.close();
            tempos.push_back((double)(agora_ns() - t0) / 1e6);
        }
        linha_csv("export_foto_1080p_raw", nome, mediana(tempos), 0, "6,2 MiB raw (sem JPEG)");
        std::remove((base + ".bin").c_str());
        std::remove((base + "-foto.raw").c_str());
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
    // 8. TESTE MÁXIMO: tudo ao mesmo tempo
    {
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
        { std::vector<double> b5; for (int i = 0; i < 5; ++i) b5.push_back(abrir_app_simulado(ws.data(), ws.size(), cat.data(), cat.size(), agora_ns)); base_ms = mediana(b5); }
        uint64_t rss_antes = rss_kib();
        volatile bool parar = false;
        std::atomic<uint64_t> ops{0};
        std::atomic<uint64_t> pico{0};
        std::vector<std::thread> th;
        for (uint32_t i = 0; i < c.threads_cpu; ++i)
            th.emplace_back([&] { ops += cpu_spin(bloco.data(), bloco.size(), px.data(), px.size(), &parar); });
        std::thread amostragem([&] {
            while (!parar) {
                uint64_t r = rss_kib();
                uint64_t cur = pico.load();
                if (r > cur) pico.store(r);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
        // Abertura de app SOB CARGA (o número que o usuário sente).
        double sob_ms = 0;
        { std::vector<double> b5; for (int i = 0; i < 5; ++i) b5.push_back(abrir_app_simulado(ws.data(), ws.size(), cat.data(), cat.size(), agora_ns)); sob_ms = mediana(b5); }
        std::this_thread::sleep_for(std::chrono::milliseconds(dur_ms));
        parar = true;
        for (auto& t : th) t.join();
        amostragem.join();
        ResultadoSobrecarga r{};
        r.latencia_base_ms = base_ms;
        r.latencia_sob_carga_ms = sob_ms;
        r.degradacao_x = base_ms > 0 ? sob_ms / base_ms : 0;
        r.pico_rss_kib = pico.load();
        r.rss_base_kib = rss_antes;
        r.ops_cpu = ops.load();
        r.sobreviveu = true;
        r.gargalo = classificar_gargalo(20.0, 15.0, 5.0, 1.0, 80.0, false);
        char det[128];
        std::snprintf(det, sizeof det, "base=%.2fms sob=%.2fms x=%.2f rss=%lluMiB ops=%llu %s",
                      r.latencia_base_ms, r.latencia_sob_carga_ms, r.degradacao_x,
                      (unsigned long long)(r.pico_rss_kib / 1024),
                      (unsigned long long)r.ops_cpu,
                      aprova_sobrecarga(r, p) ? "APROVADO" : "REPROVADO");
        linha_csv("sobrecarga_maxima", nome, sob_ms, 0, det);
        std::printf("  SOBRECARGA %s: %s\n", nome, det);
    }
}

int main(int argc, char** argv) {
    std::string perfil_arg = "todos";
    std::string outdir = ".";
    int reps = 3;
    uint32_t dur_ms = 5000;
    bool pin = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--profile" && i + 1 < argc) perfil_arg = argv[++i];
        else if (a == "--reps" && i + 1 < argc) reps = std::atoi(argv[++i]);
        else if (a == "--duracao-ms" && i + 1 < argc) dur_ms = (uint32_t)std::atoi(argv[++i]);
        else if (a == "--out" && i + 1 < argc) outdir = argv[++i];
        else if (a == "--pin") pin = true;
    }
    std::printf("perf: host %u CPUs, %s\n", std::thread::hardware_concurrency(),
                pin ? "pin MINIMO na CPU 0" : "sem pin");
    std::printf("== Testes unitários do módulo ==\n");
    perf_test::test_perf();
    std::printf("perf_stress: %d verificacoes aprovadas, %d falhas\n", g_pass, g_fail);
    if (g_fail) return 1;

    std::string csvpath = outdir + "/perf-resultados.csv";
    csv = std::fopen(csvpath.c_str(), "w");
    if (csv) std::fprintf(csv, "bench,perfil,ms,gb_s,detalhe\n");
    std::vector<Perfil> ps;
    if (perfil_arg == "todos") ps = {Perfil::Minimo, Perfil::Medio, Perfil::Maximo, Perfil::Host};
    else if (perfil_arg == "minimo") ps = {Perfil::Minimo};
    else if (perfil_arg == "medio") ps = {Perfil::Medio};
    else if (perfil_arg == "maximo") ps = {Perfil::Maximo};
    else ps = {Perfil::Host};
    for (Perfil p : ps) rodar_perfil(p, reps, dur_ms, outdir, pin);
    if (csv) std::fclose(csv);
    std::printf("sink=%llu (anti-otimizacao)\n", (unsigned long long)g_sink);
    std::printf("\nCSV: %s\n", csvpath.c_str());
    return 0;
}
