// GiraOS Elite v2.1 — Perfis de dispositivo, orçamentos e degradação
// adaptativa (módulo desempenho-estresse, novo).
//
// O que faltava nos 5 módulos anteriores: nenhum deles definia o que é
// "mínimo" e "máximo" para o GiraOS, nem um orçamento de tempo por
// recurso, nem uma política de degradação quando o orçamento estoura.
// Sem isso, "rápido" e "lento" são impressões — este header fixa os
// números. É código freestanding (só <cstdint>/<cstddef>), sem alocação.
//
// Perfis (fixos, documentados — não são detecção automática; a detecção
// real vive em arch/cache_topo.hpp e arch/cpu.hpp do módulo cache-cpu):
//   MINIMO: 1 CPU, 512 MiB RAM, sem GPU, 640x480, disco 8 GiB
//   MEDIO:  2 CPU, 2 GiB RAM, VirtIO-GPU, 1366x768, disco 32 GiB
//   MAXIMO: 4 CPU, 8 GiB RAM, VirtIO-GPU, 1920x1080, disco 128 GiB
//   HOST:   preenchido pelo harness com o host real (não é um perfil
//           de produto; serve só para comparar o simulador com a máquina
//           onde o teste roda).
//
// Orçamentos (valores-alvo, não promessas): quadro 16,7 ms (60 fps),
// abertura de app 300 ms no MAXIMO / 800 ms no MINIMO, boot do
// simulador 5 s. Tudo acima disso é gargalo, não "lentidão aceitável".
#pragma once
#include "../include/types.hpp"  // [INTEGRACAO-M3/fusao] tipos do projeto, nao <cstdint>/<cstddef> (conflito long vs long long com include/types.hpp, como em kernel/media/ed_math.hpp)

