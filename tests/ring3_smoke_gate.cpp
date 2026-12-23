// GiraOS Elite v4.5 — Gate host verify-ring3-smoke (frente P-RING3-1).
//
// Um unico comando: `make verify-ring3-smoke` (ou `make test-ring3-smoke`
// so para este binario). Estilo verify-giralink: g++ host com
// ASan+UBSan, -Wall -Wextra -Werror, saida PASS=n FAIL=0.
//
// O que este gate prova (ANALISE.md §8.1 + RELATORIO-CORRECAO.md):
//   1. ELF minimo x86_64 valido (build + .rodata "GiraOS Ring3 OK\n" + W^X).
//   2. ELF minimo ARM64 valido (build + .rodata "GiraOS EL0 OK\n" + W^X,
//      com as constantes de namespace e tamanho exato, P2-2 hon.).
//   3. create_from_elf64 + handle_syscall WRITE/EXIT no host.
//   4. Callback de producao espelha os bytes do WRITE (byte a byte).
//   5. Termino com exit 0 imprime exatamente uma linha com exit=0 (e nenhuma
//      linha com exit=0 quando o exit != 0 ou ha morte por falta).
//   6. Entrada de syscall x86_64 simulada chega ao handle_syscall.
//   7. Roteamento SVC ARM64 simulado chega ao handle_syscall; svc #0x22
//      (arch_yield) continua fora do roteamento; a DECISAO REAL de
//      producao (route_production_svc, P0-1 hon.) e testada — nao so o
//      predicado auxiliar.
//   8. Lancador, com as entradas stubadas, constroi + cria + entra e registra
//      a linha de termino (x86_64 e ARM64).
//   9. Falha simulada em cada sub-passo -> motivo na serial, sem panico.
//  10. Regex do runbook 70 (ancorado na linha do lancador, P2-7 seg), filtro
//      #GP ancorado, FATAL ARM64 ampliado e marcador com 1 ocorrencia.
//  11. Espelho Ring 3 (P0-1 seg): mirror_process_pages espelha exatamente
//      as paginas do processo (sem a guarda) num VmmSpace modelo da raiz
//      do kernel, com permissoes de supervisor; o desespelho as remove.
//  12. ELR do SVC (P0-2 seg): dispatch_el0_svc avanca tf.elr_el1 += 4.
//  13. Caminho de volta por falta (P1-3 seg): note_first_process_fault
//      marca KILLED e a linha "morto por falta" sai (sem "exit=").
//  14. Watchdog (P1-1 hon.): 10 s sem EXIT -> KILLED (TIMEOUT) + linha.
//  15. Pilha de syscall alinhada (P1-2 seg): o asm real do tratador LSTAR
//      tem 16 pushes antes do `call` (RSP%16==8 no callee) + pops que
//      batem; RCX validado e R11 sanitizado antes do sysretq.
//  16. Entradas adversariais (P1-4 seg): WRITE com len/ponteiro invalido,
//      fd invalido, duplo EXIT, WRITE apos EXIT, teto do espelho (P1-5),
//      NUL no stdout (P2-6) e validacao do quadro (P2-5).
//  17. Slots da PTE anterior (P1-1 seg, rodada de correcoes): o espelho
//      guarda a PTE anterior e o desespelho a restaura (em vez de zerar
//      o leaf); tabela cheia falha fechada; restore sem slot nao toca nada.
//  18. Limpeza do espelho parcial (P1-2 seg, rodada de correcoes):
//      mirror_for_launch desfaz o espelho parcial quando o mapa falha no
//      meio (MIRROR_FAILED), antes do destroy; sem a limpeza, restariam
//      entradas U/S=1 para fisicos liberados.
//  19. (Makefile) make verify-fase2 + fase1_ring3_el0 + fase1_process_elf +
//      fase1_e2e continuam verdes; `make all` inclui verify-ring3-smoke e
//      o workflow o roda num passo proprio (P1-4 seg).
//
// O que o gate NAO pode provar (ANALISE.md §8.1/§9 — so o CI/QEMU prova):
//   - que Ring 3 / EL0 realmente entram no QEMU (sem QEMU/OVMF/AAVMF aqui);
//   - que o `syscall`/`svc` real chega ao tratador;
//   - que o processo sobrevive a troca de CR3/TTBR0 no hardware (o check 11
//     prova o ALGORITMO do espelho num modelo; o espelho real na g_pml4 e
//     a funcao gira_ring3_mirror_page, so o CI/QEMU prova);
//   - que a fiacao bare-metal do save/restore (check 17) nas funcoes
//     gira_ring3_mirror_page/unmirror_page (leaf_4k/invlpg na g_pml4 real)
//     restaura o identidade no boot — o gate prova a unidade de slots, nao
//     as funcoes bare-metal (invlpg nao executa em userspace);
//   - que o caminho MIRROR_FAILED do lancador (check 18) desfaz o espelho
//     parcial com as funcoes bare-metal reais — o gate prova o helper
//     mirror_for_launch com o modelo; a chamada no launch_first_process
//     (sob GIRAOS_BARE_METAL) e o leaf real na g_pml4 so o CI/QEMU provam;
//   - que o ASM AArch64 de save/restore monta (sem assembler AArch64 aqui);
//   - que o desktop sobe junto; que o W^X do job 1 passa.
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>

#include "kernel/pmm.hpp"
#include "kernel/page_fault.hpp"
#include "kernel/process.hpp"
#include "kernel/ring3_launch.hpp"
#include "arch/x86_64/ring3_x86.hpp"
#include "arch/arm64/el0_arm64.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

// Captura do sink serial de producao (no lugar de hal::serial_write).
char g_capture[8192]{};  // 4096 (teto do espelho) + aviso + folga (check 16)
size_t g_capture_len = 0;

void capture_sink(const char* str) {
    if (str == nullptr) return;
    const size_t n = std::strlen(str);
    const size_t room = sizeof(g_capture) - 1u - g_capture_len;
    const size_t take = (n < room) ? n : room;
    std::memcpy(g_capture + g_capture_len, str, take);
    g_capture_len += take;
    g_capture[g_capture_len] = '\0';
}

void capture_reset() {
    g_capture_len = 0;
    g_capture[0] = '\0';
}

bool capture_contains(const char* needle) {
    return std::strstr(g_capture, needle) != nullptr;
}

size_t capture_count(const char* needle) {
    size_t n = 0;
    const char* p = g_capture;
    const size_t nlen = std::strlen(needle);
    while ((p = std::strstr(p, needle)) != nullptr) {
        ++n;
        p += nlen;
    }
    return n;
}

uint64_t g_mock_ms = 0;
uint64_t mock_clock_ms() { return g_mock_ms; }

// Stub de entrada x86_64 (host): simula o payload do ELF minimo — WRITE
// (fd=1, 0x401000, 16) + EXIT(0) — pelo proprio despachante, o mesmo que o
// tratador LSTAR chamaria em bare metal.
void sim_enter_x86(void* /*ctx*/, uint32_t pid, uint64_t /*root*/, uint64_t /*entry*/,
                   uint64_t /*stack_top*/) {
    bool exited = false;
    ring3::simulate_x86_syscall_entry(pid, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL, &exited);
    ring3::simulate_x86_syscall_entry(pid, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL, &exited);
}

// Stub de entrada ARM64 (host): idem, via frames SVC fabricados.
void sim_enter_arm64(void* /*ctx*/, uint32_t pid, uint64_t /*root*/, uint64_t /*entry*/,
                     uint64_t /*stack_top*/) {
    el0_arm64::El0TrapFrame tf{};
    tf.x[8] = GIRA_SYS_WRITE;
    tf.x[0] = 1ULL;
    tf.x[1] = 0x401000ULL;
    tf.x[2] = 14ULL;
    bool exited = false;
    ring3::dispatch_el0_svc(pid, tf, &exited);
    el0_arm64::El0TrapFrame tf_exit{};
    tf_exit.x[8] = GIRA_SYS_EXIT;
    tf_exit.x[0] = 0ULL;
    ring3::dispatch_el0_svc(pid, tf_exit, &exited);
}

// Stub que so faz WRITE (nunca EXIT): processo que fica vivo para o
// teste do watchdog (check 14).
void sim_enter_noexit_x86(void* /*ctx*/, uint32_t pid, uint64_t /*root*/, uint64_t /*entry*/,
                          uint64_t /*stack_top*/) {
    bool exited = false;
    ring3::simulate_x86_syscall_entry(pid, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL, &exited);
}

