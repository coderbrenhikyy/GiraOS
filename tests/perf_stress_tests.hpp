// GiraOS Elite v2.1 — Testes do módulo desempenho-estresse.
// Estilo host_sim: CHECK(msg) e contadores g_pass/g_fail definidos
// pelo executor (run_perf.cpp). Só host, não é código do kernel.
// Compilar com -Wall -Wextra -Werror -fsanitize=address,undefined.
#pragma once
#include "../include/types.hpp"  // [INTEGRACAO-M3/fusao] ver kernel/perf_profiler.hpp

#include "../kernel/perf_bench.hpp"
#include "../kernel/perf_overload.hpp"
#include "../kernel/perf_profiler.hpp"
#include "../ui/perf_panel.hpp"

namespace perf_test {

inline uint64_t relogio_teste() {
    static uint64_t t = 1000;
    t += 100;
    return t;
}

inline void test_perf() {
    using namespace perf;
    // Perfis ordenados.
    CHECK(perfil_hw(Perfil::Minimo).cpus == 1, "minimo tem 1 CPU");
    CHECK(perfil_hw(Perfil::Minimo).ram_mib == 512, "minimo tem 512 MiB");
    CHECK(perfil_hw(Perfil::Medio).cpus == 2, "medio tem 2 CPU");
    CHECK(perfil_hw(Perfil::Maximo).cpus == 4, "maximo tem 4 CPU");
    CHECK(perfil_hw(Perfil::Minimo).ram_mib < perfil_hw(Perfil::Medio).ram_mib,
          "ram cresce com o perfil");
    CHECK(perfil_hw(Perfil::Medio).ram_mib < perfil_hw(Perfil::Maximo).ram_mib,
          "ram cresce com o perfil 2");
    CHECK(!perfil_hw(Perfil::Minimo).gpu, "minimo sem GPU");
    CHECK(perfil_hw(Perfil::Maximo).gpu, "maximo com VirtIO-GPU");
    CHECK(apps_que_cabem(Perfil::Minimo) == 3, "minimo cabe 3 apps");
    CHECK(apps_que_cabem(Perfil::Maximo) == 12, "maximo cabe 12 apps");

    // Orçamentos: quadro igual em todos, resto mais folgado no minimo.
    CHECK(orcamento(Perfil::Minimo).quadro_ms == 16.7, "quadro 16.7 ms");
    CHECK(orcamento(Perfil::Minimo).app_abertura_ms >
              orcamento(Perfil::Maximo).app_abertura_ms,
          "minimo tem orcamento de app mais folgado");
    CHECK(orcamento(Perfil::Minimo).export_foto_ms >
              orcamento(Perfil::Maximo).export_foto_ms,
          "minimo tem orcamento de export mais folgado");

    // Bloco de cópia derivado da L2.
    CHECK(bloco_copia_bytes(0) == 32768, "sem L2: bloco 32 KiB");
    CHECK(bloco_copia_bytes(256) == 65536, "L2 256 KiB: bloco 64 KiB (teto)");
    CHECK(bloco_copia_bytes(1024) == 65536, "L2 1 MiB: bloco 64 KiB (teto)");
    CHECK(bloco_copia_bytes(16) == 4096, "L2 16 KiB: bloco 4 KiB (piso)");
    CHECK(bloco_copia_bytes(128) == 32768, "L2 128 KiB: bloco 32 KiB");

    // Degradador: sobe no estouro, só desce após 60 quadros bons.
    {
        Degradador d;
        CHECK(d.observar(20.0) == 1, "quadro 20 ms sobe para tier 1");
        CHECK(d.observar(20.0) == 2, "quadro 20 ms sobe para tier 2");
        for (int i = 0; i < 59; ++i) CHECK(d.observar(5.0) == 2, "nao desce antes de 60 bons");
        CHECK(d.observar(5.0) == 1, "desce apos 60 quadros bons");
        CHECK(Degradador::fator_trabalho(0) == 1.0, "tier 0 trabalha 100%");
        CHECK(Degradador::fator_trabalho(3) == 0.05, "tier 3 trabalha 5%");
    }

    // Classificação de gargalo.
    CHECK(classificar_gargalo(20, 5, 5, 1, 50, true) == Gargalo::FilaEntrada,
          "fila travada domina");
    CHECK(classificar_gargalo(20, 5, 5, 1, 96, false) == Gargalo::Memoria,
          "memoria 96% domina");
    CHECK(classificar_gargalo(20, 5, 5, 12, 50, false) == Gargalo::Disco,
          "io 12 ms domina");
    CHECK(classificar_gargalo(20, 5, 15, 1, 50, false) == Gargalo::Gpu,
          "gpu 15 ms domina");
    CHECK(classificar_gargalo(20, 15, 5, 1, 50, false) == Gargalo::Cpu,
          "cpu 15 ms domina");
    CHECK(classificar_gargalo(20, 2, 2, 1, 50, false) == Gargalo::Cache,
          "quadro lento sem cpu/gpu = cache");
    CHECK(classificar_gargalo(10, 5, 5, 1, 50, false) == Gargalo::Nenhum,
          "quadro dentro do orcamento = nenhum gargalo");

    // Compositor: sujo < cheio; cheio == cheio; >4096 ladrilhos = cheio.
    {
        Retangulo pequeno{100, 100, 300, 200};
        uint64_t cheio = present_linear_pixels(1920, 1080);
        uint64_t sujo = present_dirty_tiles_pixels(1920, 1080, 64, 32, &pequeno, 1);
        CHECK(sujo < cheio, "retangulo pequeno toca menos que o quadro");
        CHECK(sujo > 0, "retangulo pequeno toca alguma coisa");
        Retangulo tudo{0, 0, 1920, 1080};
        CHECK(present_dirty_tiles_pixels(1920, 1080, 64, 32, &tudo, 1) == cheio,
              "retangulo total toca o quadro inteiro");
        CHECK(present_dirty_tiles_pixels(7680, 4320, 64, 32, &pequeno, 1) == present_linear_pixels(7680, 4320),
              "8K tem mais de 4096 ladrilhos: caminho rapido recusado");
    }

    // Upscaler: no gradiente suave, cúbico <= bilinear em MSE.
    {
        const int w = 64, h = 64;
        uint8_t src[64 * 64];
        uint8_t verdade[128 * 128];
        uint8_t out_b[128 * 128];
        uint8_t out_c[128 * 128];
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
                verdade[(size_t)y * 128 + (size_t)x] =
                    (uint8_t)(128 + 100 * ((x * 3 + y * 2) % 64) / 64);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                src[(size_t)y * 64 + (size_t)x] =
                    (uint8_t)((verdade[(size_t)(y * 2) * 128 + (size_t)(x * 2)] +
                               verdade[(size_t)(y * 2) * 128 + (size_t)(x * 2 + 1)]) /
                              2);
        upscale_bilinear2(src, w, h, out_b);
        upscale_cubico2(src, w, h, out_c);
        double mb = mse(out_b, verdade, 128 * 128);
        double mc = mse(out_c, verdade, 128 * 128);
        CHECK(mc <= mb + 1.0, "cubico nao pior que bilinear no gradiente suave");
        CHECK(mse(verdade, verdade, 128 * 128) == 0.0, "mse zero para imagens iguais");
    }

    // ACES: 0->0, monotônico, 1 -> ~0.8.
    {
        float a0 = aces_fit(0.0f);
        float a1 = aces_fit(1.0f);
        float a2 = aces_fit(2.0f);
        CHECK(a0 == 0.0f, "aces(0)=0");
        CHECK(a1 > 0.7f && a1 < 0.9f, "aces(1) ~0.8");
        CHECK(a2 > a1, "aces monotônico");
    }

    // Hash: CRC32 do vetor conhecido, FNV determinístico.
    {
        uint32_t t[256];
        crc32_tabela(t);
        const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        CHECK(crc32(v, 9, t) == 0xCBF43926u, "crc32('123456789')=0xCBF43926");
        CHECK(fnv1a(v, 9, 1469598103934665603ull) ==
                  fnv1a(v, 9, 1469598103934665603ull),
              "fnv determinístico");
    }

    // Sobrecarga: critérios de aprovação.
    {
        ResultadoSobrecarga ok{};
        ok.sobreviveu = true;
        ok.degradacao_x = 2.0;
        ok.pico_rss_kib = 100 * 1024;
        CHECK(aprova_sobrecarga(ok, Perfil::Maximo), "sobrecarga boa aprova no maximo");
        ResultadoSobrecarga ruim = ok;
        ruim.sobreviveu = false;
        CHECK(!aprova_sobrecarga(ruim, Perfil::Maximo), "crash reprova");
        ruim = ok;
        ruim.degradacao_x = 6.0;
        CHECK(!aprova_sobrecarga(ruim, Perfil::Minimo), "degradacao 6x reprova no minimo");
        CHECK(aprova_sobrecarga(ok, Perfil::Minimo), "degradacao 2x aprova no minimo");
        ruim = ok;
        ruim.pico_rss_kib = 2000 * 1024;
        CHECK(!aprova_sobrecarga(ruim, Perfil::Maximo), "rss acima do teto reprova");
    }

    // Carga por perfil e abertura simulada.
    {
        CHECK(carga_por_perfil(Perfil::Minimo).threads_cpu == 1, "minimo 1 thread cpu");
        CHECK(carga_por_perfil(Perfil::Maximo).threads_cpu == 4, "maximo 4 threads cpu");
        uint8_t ws[8192];
        uint8_t cat[256];
        for (int i = 0; i < 256; ++i) cat[i] = (uint8_t)i;
        double ms = abrir_app_simulado(ws, sizeof ws, cat, sizeof cat, relogio_teste);
        CHECK(ms >= 0.0, "abertura simulada mede >= 0");
    }

    // [INTEGRACAO-M3] valor negativo = "n/d" (sem medicao ao vivo).
    {
        char buf2[512];
        size_t n2 = format_painel(buf2, sizeof buf2, Perfil::Maximo, -1.0, -1.0,
                                  Gargalo::Nenhum);
        CHECK(n2 > 0 && n2 < sizeof buf2, "painel n/d cabe no buffer");
        bool achou_nd = false;
        for (size_t i = 0; i + 2 < n2; ++i)
            if (buf2[i] == 'n' && buf2[i + 1] == '/' && buf2[i + 2] == 'd')
                achou_nd = true;
        CHECK(achou_nd, "painel mostra n/d sem medicao");
    }
    // Painel: escreve texto em pt-BR, sem estourar o buffer.
    {
        char buf[512];
        size_t n = format_painel(buf, sizeof buf, Perfil::Minimo, 12.0, 500.0,
                                 Gargalo::Nenhum);
        CHECK(n > 0 && n < sizeof buf, "painel escreve e cabe no buffer");
        CHECK(buf[0] == 'P', "painel comeca com Perfil");
    }
}

}  // namespace perf_test