namespace perf {

// ---------------------------------------------------------------- perfis
enum class Perfil : uint8_t { Minimo = 0, Medio = 1, Maximo = 2, Host = 3 };

struct PerfilHW {
    const char* nome;       // "MINIMO" / "MEDIO" / "MAXIMO" / "HOST"
    const char* descricao;  // em pt-BR, para o painel `perf`
    uint32_t cpus;          // CPUs utilizáveis
    uint32_t ram_mib;       // RAM total
    uint32_t ram_util_mib;  // RAM que o SO pode usar para apps (reserva do SO)
    bool gpu;               // VirtIO-GPU presente (nunca GPU nativa aqui)
    uint32_t largura;       // resolução do desktop
    uint32_t altura;
    uint32_t disco_mib;     // disco disponível
    uint32_t apps_max;      // apps abertos ao mesmo tempo sem degradar
};

inline const PerfilHW& perfil_hw(Perfil p) {
    static const PerfilHW kMinimo{"MINIMO", "1 CPU, 512 MiB, sem GPU, 640x480",
                                  1, 512, 384, false, 640, 480, 8192, 3};
    static const PerfilHW kMedioObj{
        "MEDIO", "2 CPU, 2 GiB, VirtIO-GPU, 1366x768", 2, 2048, 1792, true,
        1366, 768, 32768, 6};
    static const PerfilHW kMaximoObj{
        "MAXIMO", "4 CPU, 8 GiB, VirtIO-GPU, 1920x1080", 4, 8192, 7680, true,
        1920, 1080, 131072, 12};
    // HOST é preenchido pelo harness (run_perf.cpp); aqui fica o teto.
    static const PerfilHW kHostObj{
        "HOST", "host real do teste (ver run_perf)", 4, 7934, 7000, false,
        1920, 1080, 151552, 12};
    switch (p) {
        case Perfil::Minimo: return kMinimo;
        case Perfil::Medio: return kMedioObj;
        case Perfil::Maximo: return kMaximoObj;
        default: return kHostObj;
    }
}

inline const char* perfil_nome(Perfil p) {
    switch (p) {
        case Perfil::Minimo: return "MINIMO";
        case Perfil::Medio: return "MEDIO";
        case Perfil::Maximo: return "MAXIMO";
        default: return "HOST";
    }
}

// -------------------------------------------------------------- orçamentos
struct Orcamento {
    double boot_sim_s;        // simulador host até o primeiro quadro
    double app_abertura_ms;   // abrir um app (média)
    double quadro_ms;         // 60 fps = 16,7 ms
    double export_foto_ms;    // exportar foto 1920x1080 (JPEG)
    double import_foto_ms;    // importar foto 1920x1080
    double export_video_s;    // exportar 10 s de vídeo 1080p (referência)
    double import_video_s;    // importar 10 s de vídeo 1080p
    double export_doc_ms;     // exportar documento/mídia 10 MiB
};

inline Orcamento orcamento(Perfil p) {
    // O MINIMO tem orçamento 2,5x mais folgado que o MAXIMO: ele tem
    // 1/4 das CPUs e 1/16 da RAM, então exigir o mesmo tempo seria
    // desonesto. O que não muda é o quadro: 16,7 ms é o alvo em todos,
    // e o MINIMO o atinge degradando (ver Degradador), não varrendo.
    switch (p) {
        case Perfil::Minimo:
            return Orcamento{8.0, 800.0, 16.7, 900.0, 700.0, 25.0, 12.0, 400.0};
        case Perfil::Medio:
            return Orcamento{6.0, 500.0, 16.7, 500.0, 400.0, 15.0, 8.0, 250.0};
        case Perfil::Maximo:
            return Orcamento{5.0, 300.0, 16.7, 300.0, 250.0, 10.0, 5.0, 150.0};
        default:
            return Orcamento{5.0, 300.0, 16.7, 300.0, 250.0, 10.0, 5.0, 150.0};
    }
}

// --------------------------------------------------------------- gargalos
enum class Gargalo : uint8_t {
    Nenhum = 0, Cpu, Memoria, Disco, Gpu, Rede, Cache, FilaEntrada
};

inline const char* gargalo_nome(Gargalo g) {
    switch (g) {
        case Gargalo::Cpu: return "CPU";
        case Gargalo::Memoria: return "MEMORIA";
        case Gargalo::Disco: return "DISCO";
        case Gargalo::Gpu: return "GPU/COMPOSITOR";
        case Gargalo::Rede: return "REDE";
        case Gargalo::Cache: return "CACHE";
        case Gargalo::FilaEntrada: return "FILA DE ENTRADA";
        default: return "NENHUM";
    }
}

// Classifica o gargalo dominante de um quadro a partir de medidas.
// Regra (ordem importa): fila de entrada travada > memória > disco >
// GPU > CPU > cache. Limiares em ms por quadro, salvo memória (%).
inline Gargalo classificar_gargalo(double quadro_ms, double cpu_ms,
                                   double gpu_ms, double io_ms,
                                   double mem_util_pct, bool fila_travada) {
    if (fila_travada) return Gargalo::FilaEntrada;
    if (mem_util_pct >= 95.0) return Gargalo::Memoria;
    if (io_ms > quadro_ms * 0.5 && io_ms > 8.0) return Gargalo::Disco;
    if (gpu_ms > quadro_ms * 0.6 && gpu_ms > 10.0) return Gargalo::Gpu;
    if (cpu_ms > quadro_ms * 0.7 && cpu_ms > 11.0) return Gargalo::Cpu;
    if (quadro_ms > 16.7 && cpu_ms < 5.0 && gpu_ms < 5.0) return Gargalo::Cache;
    return Gargalo::Nenhum;
}

// ------------------------------------------------------------ degradação
// Tier 0 = qualidade total; 1 = ladrilhos pela metade; 2 = proxies e
// sem blur; 3 = quadro estático (só redesenha o que mudou).
// O degradador só desce de tier e só sobe depois de 60 quadros bons
// seguidos — subir e descer a cada quadro é pior que ficar no tier 2.
struct Degradador {
    int tier = 0;
    int quadros_bons = 0;

    int observar(double quadro_ms) {
        if (quadro_ms > 16.7) {
            quadros_bons = 0;
            if (tier < 3) ++tier;
        } else if (quadro_ms < 8.0) {
            if (++quadros_bons >= 60 && tier > 0) {
                --tier;
                quadros_bons = 0;
            }
        } else {
            quadros_bons = 0;
        }
        return tier;
    }
    // Fator de trabalho do compositor por tier (1,0 = tudo).
    static double fator_trabalho(int tier) {
        switch (tier) {
            case 0: return 1.0;
            case 1: return 0.5;
            case 2: return 0.25;
            default: return 0.05;
        }
    }
};

// Tamanho de bloco de cópia derivado da L2 (módulo cache-cpu):
// L2/4, limitado a [4 KiB, 64 KiB]; 32 KiB sem L2 detectada.
inline uint32_t bloco_copia_bytes(uint32_t l2_kib) {
    if (l2_kib == 0) return 32768;
    uint32_t b = l2_kib * 1024 / 4;
    if (b < 4096) b = 4096;
    if (b > 65536) b = 65536;
    return b;
}

// Apps que cabem no perfil antes de degradar (regra honesta: cada app
// típico reserva ~128 MiB no MAXIMO, ~96 MiB no MEDIO, ~64 MiB no MINIMO).
inline uint32_t apps_que_cabem(Perfil p) { return perfil_hw(p).apps_max; }

}  // namespace perf