#if defined(__x86_64__)
// Volta do save com 1 apos o restore (o mecanismo do caminho de volta).
// O marcador e global: locais modificados entre save e restore voltariam
// aos valores do save (disciplina setjmp — ver ring3_launch.hpp).
int g_roundtrip_marker = 0;
__attribute__((noinline)) int save_restore_roundtrip() {
    static ring3::LauncherContext ctx{};
    uint64_t caller_rsp = 0;
    asm volatile("movq %%rsp, %0" : "=r"(caller_rsp));
    const int resumed = ring3::save_launcher_context(&ctx, caller_rsp);
    if (resumed != 0) {
        return 7;
    }
    g_roundtrip_marker = 42;
    ring3::restore_launcher_context(&ctx);
}

// Salva o contexto GLOBAL do lancador e chama o caminho de morte por
// sysret invalido (P2-1): gira_ring3_kill_bad_sysret marca KILLED e
// restaura — a funcao volta do save com 1. Devolve 99 nesse caso.
__attribute__((noinline)) int save_then_kill_bad_sysret() {
    uint64_t caller_rsp = 0;
    asm volatile("movq %%rsp, %0" : "=r"(caller_rsp));
    const int resumed = ring3::save_launcher_context(&ring3::g_launcher_ctx, caller_rsp);
    if (resumed != 0) {
        return 99;
    }
    ring3::gira_ring3_kill_bad_sysret();  // [[noreturn]] via restore
}
#endif

// Arena real de 2 MiB (512 frames de 4 KiB) para o PMM, como em
// tests/fase1_process_elf_test.cpp.
constexpr size_t kArenaFrames = 512u;
constexpr size_t kArenaBytes = kArenaFrames * pmm::PAGE_SIZE;
alignas(4096) static uint8_t g_ram_arena[kArenaBytes];

struct GateEnv {
    pmm::PhysicalMemoryManager pmm_mgr{};
    proc::ProcessTable table{};

    bool init() {
        std::memset(g_ram_arena, 0xA5, sizeof(g_ram_arena));
        if (!pmm_mgr.init_raw(0x10000000ULL, kArenaBytes, g_ram_arena)) return false;
        table.init(&pmm_mgr);
        return true;
    }
};

} // namespace

int main() {
    std::printf("=== GiraOS verify-ring3-smoke (gate host P-RING3-1) ===\n");

    GateEnv env{};
    check(env.init(), "PMM inicializado com arena real de 2 MiB");

    // ------------------------------------------------------------------
    // Check 1 — ELF minimo x86_64 valido
    // ------------------------------------------------------------------
    uint8_t elf_x86[16384]{};
    const size_t elf_x86_len = ring3_x86::build_minimal_x86_elf64(elf_x86, sizeof(elf_x86));
    check(elf_x86_len == ring3_x86::MINIMAL_ELF_TOTAL_SIZE && elf_x86_len > 0u,
          "check 1: build_minimal_x86_elf64 gerou ELF64 valido");
    check(std::memcmp(elf_x86 + ring3_x86::MINIMAL_ELF_RODATA_OFF, "GiraOS Ring3 OK\n",
                      ring3_x86::MINIMAL_ELF_MSG_LEN) == 0,
          "check 1: .rodata contem \"GiraOS Ring3 OK\\n\" (16 bytes)");
    uint32_t pid_x86 = 0u;
    check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_x86) ==
              proc::ProcErr::OK && pid_x86 != 0u,
          "check 1: create_from_elf64 carrega ELF64 x86_64");
    check(env.table.verify_process_wx(pid_x86),
          "check 1: processo x86_64 com invariante W^X");

    // ------------------------------------------------------------------
    // Check 2 — ELF minimo ARM64 valido
    // ------------------------------------------------------------------
    uint8_t elf_arm[16384]{};
    const size_t elf_arm_len = el0_arm64::build_minimal_arm64_elf64(elf_arm, sizeof(elf_arm));
    // [P2-2 hon] Tamanho exato e offset da .rodata via constantes de
    // namespace (o gate antigo usava 0x2000 literal, sem provar que o
    // codigo a respeita).
    check(elf_arm_len == el0_arm64::MINIMAL_ELF_TOTAL_SIZE && elf_arm_len > 0u,
          "check 2: build_minimal_arm64_elf64 gerou ELF64 com tamanho = MINIMAL_ELF_TOTAL_SIZE");
    check(std::memcmp(elf_arm + el0_arm64::MINIMAL_ELF_RODATA_OFF, "GiraOS EL0 OK\n",
                      el0_arm64::MINIMAL_ELF_MSG_LEN) == 0,
          "check 2: .rodata contem \"GiraOS EL0 OK\\n\" (14 bytes) em MINIMAL_ELF_RODATA_OFF");
    uint32_t pid_arm = 0u;
    check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pid_arm) ==
              proc::ProcErr::OK && pid_arm != 0u,
          "check 2: create_from_elf64 carrega ELF64 ARM64");
    check(env.table.verify_process_wx(pid_arm),
          "check 2: processo ARM64 com invariante W^X");

    // ------------------------------------------------------------------
    // Check 3 — handle_syscall WRITE/EXIT no host
    // ------------------------------------------------------------------
    const int64_t wr_x86 = env.table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL);
    check(wr_x86 == 16, "check 3: GIRA_SYS_WRITE x86_64 retorna 16 bytes");
    const int64_t wr_arm = env.table.handle_syscall(pid_arm, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 14ULL);
    check(wr_arm == 14, "check 3: GIRA_SYS_WRITE ARM64 retorna 14 bytes");
    check(env.table.handle_syscall(pid_x86, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
          "check 3: GIRA_SYS_EXIT x86_64 retorna GIRA_OK");
    proc::ProcessTable::ProcessSnapshot snap{};
    check(env.table.get_snapshot(pid_x86, snap) && snap.state == proc::State::EXITED &&
              snap.exit_code == 0,
          "check 3: processo x86_64 em EXITED com exit_code == 0");
    check(env.table.handle_syscall(pid_arm, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
          "check 3: GIRA_SYS_EXIT ARM64 retorna GIRA_OK");
    check(env.table.get_snapshot(pid_arm, snap) && snap.state == proc::State::EXITED &&
              snap.exit_code == 0,
          "check 3: processo ARM64 em EXITED com exit_code == 0");

    // ------------------------------------------------------------------
    // Check 4 — callback de producao espelha os bytes do WRITE
    // ------------------------------------------------------------------
    // Re-inicializa a tabela exatamente como kernel_init faz no Passo 1
    // (callback de producao + relogio) e registra o sink de captura.
    capture_reset();
    ring3::reset_state_for_test();
    env.table.init(&env.pmm_mgr, ring3::serial_mirror_write_cb, nullptr, mock_clock_ms);
    ring3::register_process_table(&env.table, capture_sink);
    uint32_t pid_mirror_x86 = 0u;
    uint32_t pid_mirror_arm = 0u;
    check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_mirror_x86) ==
              proc::ProcErr::OK,
          "check 4: create_from_elf64 x86_64 para o teste de espelho");
    check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pid_mirror_arm) ==
              proc::ProcErr::OK,
          "check 4: create_from_elf64 ARM64 para o teste de espelho");
    check(env.table.handle_syscall(pid_mirror_x86, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL) == 16,
          "check 4: WRITE x86_64 retorna 16");
    check(g_capture_len == 16u &&
              std::memcmp(g_capture, "GiraOS Ring3 OK\n", 16u) == 0,
          "check 4: callback de producao espelha \"GiraOS Ring3 OK\\n\" byte a byte");
    capture_reset();
    check(env.table.handle_syscall(pid_mirror_arm, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 14ULL) == 14,
          "check 4: WRITE ARM64 retorna 14");
    check(g_capture_len == 14u &&
              std::memcmp(g_capture, "GiraOS EL0 OK\n", 14u) == 0,
          "check 4: callback de producao espelha \"GiraOS EL0 OK\\n\" byte a byte");
    // Callback direto com 100 bytes (mais que o bloco de 64): nada se perde
    // nem se reordena no fracionamento em blocos NUL-terminados.
    {
        uint8_t big[100];
        for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>('A' + (i % 26));
        capture_reset();
        ring3::serial_mirror_write_cb(nullptr, pid_mirror_x86, 1u, big, sizeof(big));
        bool big_ok = (g_capture_len == sizeof(big));
        for (size_t i = 0; big_ok && i < sizeof(big); ++i) {
            big_ok = (static_cast<uint8_t>(g_capture[i]) == big[i]);
        }
        check(big_ok, "check 4: callback direto com 100 bytes preserva ordem e conteudo");
    }

    // ------------------------------------------------------------------
    // Check 5 — linha de termino: so uma linha, so com exit real
    // ------------------------------------------------------------------
    // (a) exit 0 -> exatamente uma linha contendo exit=0; segunda chamada
    //     nao imprime de novo.
    {
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pid_mirror_x86);
        check(env.table.handle_syscall(pid_mirror_x86, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
              "check 5: EXIT(0) do processo espelhado");
        ring3::report_first_process_exit();
        check(capture_count("exit=0") == 1u && capture_contains("[GiraOS] primeiro processo saiu: exit=0"),
              "check 5: termino com exit 0 imprime exatamente uma linha com exit=0");
        ring3::report_first_process_exit();
        check(capture_count("exit=0") == 1u,
              "check 5: segunda chamada nao reimprime a linha de termino");
    }
    // (b) exit 5 -> linha com exit=5 e NENHUMA linha com exit=0.
    {
        uint32_t pid5 = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid5) ==
                  proc::ProcErr::OK,
              "check 5: create_from_elf64 para o teste de exit 5");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pid5);
        check(env.table.handle_syscall(pid5, GIRA_SYS_EXIT, 5ULL, 0ULL, 0ULL) == GIRA_OK,
              "check 5: EXIT(5) do processo");
        ring3::report_first_process_exit();
        check(capture_contains("exit=5") && capture_count("exit=0") == 0u,
              "check 5: termino com exit 5 imprime exit=5 e nenhuma linha com exit=0");
    }
    // (c) morte por falta -> nenhuma linha com "exit=" (o exit_code default
    //     de um KILLED e 0; imprimi-lo seria um falso positivo).
    {
        uint32_t pidk = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pidk) ==
                  proc::ProcErr::OK,
              "check 5: create_from_elf64 para o teste de morte por falta");
        const auto ctx = pf::decode_x86_pf(0x0ULL, 0x400000ULL, pf::x86_pf_bits::USER, pidk);
        const auto res = env.table.handle_user_fault(pidk, ctx);
        check(res.action == pf::Action::KILL_USER_PROCESS,
              "check 5: falta NULL_GUARD mata o processo (KILL_USER_PROCESS)");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pidk);
        ring3::report_first_process_exit();
        check(capture_count("exit=") == 0u && capture_contains("morto por falta"),
              "check 5: morte por falta nao imprime nenhuma linha com exit=");
    }
    // (d) processo ainda READY -> nada impresso.
    {
        uint32_t pidr = 0u;
        check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pidr) ==
                  proc::ProcErr::OK,
              "check 5: create_from_elf64 para o teste de processo READY");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pidr);
        ring3::report_first_process_exit();
        check(g_capture_len == 0u,
              "check 5: processo ainda READY nao imprime linha de termino");
    }

    // ------------------------------------------------------------------
    // Check 6 — entrada de syscall x86_64 (simulada: o `syscall` real nao
    // existe no host; o tratador LSTAR em arch/x86_64/kernel_x86.cpp faz
    // exatamente esta extracao: rax=nr, rdi=a0, rsi=a1, rdx=a2, ret em rax)
    // ------------------------------------------------------------------
    {
        uint32_t pid6 = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid6) ==
                  proc::ProcErr::OK,
              "check 6: create_from_elf64 para o teste de entrada x86_64");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pid6);
        bool exited = false;
        const int64_t wr = ring3::simulate_x86_syscall_entry(pid6, GIRA_SYS_WRITE, 1ULL,
                                                             0x401000ULL, 16ULL, &exited);
        check(wr == 16 && !exited,
              "check 6: entrada simulada WRITE (rax=2/rdi=1/rsi=0x401000/rdx=16) retorna 16");
        check(g_capture_len == 16u &&
                  std::memcmp(g_capture, "GiraOS Ring3 OK\n", 16u) == 0,
              "check 6: WRITE simulado espelha os 16 bytes na serial");
        int64_t exited_flag = 0;
        const int64_t exit_ret =
            ring3::gira_syscall_dispatch(GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL, &exited_flag);
        check(exit_ret == GIRA_OK && exited_flag == 1,
              "check 6: gira_syscall_dispatch EXIT devolve ret=GIRA_OK e exited=1");
        check(env.table.get_snapshot(pid6, snap) && snap.state == proc::State::EXITED &&
                  snap.exit_code == 0,
              "check 6: EXIT simulado marca EXITED com exit_code == 0");
        check(ring3_x86::compute_star_msr() ==
                  ((static_cast<uint64_t>(ring3_x86::STAR_SYSRET_BASE) << 48) |
                   (static_cast<uint64_t>(ring3_x86::SEL_KERNEL_CS) << 32)),
              "check 6: STAR programa SYSRET base 0x10 + SYSCALL CS 0x08");
        check(ring3_x86::compute_sfmask() == 0x57700ULL,
              "check 6: SFMASK mascara IF|TF|DF|IOPL|NT|RF|AC (0x57700)");
        check(ring3_x86::is_safe_sysret_rip(0x400000ULL) &&
                  !ring3_x86::is_safe_sysret_rip(0xFFFF800000000000ULL),
              "check 6: SYSRET so aceita RIP canonico de usuario");
    }

    // ------------------------------------------------------------------
    // Check 7 — roteamento SVC ARM64 (frame fabricado; o on_sync real nao
    // existe no host — o que o gate prova e a extracao/despacho e a decisao
    // de roteamento, que sao o codigo novo)
    // ------------------------------------------------------------------
    {
        uint32_t pid7 = 0u;
        check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pid7) ==
                  proc::ProcErr::OK,
              "check 7: create_from_elf64 para o teste de SVC ARM64");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pid7);
        el0_arm64::El0TrapFrame tf{};
        tf.x[8] = GIRA_SYS_WRITE;
        tf.x[0] = 1ULL;
        tf.x[1] = 0x401000ULL;
        tf.x[2] = 14ULL;
        bool exited = false;
        const int64_t wr = ring3::dispatch_el0_svc(pid7, tf, &exited);
        check(wr == 14 && tf.x[0] == 14ULL && !exited,
              "check 7: SVC fabricado WRITE (x8=2/x0=1/x1=0x401000/x2=14) retorna 14 em x0");
        check(g_capture_len == 14u &&
                  std::memcmp(g_capture, "GiraOS EL0 OK\n", 14u) == 0,
              "check 7: SVC WRITE roteado espelha os 14 bytes na serial");
        el0_arm64::El0TrapFrame tf_exit{};
        tf_exit.x[8] = GIRA_SYS_EXIT;
        tf_exit.x[0] = 0ULL;
        const int64_t ex = ring3::dispatch_el0_svc(pid7, tf_exit, &exited);
        check(ex == GIRA_OK && exited,
              "check 7: SVC fabricado EXIT (x8=1) marca exited e retorna GIRA_OK");
        check(env.table.get_snapshot(pid7, snap) && snap.state == proc::State::EXITED &&
                  snap.exit_code == 0,
              "check 7: EXIT roteado marca EXITED com exit_code == 0");
        // YIELD roteado continua retornando GIRA_OK (o resched vive no
        // on_el0_svc0 de producao, fora do host).
        uint32_t pidy = 0u;
        check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pidy) ==
                  proc::ProcErr::OK,
              "check 7: create_from_elf64 para o teste de YIELD roteado");
        el0_arm64::El0TrapFrame tf_yield{};
        tf_yield.x[8] = GIRA_SYS_YIELD;
        bool exited_y = false;
        check(ring3::dispatch_el0_svc(pidy, tf_yield, &exited_y) == GIRA_OK && !exited_y,
              "check 7: SVC YIELD roteado retorna GIRA_OK sem terminar o processo");
        // Decisao de roteamento: svc #0 de EL0 com pid -> roteia; svc #0x22
        // (arch_yield, imm16=0x22, EL1) -> NAO roteia; sem pid -> NAO roteia.
        const uint64_t esr_svc0 = (static_cast<uint64_t>(el0_arm64::ESR_EC_SVC64) << 26);
        const uint64_t esr_yield = (static_cast<uint64_t>(el0_arm64::ESR_EC_SVC64) << 26) | 0x22u;
        check(ring3::route_el0_svc_to_table(esr_svc0, el0_arm64::SPSR_EL0T_SAFE, pidy),
              "check 7: svc #0 de EL0 com processo corrente e roteado para a tabela");
        check(!ring3::route_el0_svc_to_table(esr_yield, 0x5ULL, pidy),
              "check 7: svc #0x22 (arch_yield) NAO e roteado para a tabela");
        check(!ring3::route_el0_svc_to_table(esr_svc0, el0_arm64::SPSR_EL0T_SAFE, 0u),
              "check 7: svc #0 sem processo corrente NAO e roteado (fallback antigo)");
        // [P0-1 hon] A DECISAO REAL de producao (on_el0_svc0) e
        // route_production_svc(esr, spsr): roteia quando ha primeiro
        // processo E a instrucao e svc #0 de EL0; svc #0x22 (arch_yield)
        // NAO roteia mesmo com pid; sem pid NAO roteia. Antes, o gate so
        // testava o predicado auxiliar, que nao tem chamador em producao.
        ring3::set_first_pid(pidy);
        check(ring3::route_production_svc(esr_svc0, el0_arm64::SPSR_EL0T_SAFE),
              "check 7: DECISAO REAL roteia svc #0 de EL0 com primeiro processo");
        check(!ring3::route_production_svc(esr_yield, el0_arm64::SPSR_EL0T_SAFE),
              "check 7: DECISAO REAL NAO roteia svc #0x22 mesmo com primeiro processo");
        check(!ring3::route_production_svc(esr_svc0, 0x5ULL),
              "check 7: DECISAO REAL NAO roteia svc #0 com SPSR invalido (EL1h)");
        ring3::set_first_pid(0u);
        check(!ring3::route_production_svc(esr_svc0, el0_arm64::SPSR_EL0T_SAFE),
              "check 7: DECISAO REAL NAO roteia svc #0 sem primeiro processo");
        // A condicao do on_sync que desvia o #0x22 para o resched continua
        // verdadeira (o Passo 3 nao tocou nessas linhas).
        check(!el0_arm64::is_svc0_from_el0(esr_yield) &&
                  !el0_arm64::is_valid_el0_spsr(0x5ULL),
              "check 7: svc #0x22 nao casa is_svc0_from_el0 nem SPSR EL0t valido");
    }

    // ------------------------------------------------------------------
    // Check 8 — lancador com as entradas stubadas (o enter real nao existe
    // no host; o stub simula o payload WRITE+EXIT pelo proprio despachante)
    // ------------------------------------------------------------------
    {
        // (a) x86_64: constroi + cria + entra (stub) + linha de termino.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::LaunchHooks hooks_x86{};
        hooks_x86.enter = sim_enter_x86;
        const ring3::LaunchOutcome out_x86 =
            ring3::launch_first_process(vmm::Arch::X86_64, hooks_x86);
        check(out_x86.entered && out_x86.fail == ring3::LaunchFail::NONE && out_x86.pid != 0u,
              "check 8: lancador x86_64 constroi + cria + entra (stub)");
        check(capture_contains("GiraOS Ring3 OK\n"),
              "check 8: lancador x86_64 registra o marcador na serial");
        check(env.table.get_snapshot(out_x86.pid, snap) &&
                  snap.state == proc::State::EXITED && snap.exit_code == 0,
              "check 8: processo x86_64 lancado termina EXITED com exit 0");
        ring3::report_first_process_exit();
        check(capture_count("exit=0") == 1u,
              "check 8: lancador x86_64 registra a linha de termino exit=0");
        // (b) ARM64: idem.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::LaunchHooks hooks_arm{};
        hooks_arm.enter = sim_enter_arm64;
        const ring3::LaunchOutcome out_arm =
            ring3::launch_first_process(vmm::Arch::ARM64, hooks_arm);
        check(out_arm.entered && out_arm.fail == ring3::LaunchFail::NONE && out_arm.pid != 0u,
              "check 8: lancador ARM64 constroi + cria + entra (stub)");
        check(capture_contains("GiraOS EL0 OK\n"),
              "check 8: lancador ARM64 registra o marcador na serial");
        ring3::report_first_process_exit();
        check(capture_count("exit=0") == 1u,
              "check 8: lancador ARM64 registra a linha de termino exit=0");
        // (c) No host, os hooks de producao nao tem entrada (sem
        // GIRAOS_BARE_METAL): o lancador falha com NO_ENTER_HOOK e relata.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        const ring3::LaunchOutcome out_prod =
            ring3::launch_first_process(vmm::Arch::X86_64, ring3::production_hooks());
        check(!out_prod.entered && out_prod.fail == ring3::LaunchFail::NO_ENTER_HOOK,
              "check 8: hooks de producao no host falham com NO_ENTER_HOOK");
        check(capture_contains("FALHOU (sem entrada (hook nulo))"),
              "check 8: falha de hook nulo registra o motivo na serial");
    }
#if defined(__x86_64__)
    // (d) Caminho de volta: save/restore de contexto (o mesmo mecanismo que
    // o tratador de EXIT usa em bare metal). Prova no host x86_64.
    {
        check(save_restore_roundtrip() == 7,
              "check 8: save/restore de contexto volta ao save com valor 1");
    }
#endif

    // ------------------------------------------------------------------
    // Check 9 — falha simulada em cada sub-passo: motivo na serial, sem
    // panico nem travamento (o gate continua vivo depois de cada uma)
    // ------------------------------------------------------------------
    {
        // (a) Sem tabela de processos.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(nullptr, capture_sink);
        ring3::LaunchHooks hooks{};
        hooks.enter = sim_enter_x86;
        const ring3::LaunchOutcome o_no_table =
            ring3::launch_first_process(vmm::Arch::X86_64, hooks);
        check(!o_no_table.entered && o_no_table.fail == ring3::LaunchFail::NO_TABLE,
              "check 9: sem tabela -> NO_TABLE");
        check(capture_contains("FALHOU (sem tabela de processos)"),
              "check 9: sem tabela registra o motivo na serial");
        // (b) Sem serial: falha silenciosa, sem crash.
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, nullptr);
        const ring3::LaunchOutcome o_no_serial =
            ring3::launch_first_process(vmm::Arch::X86_64, hooks);
        check(!o_no_serial.entered && o_no_serial.fail == ring3::LaunchFail::NO_SERIAL,
              "check 9: sem serial -> NO_SERIAL (falha silenciosa)");
        // (c) Arquitetura sem suporte.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        const ring3::LaunchOutcome o_arch = ring3::launch_first_process(
            static_cast<vmm::Arch>(99), hooks);
        check(!o_arch.entered && o_arch.fail == ring3::LaunchFail::UNSUPPORTED_ARCH,
              "check 9: arquitetura invalida -> UNSUPPORTED_ARCH");
        check(capture_contains("FALHOU (arquitetura sem suporte)"),
              "check 9: arquitetura invalida registra o motivo na serial");
        // (d) PMM sem memoria (tabela com PMM nao inicializado): o create
        // falha com ERR_BAD_STATE e o lancador relata o codigo.
        pmm::PhysicalMemoryManager pmm_empty{};
        proc::ProcessTable table_empty{};
        table_empty.init(&pmm_empty);
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&table_empty, capture_sink);
        const ring3::LaunchOutcome o_oom =
            ring3::launch_first_process(vmm::Arch::X86_64, hooks);
        check(!o_oom.entered && o_oom.fail == ring3::LaunchFail::CREATE_FAILED &&
                  o_oom.create_err == proc::ProcErr::ERR_BAD_STATE,
              "check 9: PMM sem memoria -> CREATE_FAILED (ERR_BAD_STATE)");
        check(capture_contains("FALHOU (create_from_elf64=7)"),
              "check 9: PMM sem memoria registra create_from_elf64=7 na serial");
        // (e) ELF corrompido (segmento W+X): a validacao que o lancador
        // depende rejeita antes de alocar (o lancador constroi o proprio
        // ELF, entao o caminho e provado no create direto).
        {
            uint8_t bad_wx[16384]{};
            std::memcpy(bad_wx, elf_x86, elf_x86_len);
            bad_wx[68] = static_cast<uint8_t>(elf_val::PF_R | elf_val::PF_W | elf_val::PF_X);
            uint32_t bad_pid = 999u;
            const size_t used_before = env.pmm_mgr.used_frames();
            check(env.table.create_from_elf64(vmm::Arch::X86_64, bad_wx, elf_x86_len, &bad_pid) ==
                      proc::ProcErr::ERR_WX && bad_pid == 0u,
                  "check 9: ELF corrompido (W+X) rejeitado com ERR_WX");
            check(env.pmm_mgr.used_frames() == used_before,
                  "check 9: ELF corrompido nao vaza frames do PMM");
        }
    }

    // ------------------------------------------------------------------
    // Check 10 — regex do runbook 70 contra um log serial simulado.
    // Os greps sao os do proprio runbook, executados de verdade (nao
    // reimplementados em C++): se o runbook mudar, o gate percebe.
    // ------------------------------------------------------------------
    {
        const char* sim_log =
            "[GiraOS Elite] Arquitetura: x86_64\n"
            "[GiraOS Elite] Nucleo: paginacao propria (W^X na imagem, pagina 0 ausente, 4 guardas de pilha)\n"
            "[desempenho] AVISO: MSR inexistente (#GP recuperado) x2\n"
            "GiraOS Ring3 OK\n"
            "[GiraOS] primeiro processo saiu: exit=0\n";
        const char* sim_path = "/tmp/ring3_gate_serial_x86.txt";
        FILE* sim_file = std::fopen(sim_path, "w");
        check(sim_file != nullptr, "check 10: log serial simulado criado");
        if (sim_file != nullptr) {
            std::fputs(sim_log, sim_file);
            std::fclose(sim_file);
        }
        const char* runbook_path = "tools/runbook/70_qemu_ring3_smoke.sh";
        FILE* rb = std::fopen(runbook_path, "r");
        check(rb != nullptr,
              "check 10: runbook 70 encontrado (o gate roda na raiz de src, via make)");
        bool rb_marker = false, rb_exit_re = false, rb_gp_filter = false, rb_stages = false;
        bool rb_arm64_fatal = false, rb_marker_once = false;
        if (rb != nullptr) {
            char linebuf[1024];
            while (std::fgets(linebuf, sizeof(linebuf), rb) != nullptr) {
                if (std::strstr(linebuf, "GiraOS Ring3 OK") != nullptr) rb_marker = true;
                // [P2-7 seg] Regex ANCORADO na linha exata do lancador.
                if (std::strstr(linebuf, "primeiro processo saiu: exit=0$") != nullptr) rb_exit_re = true;
                // [P2-7 seg] Filtro ANCORADO na frase completa com "AVISO:".
                if (std::strstr(linebuf, "AVISO: MSR inexistente (#GP recuperado)") != nullptr) rb_gp_filter = true;
                if (std::strstr(linebuf, "Falha isolada|Data Abort") != nullptr) rb_arm64_fatal = true;
                if (std::strstr(linebuf, "MARCADOR_REPETIDO") != nullptr) rb_marker_once = true;
                if (std::strstr(linebuf, "ESTAGIO=") != nullptr) rb_stages = true;
            }
            std::fclose(rb);
        }
        check(rb_marker, "check 10: runbook 70 contem o grep do marcador");
        check(rb_exit_re, "check 10: runbook 70 contem o regex ANCORADO de exit=0");
        check(rb_gp_filter, "check 10: runbook 70 contem o filtro #GP benigno ANCORADO");
        check(rb_stages, "check 10: runbook 70 contem os estagios ESTAGIO=");
        check(rb_arm64_fatal, "check 10: runbook 70 inclui Falha isolada/Data Abort no FATAL ARM64");
        check(rb_marker_once, "check 10: runbook 70 reprova marcador repetido (MARCADOR_REPETIDO)");
        char cmd[640];
        std::snprintf(cmd, sizeof(cmd), "grep -q \"GiraOS Ring3 OK\" %s", sim_path);
        check(std::system(cmd) == 0, "check 10: grep do marcador casa o log simulado");
        std::snprintf(cmd, sizeof(cmd),
                      "grep -Eq '^\\[GiraOS\\] primeiro processo saiu: exit=0$' %s",
                      sim_path);
        check(std::system(cmd) == 0, "check 10: regex ANCORADO de exit=0 casa o log simulado");
        // O regex antigo casava "exit=0x10" (o `x` satisfazia ([^0-9]|$)) e
        // "exit_code: 0" — o ancorado NAO casa nenhum dos dois.
        const char* sim_badexit_path = "/tmp/ring3_gate_serial_badexit.txt";
        FILE* bad_file = std::fopen(sim_badexit_path, "w");
        check(bad_file != nullptr, "check 10: log simulado com exit=0x10 criado");
        if (bad_file != nullptr) {
            std::fputs("[GiraOS Elite] Arquitetura: x86_64\n", bad_file);
            std::fputs("GiraOS Ring3 OK\n", bad_file);
            std::fputs("[GiraOS] primeiro processo saiu: exit=0x10\n", bad_file);
            std::fclose(bad_file);
        }
        std::snprintf(cmd, sizeof(cmd),
                      "grep -Eq '^\\[GiraOS\\] primeiro processo saiu: exit=0$' %s",
                      sim_badexit_path);
        check(std::system(cmd) != 0, "check 10: regex ANCORADO NAO casa exit=0x10");
        std::snprintf(cmd, sizeof(cmd),
                      "grep -v 'AVISO: MSR inexistente (#GP recuperado)' %s | grep -Eq '#GP|#PF|PANIC|\\[FAIL\\]'",
                      sim_path);
        check(std::system(cmd) != 0,
              "check 10: filtro exclui a linha benigna #GP (sem falso positivo)");
        // Com um #GP real, o filtro NAO o exclui: o grep de fatais casa.
        const char* sim_fatal_path = "/tmp/ring3_gate_serial_fatal.txt";
        FILE* fatal_file = std::fopen(sim_fatal_path, "w");
        check(fatal_file != nullptr, "check 10: log simulado com #GP real criado");
        if (fatal_file != nullptr) {
            std::fputs(sim_log, fatal_file);
            std::fputs("#GP no vetor 13\n", fatal_file);
            std::fclose(fatal_file);
        }
        std::snprintf(cmd, sizeof(cmd),
                      "grep -v 'AVISO: MSR inexistente (#GP recuperado)' %s | grep -Eq '#GP|#PF|PANIC|\\[FAIL\\]'",
                      sim_fatal_path);
        check(std::system(cmd) == 0,
              "check 10: #GP real NAO e filtrado (grep de fatais casa)");
        // ARM64: PANIC casa; log limpo nao casa.
        const char* sim_arm_path = "/tmp/ring3_gate_serial_arm64.txt";
        FILE* arm_file = std::fopen(sim_arm_path, "w");
        check(arm_file != nullptr, "check 10: log ARM64 simulado criado");
        if (arm_file != nullptr) {
            std::fputs("[GiraOS Elite] Arquitetura: ARM64\n", arm_file);
            std::fputs("GiraOS EL0 OK\n", arm_file);
            std::fputs("[GiraOS] primeiro processo saiu: exit=0\n", arm_file);
            std::fclose(arm_file);
        }
        std::snprintf(cmd, sizeof(cmd), "grep -Eq 'PANIC|\\[FAIL\\]|Falha isolada|Data Abort|SError|BRK' %s", sim_arm_path);
        check(std::system(cmd) != 0, "check 10: log ARM64 limpo nao casa PANIC/[FAIL]/Falha isolada");
        const char* sim_arm_fault_path = "/tmp/ring3_gate_serial_arm64_fault.txt";
        FILE* armf_file = std::fopen(sim_arm_fault_path, "w");
        check(armf_file != nullptr, "check 10: log ARM64 com falta isolada criado");
        if (armf_file != nullptr) {
            std::fputs("[GiraOS Elite] Arquitetura: ARM64\n", armf_file);
            std::fputs("Falha isolada: thread 'Ring3Primeiro' fault=Data Abort el0\n", armf_file);
            std::fclose(armf_file);
        }
        std::snprintf(cmd, sizeof(cmd), "grep -Eq 'PANIC|\\[FAIL\\]|Falha isolada|Data Abort|SError|BRK' %s", sim_arm_fault_path);
        check(std::system(cmd) == 0, "check 10: FATAL ARM64 casa 'Falha isolada' (antes passava)");
        std::snprintf(cmd, sizeof(cmd), "grep -q \"GiraOS EL0 OK\" %s", sim_arm_path);
        check(std::system(cmd) == 0, "check 10: grep do marcador ARM64 casa o log simulado");
        // Marcador repetido (loop de SVC): grep -c == 2, nao 1.
        const char* sim_loop_path = "/tmp/ring3_gate_serial_loop.txt";
        FILE* loop_file = std::fopen(sim_loop_path, "w");
        check(loop_file != nullptr, "check 10: log simulado com marcador duplicado criado");
        if (loop_file != nullptr) {
            std::fputs("GiraOS Ring3 OK\nGiraOS Ring3 OK\n", loop_file);
            std::fclose(loop_file);
        }
        std::snprintf(cmd, sizeof(cmd), "[ \"$(grep -c \"GiraOS Ring3 OK\" %s)\" = \"1\" ]", sim_loop_path);
        check(std::system(cmd) != 0, "check 10: marcador 2x NAO passa no teste de 1 ocorrencia");
    }

    // ------------------------------------------------------------------
    // Check 11 — espelho Ring 3 (P0-1 seg): mirror_process_pages num
    // VmmSpace MODELO da raiz do kernel. O espelho REAL na g_pml4 e a
    // funcao gira_ring3_mirror_page so o CI/QEMU provam; aqui o gate
    // prova o ALGORITMO: exatamente as paginas do processo, sem a
    // guarda, com permissoes de supervisor, e o desespelho as remove.
    // O pid e compartilhado com o check 18: a arena do gate tem 2 MiB
    // (512 frames) e ja esta perto do limite no check 16 — criar outro
    // processo no check 18 estouraria a arena e quebraria o check 16.
    // ------------------------------------------------------------------
    uint32_t pid_m11 = 0u;
    {
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_m11) ==
                  proc::ProcErr::OK,
              "check 11: create_from_elf64 para o teste do espelho");
        vmm::VmmSpace kern_root{};
        check(kern_root.init(vmm::Arch::X86_64, vmm::make_allocator(env.pmm_mgr)) ==
                  vmm::Status::OK,
              "check 11: raiz MODELO do kernel criada (VmmSpace zerado)");
        // Uma pagina "do kernel" (supervisor) ja existe na raiz modelo e
        // tem que sobreviver ao espelho e ao desespelho.
        const uint64_t kpa = env.pmm_mgr.alloc_frame();
        check(kpa != 0ULL &&
                  kern_root.map_page(0x100000ULL, kpa, vmm::PERM_READ | vmm::PERM_WRITE) ==
                      vmm::Status::OK,
              "check 11: pagina supervisor 0x100000 mapeada na raiz modelo");
        uint64_t kpa_check = 0ULL;
        check(kern_root.translate(0x100000ULL, &kpa_check) && kpa_check == kpa,
              "check 11: pagina do kernel traduz na raiz modelo antes do espelho");
        const int64_t mirrored = ring3::mirror_process_pages(pid_m11, [&](uint64_t va, uint64_t pa,
                                                                           uint32_t perms) {
            return kern_root.map_page(va, pa, perms) == vmm::Status::OK;
        });
        check(mirrored == 6,
              "check 11: espelho mapeia EXATAMENTE 6 paginas (2 ELF + 4 pilha, sem a guarda)");
        uint32_t perms_text = 0u, perms_stack = 0u;
        uint64_t pa_text = 0ULL, pa_stack = 0ULL;
        check(kern_root.translate(0x400000ULL, &pa_text, &perms_text) && pa_text != 0ULL,
              "check 11: .text do processo traduz na raiz modelo");
        check((perms_text & vmm::PERM_USER) == 0u && (perms_text & vmm::PERM_READ) != 0u &&
                  (perms_text & vmm::PERM_EXEC) != 0u,
              "check 11: .text espelhado com permissoes de SUPERVISOR (sem PERM_USER)");
        check(kern_root.translate(0x7FFEC000ULL, &pa_stack, &perms_stack) && pa_stack != 0ULL,
              "check 11: pilha do processo traduz na raiz modelo");
        check((perms_stack & vmm::PERM_USER) == 0u && (perms_stack & vmm::PERM_WRITE) != 0u &&
                  (perms_stack & vmm::PERM_EXEC) == 0u,
              "check 11: pilha espelhada RW sem PERM_USER e sem EXEC");
        proc::ProcessTable::ProcessSnapshot snap11{};
        check(env.table.get_snapshot(pid_m11, snap11),
              "check 11: snapshot do processo para o endereco da guarda");
        check(!kern_root.translate(snap11.user_stack_guard, nullptr),
              "check 11: guarda da pilha NAO e espelhada na raiz modelo");
        check(!kern_root.translate(0xFFFF800000000000ULL, nullptr),
              "check 11: VA do kernel NAO e espelhada (nunca foi pagina do processo)");
        // O espaco do processo continua de usuario (o espelho nao o tocou).
        size_t user_leaves = 0u, guard_leaves = 0u;
        env.table.for_each_process_page(pid_m11, [&](uint64_t /*va*/, uint64_t /*pa*/,
                                                     uint32_t perms, uint64_t /*raw*/) {
            if ((perms & vmm::PERM_GUARD) != 0u) ++guard_leaves;
            else if ((perms & vmm::PERM_USER) != 0u) ++user_leaves;
        });
        check(user_leaves == 6u && guard_leaves == 1u,
              "check 11: espaco do processo segue com 6 folhas de usuario + 1 guarda");
        const int64_t removed = ring3::unmirror_process_pages(pid_m11, [&](uint64_t va) {
            return kern_root.unmap_page(va) == vmm::Status::OK;
        });
        check(removed == 6, "check 11: desespelho remove as 6 paginas");
        check(!kern_root.translate(0x400000ULL, nullptr),
              "check 11: .text some da raiz modelo apos o desespelho");
        check(kern_root.translate(0x100000ULL, nullptr),
              "check 11: pagina do kernel sobrevive ao desespelho");
        // Falha no mapa -> -1 (o lancador destroi o processo nesse caso).
        int map_calls = 0;
        const int64_t failed = ring3::mirror_process_pages(pid_m11, [&](uint64_t /*va*/,
                                                                         uint64_t /*pa*/,
                                                                         uint32_t /*perms*/) {
            return (++map_calls >= 2);
        });
        check(failed == -1, "check 11: espelho com falha no mapa retorna -1");
    }

    // ------------------------------------------------------------------
    // Check 17 — slots da PTE anterior (P1-1 seg, rodada de correcoes):
    // o espelho guarda a PTE anterior e o desespelho a restaura em vez de
    // zerar o leaf. Unidade pura (ring3_x86::Ring3MirrorSlots), sem asm
    // nem g_pml4: a fiacao bare-metal em gira_ring3_mirror_page /
    // unmirror_page (leaf_4k/invlpg) so o CI/QEMU prova.
    // ------------------------------------------------------------------
    {
        ring3_x86::Ring3MirrorSlots slots{};
        // Uma folha identidade 4 KiB (VA 0x400000, PTE identidade P|RW):
        // espelhar salva o original, desespelhar o restaura.
        constexpr uint64_t kVaText = 0x400000ULL;
        constexpr uint64_t kIdentPte = (0x400000ULL | 0x3ULL);  // P | RW
        constexpr uint64_t kMirrorPte = (0x10000000ULL | 0x5ULL);  // P | US
        check(slots.used_count() == 0u, "check 17: slots comecam vazios");
        check(slots.save(kVaText, kIdentPte), "check 17: save guarda a PTE identidade");
        check(slots.used_count() == 1u, "check 17: um slot usado apos o save");
        // Segundo save da mesma VA mantem o PRIMEIRO valor guardado.
        check(slots.save(kVaText, kMirrorPte), "check 17: segundo save da mesma VA nao falha");
        uint64_t restored = 0;
        check(slots.restore(kVaText, &restored) && restored == kIdentPte,
              "check 17: restore devolve a PTE ORIGINAL (identidade), nao a espelhada");
        check(slots.used_count() == 0u, "check 17: slot liberado apos o restore");
        check(!slots.restore(kVaText, &restored),
              "check 17: segundo restore falha (VA sem slot)");
        check(!slots.restore(0x401000ULL, &restored),
              "check 17: restore de VA sem slot falha sem tocar em nada");
        check(!slots.restore(kVaText, nullptr),
              "check 17: restore com out_pte nulo falha");
        // Tabela cheia falha fechada (16 slots; o processo minimo usa 6).
        ring3_x86::Ring3MirrorSlots full{};
        bool all_saved = true;
        for (size_t i = 0; i < ring3_x86::kRing3MirrorSlots; ++i) {
            all_saved = full.save(0x400000ULL + i * 0x1000ULL, 0x3ULL) && all_saved;
        }
        check(all_saved && full.used_count() == ring3_x86::kRing3MirrorSlots,
              "check 17: 16 saves preenchem a tabela");
        check(!full.save(0x500000ULL, 0x3ULL),
              "check 17: 17o save falha fechado (sem slot livre)");
        // Restaurar um libera o slot para reuso.
        check(full.restore(0x400000ULL, &restored) && restored == 0x3ULL,
              "check 17: restore libera um slot");
        check(full.save(0x500000ULL, 0x7ULL),
              "check 17: save volta a caber apos o restore");
    }

    // ------------------------------------------------------------------
    // Check 18 — limpeza do espelho parcial (P1-2 seg, rodada de
    // correcoes): mirror_for_launch desfaz o espelho parcial quando o mapa
    // falha no meio, antes de o processo ser destruido. O caminho
    // MIRROR_FAILED do lancador usa este helper com as funcoes bare-metal;
    // aqui o gate prova o helper com o modelo (o leaf real na g_pml4 so o
    // CI/QEMU prova). Reusa o processo do check 11 (pid_m11): a arena de
    // 2 MiB nao comporta outro processo aqui (ver o comentario do check 11).
    // ------------------------------------------------------------------
    {
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        const uint32_t pid_m18 = pid_m11;
        vmm::VmmSpace kern_root18{};
        check(kern_root18.init(vmm::Arch::X86_64, vmm::make_allocator(env.pmm_mgr)) ==
                  vmm::Status::OK,
              "check 18: raiz MODELO do kernel criada");
        // O mapa falha na 3a pagina: as 2 primeiras ja foram espelhadas.
        int map_calls18 = 0;
        const ring3::LaunchFail f18 = ring3::mirror_for_launch(
            pid_m18,
            [&](uint64_t va, uint64_t pa, uint32_t perms) {
                if (++map_calls18 >= 3) {
                    return false;
                }
                return kern_root18.map_page(va, pa, perms) == vmm::Status::OK;
            },
            [&](uint64_t va) {
                return kern_root18.unmap_page(va) == vmm::Status::OK;
            });
        check(f18 == ring3::LaunchFail::MIRROR_FAILED,
              "check 18: espelho parcial retorna MIRROR_FAILED");
        check(map_calls18 == 3,
              "check 18: o mapa foi chamado ate a falha (2 ok + 1 falha)");
        check(!kern_root18.translate(0x400000ULL, nullptr) &&
                  !kern_root18.translate(0x401000ULL, nullptr),
              "check 18: paginas ja espelhadas foram DESFEITAS (sem residuo U/S=1)");
        check(!kern_root18.translate(0x7FFEC000ULL, nullptr),
              "check 18: paginas alem da falha nunca foram espelhadas");
        // O caminho bom nao muda: sem falha, espelha as 6 paginas na mesma
        // raiz (limpa apos a limpeza do parcial).
        const ring3::LaunchFail f18b = ring3::mirror_for_launch(
            pid_m18,
            [&](uint64_t va, uint64_t pa, uint32_t perms) {
                return kern_root18.map_page(va, pa, perms) == vmm::Status::OK;
            },
            [&](uint64_t va) {
                return kern_root18.unmap_page(va) == vmm::Status::OK;
            });
        check(f18b == ring3::LaunchFail::NONE,
              "check 18: espelho sem falha retorna NONE");
        check(kern_root18.translate(0x400000ULL, nullptr) &&
                  kern_root18.translate(0x7FFEC000ULL, nullptr),
              "check 18: espelho sem falha mapeia as paginas");
    }

    // ------------------------------------------------------------------
    // Check 12 — ELR do SVC (P0-2 seg): dispatch_el0_svc avanca
    // tf.elr_el1 += 4 (o eret volta para a proxima instrucao, nao para o
    // proprio svc). Vale para WRITE, EXIT e YIELD.
    // ------------------------------------------------------------------
    {
        uint32_t pid_elr = 0u;
        check(env.table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pid_elr) ==
                  proc::ProcErr::OK,
              "check 12: create_from_elf64 para o teste do ELR");
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        ring3::set_first_pid(pid_elr);
        el0_arm64::El0TrapFrame tf{};
        tf.elr_el1 = 0x400000ULL;
        tf.x[8] = GIRA_SYS_WRITE;
        tf.x[0] = 1ULL;
        tf.x[1] = 0x401000ULL;
        tf.x[2] = 14ULL;
        bool exited = false;
        check(ring3::dispatch_el0_svc(pid_elr, tf, &exited) == 14 && tf.x[0] == 14ULL &&
                  tf.elr_el1 == 0x400004ULL && !exited,
              "check 12: SVC WRITE avanca ELR 0x400000 -> 0x400004 e retorna 14");
        el0_arm64::El0TrapFrame tf_y{};
        tf_y.elr_el1 = 0x400044ULL;
        tf_y.x[8] = GIRA_SYS_YIELD;
        bool exited_y = false;
        check(ring3::dispatch_el0_svc(pid_elr, tf_y, &exited_y) == GIRA_OK &&
                  tf_y.elr_el1 == 0x400048ULL && !exited_y,
              "check 12: SVC YIELD avanca ELR 0x400044 -> 0x400048 sem terminar");
        el0_arm64::El0TrapFrame tf_e{};
        tf_e.elr_el1 = 0x400024ULL;
        tf_e.x[8] = GIRA_SYS_EXIT;
        tf_e.x[0] = 0ULL;
        check(ring3::dispatch_el0_svc(pid_elr, tf_e, &exited) == GIRA_OK &&
                  tf_e.elr_el1 == 0x400028ULL && exited,
              "check 12: SVC EXIT avanca ELR 0x400024 -> 0x400028 e marca exited");
    }

    // ------------------------------------------------------------------
    // Check 13 — caminho de volta por falta (P1-3 seg): falta de usuario
    // marca KILLED e a linha "morto por falta" sai (sem "exit=").
    // ------------------------------------------------------------------
    {
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        uint32_t pid_f = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_f) ==
                  proc::ProcErr::OK,
              "check 13: create_from_elf64 para o teste de falta");
        ring3::set_first_pid(pid_f);
        // #PF de usuario: cr2=0x400000, rip=0x400000, err=0x4 (USER, pagina nao presente).
        const pf::FaultContext ctx = pf::decode_x86_pf(0x400000ULL, 0x400000ULL, 0x4ULL, pid_f);
        check(ring3::note_first_process_fault(pid_f, ctx),
              "check 13: note_first_process_fault aceita a falta do primeiro processo");
        check(env.table.get_snapshot(pid_f, snap) && snap.state == proc::State::KILLED,
              "check 13: falta de usuario marca o processo KILLED");
        ring3::report_first_process_exit();
        check(capture_contains("morto por falta") && capture_count("exit=") == 0u,
              "check 13: relatorio diz 'morto por falta' e NAO imprime exit=");
        // Falta de outro pid (ou sem primeiro processo) nao e o caminho.
        check(!ring3::note_first_process_fault(pid_f + 1000u, ctx),
              "check 13: falta de outro pid NAO marca KILLED");
#if defined(__x86_64__)
        // Morte por sysret invalido (P2-1): kill_bad_sysret marca KILLED
        // e volta do save com 99 (o restore e o mecanismo do check 8).
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        uint32_t pid_k = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_k) ==
                  proc::ProcErr::OK,
              "check 13: create_from_elf64 para o teste de sysret invalido");
        ring3::set_first_pid(pid_k);
        check(save_then_kill_bad_sysret() == 99,
              "check 13: kill_bad_sysret volta do save (99) apos marcar KILLED");
        check(env.table.get_snapshot(pid_k, snap) && snap.state == proc::State::KILLED,
              "check 13: sysret invalido marca o processo KILLED");
        ring3::reset_state_for_test();
#endif
    }

    // ------------------------------------------------------------------
    // Check 14 — watchdog (P1-1 hon.): processo que so escreve e nunca
    // faz EXIT morre por timeout apos 10 s.
    // ------------------------------------------------------------------
    {
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink, mock_clock_ms);
        // Antes de qualquer lancamento, o watchdog e no-op.
        ring3::watchdog_check(99999ULL);
        check(g_capture_len == 0u,
              "check 14: watchdog sem processo lancado nao faz nada");
        g_mock_ms = 0ULL;
        ring3::LaunchHooks hooks_w{};
        hooks_w.enter = sim_enter_noexit_x86;
        const ring3::LaunchOutcome out_w =
            ring3::launch_first_process(vmm::Arch::X86_64, hooks_w);
        check(out_w.entered && out_w.fail == ring3::LaunchFail::NONE && out_w.pid != 0u,
              "check 14: lancador entra no processo que nunca faz EXIT");
        check(env.table.get_snapshot(out_w.pid, snap) && snap.state == proc::State::READY,
              "check 14: processo sem EXIT segue READY apos o enter");
        ring3::watchdog_check(5000ULL);
        check(env.table.get_snapshot(out_w.pid, snap) && snap.state == proc::State::READY,
              "check 14: watchdog NAO dispara antes dos 10 s");
        check(capture_count("timeout") == 0u,
              "check 14: nenhuma linha de timeout antes dos 10 s");
        ring3::watchdog_check(11001ULL);
        check(env.table.get_snapshot(out_w.pid, snap) && snap.state == proc::State::KILLED,
              "check 14: watchdog marca KILLED apos 10 s sem EXIT");
        check(capture_contains("morto por falta (timeout)"),
              "check 14: watchdog imprime a linha de timeout");
        ring3::watchdog_check(12000ULL);
        check(capture_count("morto por falta (timeout)") == 1u,
              "check 14: watchdog e idempotente (uma so linha de timeout)");
        ring3::report_first_process_exit();
        check(capture_contains("morto por falta (timeout)") && capture_count("exit=") == 0u,
              "check 14: relatorio de timeout nao imprime exit=");
    }

    // ------------------------------------------------------------------
    // Check 15 — pilha de syscall alinhada (P1-2 seg): o ASM REAL do
    // tratador LSTAR tem 16 pushes antes do `call` (RSP%16==8 no callee,
    // sem #GP em movaps) e os pops batem; RCX validado e R11 sanitizado
    // antes do sysretq (P2-1).
    // ------------------------------------------------------------------
    {
        FILE* k86 = std::fopen("arch/x86_64/kernel_x86.cpp", "r");
        check(k86 != nullptr, "check 15: kernel_x86.cpp encontrado (o gate roda na raiz de src)");
        int pushes = -1, pops = -1;
        bool addq16 = false, and_r11 = false, shr_rcx = false;
        if (k86 != nullptr) {
            char linebuf[1024];
            bool in_entry = false, after_call = false;
            int n_push = 0, n_pop = 0;
            while (std::fgets(linebuf, sizeof(linebuf), k86) != nullptr) {
                if (std::strstr(linebuf, "gira_syscall_entry:") != nullptr) in_entry = true;
                if (!in_entry) continue;
                if (std::strstr(linebuf, "call gira_syscall_dispatch") != nullptr) {
                    pushes = n_push;
                    after_call = true;
                    continue;
                }
                if (std::strstr(linebuf, "sysretq") != nullptr) {
                    pops = n_pop;
                    break;
                }
                if (!after_call) {
                    if (std::strstr(linebuf, "pushq") != nullptr) ++n_push;
                } else {
                    if (std::strstr(linebuf, "popq") != nullptr) ++n_pop;
                    if (std::strstr(linebuf, "addq $16, %rsp") != nullptr) addq16 = true;
                }
                if (std::strstr(linebuf, "andq $0x208EFF") != nullptr) and_r11 = true;
                if (std::strstr(linebuf, "shrq $47") != nullptr) shr_rcx = true;
            }
            std::fclose(k86);
        }
        check(pushes == 16, "check 15: tratador LSTAR tem 16 pushes antes do call (pilha alinhada)");
        // 16 pops: 14 restauram os registradores empilhados (addq $16
        // descarta os 2 dummies) + 2 do vaivem de validacao de RCX/R11
        // (pushq %rax / popq %rax ao redor do shrq/andq).
        check(pops == 16 && addq16,
              "check 15: 14 pops de registradores + 2 do vaivem de validacao + addq $16 equilibram os 16 pushes");
        check(and_r11, "check 15: R11 sanitizado com a mascara 0x208EFF antes do sysretq");
        check(shr_rcx, "check 15: RCX validado (shrq $47) antes do sysretq");
        // sanitize_sysret_rflags em C++ (a mascara do asm e a mesma funcao):
        const uint64_t san_all = ring3_x86::sanitize_sysret_rflags(0xFFFFFFFFFFFFFFFFULL);
        check((san_all & ((1ULL << 8) | (1ULL << 17) | (1ULL << 18))) == 0ULL &&
                  (san_all & 0x202ULL) == 0x202ULL,
              "check 15: sanitize_sysret_rflags(~0) zera TF/VM/AC e forca IF+bit1");
        check(ring3_x86::sanitize_sysret_rflags(0x100ULL) == 0x202ULL,
              "check 15: sanitize_sysret_rflags(TF) devolve 0x202");
        check(ring3_x86::sanitize_sysret_rflags(0x202ULL) == 0x202ULL,
              "check 15: sanitize_sysret_rflags(0x202) e identidade");
    }

    // ------------------------------------------------------------------
    // Check 16 — entradas adversariais (P1-4 seg): WRITE com len/ponteiro
    // invalido, fd invalido, duplo EXIT, WRITE apos EXIT; teto do
    // espelho (P1-5); NUL no stdout (P2-6); validacao do quadro (P2-5).
    // ------------------------------------------------------------------
    {
        uint32_t pid_a = 0u;
        check(env.table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_a) ==
                  proc::ProcErr::OK,
              "check 16: create_from_elf64 para o teste adversarial");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, 0x401000ULL,
                                       0xFFFFFFFFFFFFFFFFULL) == GIRA_EFAULT,
              "check 16: WRITE com len=2^64-1 retorna EFAULT");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, 0xFFFF800000000000ULL,
                                       16ULL) == GIRA_EFAULT,
              "check 16: WRITE com ponteiro do kernel retorna EFAULT");
        proc::ProcessTable::ProcessSnapshot snap16{};
        check(env.table.get_snapshot(pid_a, snap16),
              "check 16: snapshot para o endereco da guarda");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, snap16.user_stack_guard,
                                       16ULL) == GIRA_EFAULT,
              "check 16: WRITE na pagina de guarda retorna EFAULT");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, 0x500000ULL,
                                       16ULL) == GIRA_EFAULT,
              "check 16: WRITE em VA nao mapeada retorna EFAULT");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 0ULL, 0x401000ULL,
                                       16ULL) == GIRA_EINVAL,
              "check 16: WRITE com fd=0 retorna EINVAL");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 3ULL, 0x401000ULL,
                                       16ULL) == GIRA_EINVAL,
              "check 16: WRITE com fd=3 retorna EINVAL");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, 0x401000ULL,
                                       0ULL) == 0,
              "check 16: WRITE com len=0 retorna 0");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
              "check 16: EXIT(0) retorna GIRA_OK");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_EPERM,
              "check 16: duplo EXIT retorna EPERM");
        check(env.table.handle_syscall(pid_a, GIRA_SYS_WRITE, 1ULL, 0x401000ULL,
                                       16ULL) == GIRA_EPERM,
              "check 16: WRITE apos EXIT retorna EPERM");
        // Teto do espelho (P1-5): 50 x 100 bytes -> 4096 espelhados + 1 aviso.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        uint8_t big[100];
        std::memset(big, 'W', sizeof(big));
        for (int i = 0; i < 50; ++i) {
            ring3::serial_mirror_write_cb(nullptr, 1u, 1u, big, sizeof(big));
        }
        const char* warn = "[GiraOS] espelho serial: teto de 4096 bytes atingido, descartando\n";
        check(ring3::g_mirror_bytes_total == 4096u,
              "check 16: teto do espelho: 4096 bytes espelhados no maximo");
        check(capture_count("teto de 4096 bytes atingido") == 1u,
              "check 16: teto do espelho: exatamente 1 aviso");
        check(g_capture_len == 4096u + std::strlen(warn),
              "check 16: teto do espelho: captura = 4096 bytes + 1 aviso");
        // NUL no stdout (P2-6): o bloco e cortado no NUL, o resto segue.
        capture_reset();
        ring3::reset_state_for_test();
        ring3::register_process_table(&env.table, capture_sink);
        uint8_t nul_data[5] = {'A', 'B', 0, 'C', 'D'};
        ring3::serial_mirror_write_cb(nullptr, 1u, 1u, nul_data, sizeof(nul_data));
        check(g_capture_len == 4u && std::memcmp(g_capture, "ABCD", 4u) == 0,
              "check 16: NUL no stdout e descartado e o resto do bloco e preservado");
        // Validacao do quadro (P2-5).
        check(ring3::validate_launch_frame(vmm::Arch::X86_64, 0x400000ULL, 0x7FFF0000ULL, 0x1000ULL),
              "check 16: quadro x86_64 valido aceito");
        check(!ring3::validate_launch_frame(vmm::Arch::X86_64, 0x400000ULL, 0x7FFF0001ULL, 0x1000ULL),
              "check 16: quadro x86_64 com pilha desalinhada rejeitado");
        check(!ring3::validate_launch_frame(vmm::Arch::X86_64, 0x400000ULL, 0x7FFF0000ULL, 0ULL),
              "check 16: quadro com raiz 0 rejeitado");
        check(!ring3::validate_launch_frame(vmm::Arch::X86_64, 0ULL, 0x7FFF0000ULL, 0x1000ULL),
              "check 16: quadro com entry 0 rejeitado");
        check(ring3::validate_launch_frame(vmm::Arch::ARM64, 0x400000ULL, 0x7FFF0000ULL, 0x1000ULL),
              "check 16: quadro ARM64 valido aceito");
        check(!ring3::validate_launch_frame(vmm::Arch::ARM64, 0x400002ULL, 0x7FFF0000ULL, 0x1000ULL),
              "check 16: quadro ARM64 com entry desalinhado a 4 rejeitado");
        check(!ring3::validate_launch_frame(static_cast<vmm::Arch>(99), 0x400000ULL, 0x7FFF0000ULL,
                                            0x1000ULL),
              "check 16: quadro com arquitetura desconhecida rejeitado");
    }

    std::printf("=== ring3_smoke_gate: PASS=%d FAIL=%d ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
