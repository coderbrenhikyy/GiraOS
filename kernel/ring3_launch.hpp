#pragma once
// kernel/ring3_launch.hpp — P-RING3-1: primeiro processo Ring 3 / EL0 no boot.
//
// Modulo novo da frente QEMU Ring 3 (ANALISE.md §2/§9). Header 100%
// freestanding C++20, compilavel no host (gate tests/ring3_smoke_gate.cpp)
// e no boot EFI (kernel/main.cpp, arch/x86_64/kernel_x86.cpp,
// arch/arm64/kernel_arm64.cpp). Nao inclui libc/STL nem arch/hal.hpp:
// a saida serial chega como ponteiro de funcao registrado por kernel_init.
//
// Responsabilidades, em ordem de implementacao (§9):
//   Passo 1 — callback de escrita de producao (espelho serial) + impressao
//             de termino "[GiraOS] primeiro processo saiu: exit=<codigo>".
//   Passo 2 — entrada de syscall x86_64 (despachante C + tratador LSTAR).
//   Passo 3 — roteamento SVC ARM64 para handle_syscall.
//   Passo 4 — lancador (thread dedicada + caminho de volta por contexto salvo).
//
// Correcao das criticas (2026-12-08, apos CRITICA-SEGURANCA.md e
// CRITICA-HONESTIDADE.md; ver work/qemu-ring3/RELATORIO-CORRECAO.md):
//   P0-1 seg — CR3 do usuario sem kernel: DESENHO B' (raiz unica). O kernel
//     x86_64 usa mapa identidade; copiar a metade do kernel para a raiz do
//     usuario pagina a pagina e inviavel (o mapa cobre ate 2^46; a PML4[0]
//     e compartilhada entre imagem do kernel e VAs de usuario). Em vez
//     disso o lancador ESPELHA as paginas do processo (so elas, U/S=1) na
//     raiz do kernel (g_pml4) e entra com o CR3 DO KERNEL: todo VA que a
//     CPU toca no enter/syscall/IRQ/excecao existe nesse CR3, e o Ring 3
//     continua sem acesso as paginas de supervisor (U/S=0). O espelho
//     recusa a raiz de firmware (g_pml4 == 0) e VAs dentro da imagem do
//     kernel; a guarda de pilha NUNCA e espelhada. ARM64 nao precisa
//     disso (TTBR1 do kernel e independente do TTBR0 do usuario).
//   P0-2 seg — [N2-ELR, corrigido] ELR do SVC: NENHUM avanco. No AArch64 o
//     ELR_EL1 de um SVC ja e a instrucao SEGUINTE (ARM ARM D1.10.1,
//     "preferred return address"); o antigo += 4 pulava o `mov x8, #1`
//     do payload e o EXIT virava um segundo WRITE (provado no QEMU).
//   P1-1 seg — restore salva/restaura CR3 + RFLAGS (x86) e DAIF/TTBR0/
//     SP_EL0 (ARM64); a thread lancadora volta com interrupcoes ligadas.
//   P1-3 seg — falta de usuario tem caminho de volta: note_first_process_
//     fault() marca KILLED via handle_user_fault e o tratador de excecao
//     restaura o lancador (em vez de isolar a thread para sempre).
//   P1-5 seg — espelho serial com teto (4096 bytes/boot) + aviso unico.
//   P1-6 seg — restore ARM64 restaura DAIF/TTBR0/SP_EL0.
//   P1-1 hon — watchdog real de 10 s (watchdog_check, chamado pela
//     telemetria de 1 s da thread 0): marca KILLED + linha de timeout.
//   P1-2 hon — o ramo KILLED agora e alcancavel em producao (P1-3).
//   P1-3 hon — ASM AArch64 de save/restore NUNCA foi montado neste
//     sandbox (sem clang/cross): os offsets sao verificados por leitura
//     + static_assert (so o CI prova a montagem). Nao afirmar que compila.
//   P2-5 seg — set_first_pid so DEPOIS da validacao do quadro; falha
//     apos create destroi o processo; lancador usa get_launch_info()
//     (snapshot sob lock) em vez de get() test-only.
//   P2-6 seg — g_launcher_ctx_saved e limpo apos o restore.
//
// Um unico primeiro processo por boot: o estado global abaixo (tabela, pid,
// sink serial) pertence a ele. Um segundo processo / agente Ring 3 generico
// e L2 (a conclusao da GiraLink L1 continua valendo) e nao cabe aqui.
#include <stdint.h>
#include <stddef.h>

#include "process.hpp"
#include "spinlock.hpp"
#include "../arch/x86_64/ring3_x86.hpp"
#include "../arch/arm64/el0_arm64.hpp"

// [P1-3 seg] kernel_dispatch_page_fault() e definido em kernel/main.cpp
// (escopo global, sem declaracao em header); os tratadores de falta das
// arquiteturas precisam dele para ligar a falta de usuario a ProcessTable.
pf::FaultResult kernel_dispatch_page_fault(const pf::FaultContext& ctx);

// [N2-ABI] O tratador LSTAR (arch/x86_64/kernel_x86.cpp) e escrito na ABI
// SysV (args rdi/rsi/rdx/rcx, retorno RAX:RDX). O BOOTX64.EFI e compilado
// para x86_64-unknown-windows, cuja ABI padrao e a Microsoft x64; sem este
// atributo o dispatcher leria lixo de rcx/rdx/r8/r9 e devolveria o struct
// por ponteiro oculto. No host (Linux) a ABI ja e SysV: o atributo e
// redundante mas inofensivo. Em outras arquiteturas nao se aplica.
#if defined(__x86_64__)
#define GIRA_SYSV_ABI __attribute__((sysv_abi))
#else
#define GIRA_SYSV_ABI
#endif

namespace ring3 {

// Caminho de volta (definido abaixo, na secao de contexto salvo).
extern "C" [[noreturn]] GIRA_SYSV_ABI void gira_ring3_restore_launcher() noexcept;


// ---------------------------------------------------------------------------
// Estado global do primeiro processo (um por boot)
// ---------------------------------------------------------------------------

// Sink de saida serial registrado por kernel_init (hal::serial_write em
// producao; captura no gate host). Sem sink, o espelho descarta os bytes
// (nunca trava o boot por falta de serial).
using SerialSinkFn = void (*)(const char* str);
inline SerialSinkFn g_serial_sink = nullptr;

// Tabela de processos registrada por kernel_init (a mesma de g_proc_table).
inline proc::ProcessTable* g_table = nullptr;

// PID do primeiro processo lancado (0 = nenhum processo lancado ainda).
// E o pid que os tratadores de syscall usam como "processo corrente".
inline uint32_t g_first_pid = 0u;

// A linha de termino e impressa no maximo uma vez por boot.
inline bool g_exit_line_printed = false;

// [P1-1 hon] Relogio do watchdog (mesma funcao de CLOCK_MS registrada em
// kernel_init) e instante de inicio do lancamento, em ms. 0 = relogio
// ausente (watchdog desativado: sem relogio nao ha como medir o prazo).
using ClockMsFn = uint64_t (*)();
inline ClockMsFn g_clock_ms = nullptr;
inline uint64_t g_launch_start_ms = 0u;
inline bool g_launch_started = false;

// [P1-1 hon] Prazo do watchdog: o primeiro processo tem 10 s para fazer
// EXIT. Passou disso, watchdog_check() (telemetria de 1 s da thread 0)
// marca KILLED (motivo TIMEOUT) e imprime a linha de timeout. O processo
// minimo faz WRITE+EXIT em microssegundos; 10 s e folga, nao aperto.
inline constexpr uint64_t RING3_WATCHDOG_TIMEOUT_MS = 10000ULL;

// [P1-5 seg] Teto do espelho serial por boot: o callback descarta bytes
// alem de 4096 e imprime UM aviso. O marcador do smoke tem 16 bytes; o
// teto so morde um processo em loop de WRITE (cada WRITE de 256 B com
// UART a 115200 baud custa ~22 ms de CPU com IF=0). Sem teto, um loop
// inundaria a serial e atrasaria o tick; com teto, o dano e limitado e
// visivel. O teto NAO limita o stdout_buf do processo (so o espelho).
inline constexpr size_t RING3_MIRROR_BUDGET_BYTES = 4096u;
inline size_t g_mirror_bytes_total = 0u;
inline bool g_mirror_budget_warned = false;

// Trava do espelho serial: hal::serial_write NAO e thread-safe
// (arch/x86_64/hal_x86.cpp:414 e arch/arm64/hal_arm64.cpp:378 escrevem
// char a char sem lock — verificado). O callback e invocado fora do lock
// da tabela (process.hpp:395-400), entao esta trava so serializa
// callback-contra-callback; a telemetria de 1 s da thread 0 ainda pode
// intercalar uma linha do kernel no meio de um WRITE longo. O marcador do
// smoke tem 16 bytes escritos numa unica chamada, entao a janela pratica
// e desprezivel — mas a serializacao completa exigiria travar todos os
// call sites de serial_write, o que esta fora do escopo da P-RING3-1.
inline gira::Spinlock g_mirror_lock{};

// Registra a tabela, o sink serial e o relogio do watchdog. Chamado por
// kernel_init logo apos g_proc_table.init (antes de qualquer processo
// existir). O relogio e a mesma funcao de CLOCK_MS da tabela (pode ser
// nullptr no host — o watchdog fica desativado sem ele).
inline void register_process_table(proc::ProcessTable* table, SerialSinkFn sink,
                                   ClockMsFn clock_ms = nullptr) noexcept {
    g_table = table;
    g_serial_sink = sink;
    g_clock_ms = clock_ms;
}

inline void set_first_pid(uint32_t pid) noexcept { g_first_pid = pid; }
inline uint32_t first_pid() noexcept { return g_first_pid; }

// So para o gate host: reinicia o estado global entre sub-testes.
inline void reset_state_for_test() noexcept {
    g_table = nullptr;
    g_serial_sink = nullptr;
    g_first_pid = 0u;
    g_exit_line_printed = false;
    g_clock_ms = nullptr;
    g_launch_start_ms = 0u;
    g_launch_started = false;
    g_mirror_bytes_total = 0u;
    g_mirror_budget_warned = false;
}

// ---------------------------------------------------------------------------
// Passo 1 — callback de escrita de producao (espelho serial)
// ---------------------------------------------------------------------------

// ConsoleWriteFn de producao, registrado no g_proc_table.init
// (kernel/main.cpp). Espelha os bytes do stdout do processo na serial,
// sem buffer de captura (padrao do callback de teste em
// tests/fase1_process_elf_test.cpp:44-56, com o sink no lugar do buffer).
// hal::serial_write e C-string: os bytes sao copiados em blocos
// NUL-terminados de 64 bytes. Nao inventa conteudo: so repassa o que o
// processo escreveu.
//   [P2-6 hon] Um byte NUL no stdout NAO trunca o resto do bloco: o bloco
//   e cortado no NUL, emitido, e o NUL em si e descartado (a API do sink
//   nao transporta NUL; o resto dos bytes e preservado na ordem).
//   [P1-5 seg] Teto de RING3_MIRROR_BUDGET_BYTES por boot (ver acima).
inline void serial_mirror_write_cb(void* /*ctx*/, uint32_t /*pid*/, uint32_t /*fd*/,
                                   const uint8_t* data, size_t len) noexcept {
    if (data == nullptr || len == 0u) {
        return;
    }
    SerialSinkFn sink = g_serial_sink;
    if (sink == nullptr) {
        return;
    }
    g_mirror_lock.lock();
    if (g_mirror_bytes_total >= RING3_MIRROR_BUDGET_BYTES) {
        if (!g_mirror_budget_warned) {
            g_mirror_budget_warned = true;
            sink("[GiraOS] espelho serial: teto de 4096 bytes atingido, descartando\n");
        }
        g_mirror_lock.unlock();
        return;
    }
    char tmp[65];
    size_t off = 0;
    size_t chunk_len = 0;
    auto flush = [&, sink]() {
        if (chunk_len == 0u) {
            return;
        }
        tmp[chunk_len] = '\0';
        sink(tmp);
        g_mirror_bytes_total += chunk_len;
        chunk_len = 0;
    };
    while (off < len && g_mirror_bytes_total + chunk_len < RING3_MIRROR_BUDGET_BYTES) {
        const uint8_t b = data[off++];
        if (b == 0u) {
            flush();  // NUL: corta o bloco aqui, descarta so o NUL.
            continue;
        }
        tmp[chunk_len++] = static_cast<char>(b);
        if (chunk_len == 64u) {
            flush();
        }
    }
    flush();
    if (off < len && !g_mirror_budget_warned) {
        g_mirror_budget_warned = true;
        sink("[GiraOS] espelho serial: teto de 4096 bytes atingido, descartando\n");
    }
    g_mirror_lock.unlock();
}

// ---------------------------------------------------------------------------
// Passo 1 — impressao de termino
// ---------------------------------------------------------------------------
namespace detail {

inline void append_str(char* buf, size_t cap, size_t& pos, const char* s) noexcept {
    while (s != nullptr && *s != '\0' && pos + 1u < cap) {
        buf[pos++] = *s++;
    }
    buf[pos] = '\0';
}

// Decimal com sinal, sem libc; trata INT64_MIN sem overflow.
inline void append_i64(char* buf, size_t cap, size_t& pos, int64_t v) noexcept {
    char rev[24];
    size_t n = 0;
    bool neg = false;
    uint64_t u = 0;
    if (v < 0) {
        neg = true;
        u = static_cast<uint64_t>(-(v + 1)) + 1u;
    } else {
        u = static_cast<uint64_t>(v);
    }
    do {
        rev[n++] = static_cast<char>('0' + static_cast<char>(u % 10u));
        u /= 10u;
    } while (u != 0u && n < sizeof(rev));
    if (neg && pos + 1u < cap) {
        buf[pos++] = '-';
    }
    while (n > 0u && pos + 1u < cap) {
        buf[pos++] = rev[--n];
    }
    buf[pos] = '\0';
}

} // namespace detail

// Imprime a linha de termino do primeiro processo, no maximo uma vez.
// Pertence ao ponto que observa o termino (o lancador, apos o retorno do
// caminho de volta), nunca ao handle_syscall.
//   EXITED -> "[GiraOS] primeiro processo saiu: exit=<codigo>\n"
//             (o regex do runbook 70 casa exit=0).
//   KILLED -> "[GiraOS] primeiro processo morto por falta\n" (SEM "exit=":
//             um processo morto por falta NUNCA pode produzir um falso
//             exit=0 — o exit_code default de um KILLED e 0).
// Qualquer outro estado (ou sem snapshot) -> nada.
inline void report_first_process_exit() noexcept {
    if (g_table == nullptr || g_serial_sink == nullptr || g_first_pid == 0u) {
        return;
    }
    if (g_exit_line_printed) {
        return;
    }
    proc::ProcessTable::ProcessSnapshot snap{};
    if (!g_table->get_snapshot(g_first_pid, snap)) {
        return;
    }
    if (snap.state != proc::State::EXITED && snap.state != proc::State::KILLED) {
        return;
    }
    g_exit_line_printed = true;
    char line[96];
    size_t pos = 0;
    if (snap.state == proc::State::EXITED) {
        detail::append_str(line, sizeof(line), pos, "[GiraOS] primeiro processo saiu: exit=");
        detail::append_i64(line, sizeof(line), pos, snap.exit_code);
        detail::append_str(line, sizeof(line), pos, "\n");
    } else if (snap.kill_reason == pf::FaultReason::TIMEOUT) {
        // [P1-1 hon] Morte pelo watchdog: mesma linha de falta, com o
        // motivo explicito para o diagnostico nao sumir no ESTAGIO.
        detail::append_str(line, sizeof(line), pos, "[GiraOS] primeiro processo morto por falta (timeout)\n");
    } else {
        detail::append_str(line, sizeof(line), pos, "[GiraOS] primeiro processo morto por falta\n");
    }
    g_serial_sink(line);
}

// ---------------------------------------------------------------------------
// Passo 2 — despachante de syscall (usado pelo tratador LSTAR x86_64 e
//           pelo roteamento SVC ARM64 do Passo 3)
// ---------------------------------------------------------------------------

// Despacha uma syscall do processo `pid` para a ProcessTable e devolve o
// valor de retorno. *out_exited = true quando o despacho terminou o
// processo (GIRA_SYS_EXIT com GIRA_OK e estado EXITED). O tratador de
// entrada NAO retoma o processo nesse caso — restaura o contexto do
// lancador (ver restore_launcher_context).
inline int64_t dispatch_syscall(uint32_t pid, uint32_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                                bool* out_exited) noexcept {
    if (out_exited != nullptr) {
        *out_exited = false;
    }
    if (g_table == nullptr) {
        return GIRA_EINVAL;
    }
    const int64_t ret = g_table->handle_syscall(pid, nr, a0, a1, a2);
    if (nr == GIRA_SYS_EXIT && ret == GIRA_OK && out_exited != nullptr) {
        proc::ProcessTable::ProcessSnapshot snap{};
        if (g_table->get_snapshot(pid, snap) && snap.state == proc::State::EXITED) {
            *out_exited = true;
        }
    }
    return ret;
}

// Resultado do despacho para o tratador em assembly: ret em rax, exited
// em rdx (SysV: struct de dois eightbytes -> RAX:RDX). O tratador LSTAR
// testa rdx e desvia para o caminho de volta sem sysret.
// [N2-ABI] POD sem inicializadores de membro: tipo compativel com C
// (clang -Werror=return-type-c-linkage) e devolvido em RAX:RDX pela ABI
// SysV, que o tratador asm exige (GIRA_SYSV_ABI, abaixo).
struct SyscallDispatchResult {
    int64_t ret;
    int64_t exited;
};

// Ponto de entrada C do tratador LSTAR (arch/x86_64/kernel_x86.cpp:
// gira_syscall_entry). Recebe (nr, a0, a1, a2) = (rax, rdi, rsi, rdx) do
// payload e despacha para o processo corrente (g_first_pid).
extern "C" GIRA_SYSV_ABI inline SyscallDispatchResult gira_syscall_dispatch(uint64_t nr, uint64_t a0,
                                                                            uint64_t a1,
                                                                            uint64_t a2) noexcept {
    SyscallDispatchResult out{GIRA_EINVAL, 0};
    bool exited = false;
    out.ret = dispatch_syscall(g_first_pid, static_cast<uint32_t>(nr), a0, a1, a2, &exited);
    out.exited = exited ? 1 : 0;
    return out;
}

// Simulacao host do tratador LSTAR: recebe os registradores como o payload
// os deixa (rax=nr, rdi=a0, rsi=a1, rdx=a2) e devolve o retorno (rax).
// O gate usa esta funcao — o `syscall` real nao existe no host.
inline int64_t simulate_x86_syscall_entry(uint32_t pid, uint64_t rax_nr, uint64_t rdi_a0,
                                          uint64_t rsi_a1, uint64_t rdx_a2,
                                          bool* out_exited) noexcept {
    return dispatch_syscall(pid, static_cast<uint32_t>(rax_nr), rdi_a0, rsi_a1, rdx_a2, out_exited);
}

// ---------------------------------------------------------------------------
// Passo 3 — roteamento SVC ARM64 (um so dispatcher)
// ---------------------------------------------------------------------------

// Decide se um SVC deve ser roteado para a ProcessTable: SVC #0 originado
// em EL0 (is_svc0_from_el0 + SPSR EL0t valido) E um processo de usuario
// corrente. O svc #0x22 do arch_yield (kernel, EL1) tem imm16 != 0 e NUNCA
// cai aqui — ele segue para o resched em on_sync (kernel_arm64.cpp:556-557).
inline bool route_el0_svc_to_table(uint64_t esr, uint64_t spsr, uint32_t current_pid) noexcept {
    return current_pid != 0u && el0_arm64::is_svc0_from_el0(esr) &&
           el0_arm64::is_valid_el0_spsr(spsr);
}

// Roteamento SVC ARM64: extrai (x8, x0, x1, x2) do trap frame, despacha
// para a ProcessTable e grava o retorno em x0. Usado por on_el0_svc0
// (producao) e pelo gate (com um frame fabricado).
// [N2-ELR] O ERET volta para o ELR_EL1, que no SVC64 (EC 0x15) JA aponta
// para a instrucao seguinte ao `svc` (ARM ARM: preferred return address
// de uma Supervisor Call). O antigo `tf.elr_el1 += 4` (P0-2 seg) pulava a
// instrucao apos o svc: no QEMU o `mov x8, #1` (EXIT) era saltado, o
// segundo svc virava WRITE e o EL0 caia no `brk`/instrucao indefinida.
// Diferente do x86, onde o RCX do `syscall` tambem ja e a proxima RIP.
inline int64_t dispatch_el0_svc(uint32_t pid, el0_arm64::El0TrapFrame& tf, bool* out_exited) noexcept {
    const el0_arm64::SyscallArgs args = el0_arm64::extract_svc_args(tf);
    const int64_t ret = dispatch_syscall(pid, args.nr, args.a0, args.a1, args.a2, out_exited);
    el0_arm64::set_svc_return(tf, ret);
    return ret;  // [N2-ELR] ELR intocado: ja e a instrucao seguinte.
}

// [P0-1 hon] A decisao de roteamento que a producao REALMENTE toma:
// route_el0_svc_to_table(esr, spsr, first_pid()). on_el0_svc0 usa esta
// funcao (nao duplica a condicao); o gate testa ESTA decisao.
inline bool route_production_svc(uint64_t esr, uint64_t spsr) noexcept {
    return route_el0_svc_to_table(esr, spsr, g_first_pid);
}

// [P1-3 seg] Caminho de volta por falta: marca o primeiro processo como
// KILLED a partir de um FaultContext ja decodificado pelo tratador de
// excecao (x86_64 #PF/#UD/#GP ou ARM64 abort/BRK) e devolve true quando
// o lancador deve ser restaurado (o processo morreu). Devolve false
// quando nao ha primeiro processo, quando o pid nao e o dele, ou quando
// a falta foi resolvida sem matar (o tratador segue o caminho normal).
// O chamador (on_exception / on_sync) restaura o lancador apos o true;
// e ele quem decrementa a profundidade do tratador antes (o restore
// desvia do epilogo comum).
inline bool note_first_process_fault(uint32_t pid, const pf::FaultContext& ctx) noexcept {
    if (g_table == nullptr || g_first_pid == 0u || pid != g_first_pid) {
        return false;
    }
    const pf::FaultResult res = g_table->handle_user_fault(pid, ctx);
    return res.action == pf::Action::KILL_USER_PROCESS;
}

// [P2-1 seg] sysretq com RIP invalido (RCX nao canonico de usuario):
// o processo tentou voltar para um endereco que o SYSRET nao pode
// entregar. Marca KILLED (PROTECTION) e restaura o lancador; nunca
// executa sysretq com RCX invalido (que daria #GP em Ring 0).
extern "C" [[noreturn]] GIRA_SYSV_ABI inline void gira_ring3_kill_bad_sysret() noexcept {
    if (g_table != nullptr && g_first_pid != 0u) {
        static_cast<void>(g_table->mark_killed(g_first_pid, pf::FaultReason::PROTECTION));
    }
    gira_ring3_restore_launcher();
}

// [P1-1 hon] Watchdog do lancador. Chamado pela telemetria de 1 s da
// thread 0 (kernel_step) com o tempo atual em ms. Se o primeiro processo
// ainda esta vivo (READY/RUNNING) apos RING3_WATCHDOG_TIMEOUT_MS sem
// EXIT, marca KILLED (TIMEOUT) e imprime a linha de timeout. O boot
// segue; a thread lancadora continua preemptivel (o timer funciona no
// desenho de raiz unica) e e reclamada quando o processo sair — ou fica
// estacionada em Ring 3 se o processo nunca sair, sem travar o resto do
// sistema. Sem relogio registrado, nao faz nada. Idempotente.
inline void watchdog_check(uint64_t now_ms) noexcept {
    if (g_table == nullptr || g_first_pid == 0u || !g_launch_started ||
        g_clock_ms == nullptr || g_exit_line_printed) {
        return;
    }
    if (now_ms < g_launch_start_ms ||
        now_ms - g_launch_start_ms <= RING3_WATCHDOG_TIMEOUT_MS) {
        return;
    }
    proc::ProcessTable::ProcessSnapshot snap{};
    if (!g_table->get_snapshot(g_first_pid, snap)) {
        return;
    }
    if (snap.state != proc::State::READY && snap.state != proc::State::RUNNING) {
        return;
    }
    if (g_table->mark_killed(g_first_pid, pf::FaultReason::TIMEOUT)) {
        report_first_process_exit();
    }
}

// ---------------------------------------------------------------------------
// Passo 2/4 — contexto salvo do lancador (caminho de volta, estilo setjmp)
// ---------------------------------------------------------------------------
// O lancador (thread dedicada) salva seu contexto ANTES de entrar em Ring 3
// / EL0. No EXIT, o tratador de syscall restaura esse contexto em vez de
// retomar o processo: a thread lancadora "volta" do save com valor 1.
// Disciplina (a mesma do setjmp): entre o save e o restore, nenhum local
// da thread lancadora pode ser lido como se tivesse o valor pos-save —
// apos o restore, todos os locais voltam aos valores do save. Por isso o
// caminho pos-restore so le globais (g_first_pid, snapshot da tabela).
// O RSP do chamador e capturado pelo chamador (o prologo desta funcao pode
// empurrar rbp/x29 e invalidar [rsp]); o RIP vem de __builtin_return_address.
#if defined(__x86_64__)
struct LauncherContext {
    // Layout verificado por static_assert abaixo (o asm de restore le
    // estes offsets literalmente — mudar a ordem quebra o caminho de volta).
    uint64_t rbx = 0, rbp = 0, r12 = 0, r13 = 0, r14 = 0, r15 = 0, rsp = 0, rip = 0;
    // [P1-1 seg] CR3 e RFLAGS do lancador: o restore recarrega o CR3 do
    // kernel ANTES do salto e restaura RFLAGS (IF) antes de voltar. No
    // host, o CR3 nao e lido nem recarregado (privilegiado); o campo fica
    // 0 e o restore de CR3 so o CI/QEMU prova.
    uint64_t cr3 = 0, rflags = 0;
};
static_assert(__builtin_offsetof(LauncherContext, rbx) == 0 &&
                  __builtin_offsetof(LauncherContext, rsp) == 48 &&
                  __builtin_offsetof(LauncherContext, rip) == 56 &&
                  __builtin_offsetof(LauncherContext, cr3) == 64 &&
                  __builtin_offsetof(LauncherContext, rflags) == 72,
              "offsets do LauncherContext x86_64 (asm de save/restore)");
#elif defined(__aarch64__)
struct LauncherContext {
    // Layout verificado por static_assert abaixo. x19@0 ... x28@72,
    // x29@80, sp@88, lr@96, daif@104, ttbr0@112, sp_el0@120.
    // [P1-6 seg] DAIF/TTBR0/SP_EL0: o restore os restaura antes do `br`.
    uint64_t x19 = 0, x20 = 0, x21 = 0, x22 = 0, x23 = 0, x24 = 0, x25 = 0, x26 = 0, x27 = 0,
             x28 = 0, x29 = 0, sp = 0, lr = 0, daif = 0, ttbr0 = 0, sp_el0 = 0;
};
static_assert(__builtin_offsetof(LauncherContext, x19) == 0 &&
                  __builtin_offsetof(LauncherContext, x29) == 80 &&
                  __builtin_offsetof(LauncherContext, sp) == 88 &&
                  __builtin_offsetof(LauncherContext, lr) == 96 &&
                  __builtin_offsetof(LauncherContext, daif) == 104 &&
                  __builtin_offsetof(LauncherContext, ttbr0) == 112 &&
                  __builtin_offsetof(LauncherContext, sp_el0) == 120,
              "offsets do LauncherContext AArch64 (asm de save/restore)");
#else
struct LauncherContext {
    uint64_t reserved[16]{};
};
#endif

inline LauncherContext g_launcher_ctx{};
inline bool g_launcher_ctx_saved = false;

#if defined(GIRAOS_BARE_METAL) && defined(__x86_64__)
// [N2-CTX] Implementacao real em asm (arch/x86_64/kernel_x86.cpp).
extern "C" GIRA_SYSV_ABI __attribute__((returns_twice)) int gira_ring3_ctx_save(LauncherContext* ctx);
extern "C" [[noreturn]] GIRA_SYSV_ABI void gira_ring3_ctx_restore(const LauncherContext* ctx);
// [N2-RSP0] Liga/desliga a pilha kernel dedicada ao Ring 3 (TSS.rsp0).
extern "C" void gira_ring3_use_user_kstack(bool on);
#endif

// Salva o contexto do lancador. Retorna 0 na primeira passagem e 1 quando
// restaurado pelo tratador de EXIT. NUNCA inline (o [rsp] do prologo nao e
// o endereco de retorno do chamador — ver o probe do relatorio).
__attribute__((noinline, returns_twice)) inline int save_launcher_context(LauncherContext* ctx,
                                                           uint64_t caller_rsp) noexcept {
    if (ctx == nullptr) {
        return 0;
    }
#if defined(__x86_64__)
    ctx->rip = reinterpret_cast<uint64_t>(__builtin_return_address(0));
    ctx->rsp = caller_rsp;
#elif defined(__aarch64__)
    ctx->lr = reinterpret_cast<uint64_t>(__builtin_return_address(0));
    ctx->sp = caller_rsp;
#else
    (void)caller_rsp;
#endif
#if defined(__x86_64__)
    asm volatile(
        "movq %%rbx, 0(%0)\n\t" "movq %%rbp, 8(%0)\n\t"
        "movq %%r12, 16(%0)\n\t" "movq %%r13, 24(%0)\n\t"
        "movq %%r14, 32(%0)\n\t" "movq %%r15, 40(%0)\n\t"
        // [P1-1 seg] RFLAGS (IF) do lancador. pushfq e permitido no host.
        "pushfq\n\t" "popq %%rax\n\t" "movq %%rax, 72(%0)\n\t"
        : : "r"(ctx) : "rax", "memory");
#if defined(GIRAOS_BARE_METAL)
    // [P1-1 seg] CR3 do kernel. Leitura de CR3 e privilegiada: SO em
    // bare metal. No host, ctx->cr3 fica 0 e o restore nao o recarrega
    // (o gate nao prova o restore de CR3 no host — so o CI/QEMU prova).
    asm volatile(
        "movq %%cr3, %%rax\n\t" "movq %%rax, 64(%0)\n\t"
        : : "r"(ctx) : "rax", "memory");
#endif
#elif defined(__aarch64__)
    asm volatile(
        "str x19, [%0, #0]\n\t"  "str x20, [%0, #8]\n\t"
        "str x21, [%0, #16]\n\t" "str x22, [%0, #24]\n\t"
        "str x23, [%0, #32]\n\t" "str x24, [%0, #40]\n\t"
        "str x25, [%0, #48]\n\t" "str x26, [%0, #56]\n\t"
        "str x27, [%0, #64]\n\t" "str x28, [%0, #72]\n\t"
        "str x29, [%0, #80]\n\t"
        // [P1-6 seg] DAIF/TTBR0/SP_EL0 do lancador. NUNCA montado neste
        // sandbox (sem assembler AArch64): os offsets sao os do struct
        // acima (static_assert) e a sintaxe so o CI prova (P1-3 hon.).
        "mrs x9, daif\n\t" "str x9, [%0, #104]\n\t"
        "mrs x9, ttbr0_el1\n\t" "str x9, [%0, #112]\n\t"
        "mrs x9, sp_el0\n\t" "str x9, [%0, #120]\n\t"
        : : "r"(ctx) : "x9", "memory");
#else
    (void)ctx;
#endif
    g_launcher_ctx_saved = true;
    // [N2-IPA] Retorno opaco: o restore volta aqui com 1 em rax/x0, mas o
    // g++ -O2 via a constante 0 e propagava (clone .isra) para o chamador,
    // que eliminava o ramo `resumed != 0` — o gate ficava em laco infinito.
    int first_pass = 0;
    asm volatile("" : "+r"(first_pass) : : "memory");
    return first_pass;
}

// Restaura o contexto salvo por save_launcher_context. [[noreturn]]: o
// fluxo continua no ponto do save, com valor de retorno 1. So pode ser
// chamada apos um save na mesma thread (pre-condicao do lancador — o
// unico codigo Ring 3/EL0 e o processo do lancador).
[[noreturn]] inline void restore_launcher_context(const LauncherContext* ctx) noexcept {
#if defined(__x86_64__)
#if defined(GIRAOS_BARE_METAL)
    gira_ring3_ctx_restore(ctx);
#else
    // Host: sem acesso a CR3 (privilegiado). O resto do mecanismo e o
    // mesmo; o restore de CR3 so o CI/QEMU prova.
    asm volatile(
        "movq 0(%0), %%rbx\n\t" "movq 8(%0), %%rbp\n\t"
        "movq 16(%0), %%r12\n\t" "movq 24(%0), %%r13\n\t"
        "movq 32(%0), %%r14\n\t" "movq 40(%0), %%r15\n\t"
        "movq 56(%0), %%r11\n\t"
        "movq 72(%0), %%r10\n\t" "pushq %%r10\n\t" "popfq\n\t"
        "movq 48(%0), %%rsp\n\t"
        "movl $1, %%eax\n\t" "jmp *%%r11\n\t"
        // [N2-CTX] ctx fixo em rdi: o asm escreve r10/r11/rax, e com "r" o
        // compilador podia escolher um deles para o ponteiro.
        : : "D"(ctx) : "memory");
#endif
#elif defined(__aarch64__)
    register const LauncherContext* ctx_x0 asm("x0") = ctx;
    asm volatile(
        "ldp x19, x20, [%0, #0]\n\t"  "ldp x21, x22, [%0, #16]\n\t"
        "ldp x23, x24, [%0, #32]\n\t" "ldp x25, x26, [%0, #48]\n\t"
        "ldp x27, x28, [%0, #64]\n\t" "ldr x29, [%0, #80]\n\t"
        "ldr x9, [%0, #96]\n\t"  "ldr x10, [%0, #88]\n\t"
        // [P1-6 seg] Restaura DAIF/TTBR0/SP_EL0 do lancador antes do `br`:
        // sem isso a thread voltaria com interrupcoes mascaradas (o SVC e
        // tomado com DAIF mascarado) e com TTBR0/SP_EL0 do processo morto.
        // NUNCA montado neste sandbox: so o CI prova (P1-3 hon.).
        "ldr x11, [%0, #104]\n\t" "msr daif, x11\n\t"
        "ldr x12, [%0, #112]\n\t" "msr ttbr0_el1, x12\n\t"
        "ldr x13, [%0, #120]\n\t" "msr sp_el0, x13\n\t"
        "tlbi vmalle1is\n\t" "dsb ish\n\t" "isb\n\t"
        "mov sp, x10\n\t" "mov x0, #1\n\t" "br x9\n\t"
        // [N2-CTX] ctx fixo em x0: o asm escreve x9..x13 antes do ultimo
        // uso do ponteiro; com "r" o compilador podia escolher um deles.
        : : "r"(ctx_x0) : "memory");
#else
    (void)ctx;
    __builtin_trap();
#endif
    __builtin_unreachable();
}

// Ponto de entrada C do caminho de volta, chamado pelo tratador LSTAR
// (asm) e pelo roteamento SVC ARM64. Pre-condicao: save feito pelo
// lancador; sem contexto salvo, falha alto (ud2 -> #UD -> panico do
// nucleo) em vez de saltar para o endereco 0.
extern "C" [[noreturn]] GIRA_SYSV_ABI inline void gira_ring3_restore_launcher() noexcept {
#if defined(__x86_64__)
    if (!g_launcher_ctx_saved || g_launcher_ctx.rip == 0u) {
        __builtin_trap();
    }
#elif defined(__aarch64__)
    if (!g_launcher_ctx_saved || g_launcher_ctx.lr == 0u) {
        __builtin_trap();
    }
#else
    __builtin_trap();
#endif
    restore_launcher_context(&g_launcher_ctx);
}

// ---------------------------------------------------------------------------
// P0-1 seg — espelho das paginas do processo na raiz do kernel (x86_64)
// ---------------------------------------------------------------------------
// Desenho B' (raiz unica): o lancador entra em Ring 3 com o CR3 DO KERNEL
// (mapa identidade) e as paginas do processo espelhadas nele com U/S=1.
// O espelho e feito por pagina, a partir da enumeracao exata do VmmSpace
// (for_each_process_page): nenhuma varredura do espaco de enderecos, e a
// pagina de guarda NUNCA e espelhada (um estouro de pilha do usuario tem
// que falhar, nao corromper).
//   MapFn(va, paddr, perms_sem_USER) -> bool: em producao, gira_ring3_
//   mirror_page() (arch/x86_64/kernel_x86.cpp, escreve o leaf na g_pml4);
//   no gate host, um lambda que mapeia num VmmSpace modelo da raiz do
//   kernel. A logica de enumeracao/permissoes e A MESMA nos dois casos.
// Devolve o numero de paginas espelhadas, ou -1 na primeira falha.
template <typename MapFn>
inline int64_t mirror_process_pages(uint32_t pid, MapFn&& map_fn) noexcept {
    if (g_table == nullptr) {
        return -1;
    }
    int64_t mirrored = 0;
    bool failed = false;
    g_table->for_each_process_page(pid, [&](uint64_t va, uint64_t pa, uint32_t perms,
                                            uint64_t /*raw*/) {
        if (failed) {
            return;
        }
        if ((perms & vmm::PERM_GUARD) != 0u) {
            return;  // guarda: nunca espelhada.
        }
        const uint32_t kern_perms = perms & ~vmm::PERM_USER;
        if (!map_fn(va, pa, kern_perms)) {
            failed = true;
            return;
        }
        ++mirrored;
    });
    return failed ? -1 : mirrored;
}

// Desfaz o espelho (apos o EXIT, na volta do lancador). Melhor esforco:
// uma falha aqui nao trava o boot — as paginas ficam mapeadas ate o fim
// do boot, sem codigo de usuario rodando sobre elas.
template <typename UnmapFn>
inline int64_t unmirror_process_pages(uint32_t pid, UnmapFn&& unmap_fn) noexcept {
    if (g_table == nullptr) {
        return -1;
    }
    int64_t removed = 0;
    g_table->for_each_process_page(pid, [&](uint64_t va, uint64_t /*pa*/, uint32_t perms,
                                            uint64_t /*raw*/) {
        if ((perms & vmm::PERM_GUARD) != 0u) {
            return;
        }
        if (unmap_fn(va)) {
            ++removed;
        }
    });
    return removed;
}

// Funcoes bare-metal x86_64 (arch/x86_64/kernel_x86.cpp, so com
// GIRAOS_BARE_METAL): prontidao da raiz do kernel, seu CR3, e o
// espelho/desespelho de UMA pagina na g_pml4. No host nao existem —
// launch_first_process so as chama sob GIRAOS_BARE_METAL.
#if defined(GIRAOS_BARE_METAL) && (defined(__x86_64__) || defined(__aarch64__))
extern "C" bool gira_ring3_kernel_root_ready();
extern "C" uint64_t gira_ring3_kernel_cr3();
extern "C" bool gira_ring3_mirror_page(uint64_t va, uint64_t paddr, uint32_t perms);
extern "C" bool gira_ring3_unmirror_page(uint64_t va);
#endif

// Valida o quadro de entrada ANTES de set_first_pid (P2-5): entry e
// stack canonicos de usuario, stack alinhada a 16 e raiz nao nula. Pura
// (sem estado global): o gate a testa direto com valores invalidos.
inline bool validate_launch_frame(vmm::Arch arch, uint64_t entry, uint64_t stack_top,
                                  uint64_t root) noexcept {
    if (root == 0u) {
        return false;
    }
    if (arch == vmm::Arch::X86_64) {
        ring3_x86::IretFrame frame{};
        return ring3_x86::build_iret_frame(entry, stack_top, frame);
    }
    if (arch == vmm::Arch::ARM64) {
        el0_arm64::El0TrapFrame tf{};
        return el0_arm64::build_el0_frame(entry, stack_top, tf);
    }
    return false;
}

// ---------------------------------------------------------------------------
// Passo 4 — lancador do primeiro processo
// ---------------------------------------------------------------------------

// Entrada em Ring 3 / EL0. `root` e o valor pronto para CR3 (x86_64:
// [P0-1 seg] o CR3 DO KERNEL — raiz unica com as paginas do usuario
// espelhadas — e NAO o VmmSpace::cr3_value() do processo) ou TTBR0_EL1
// (ARM64, VmmSpace::ttbr0_value). Em bare metal a entrada NUNCA retorna (o retorno e via
// restore_launcher_context no tratador de EXIT); no stub host ela retorna
// apos simular o payload.
struct LaunchHooks {
    void (*enter)(void* ctx, uint32_t pid, uint64_t root, uint64_t entry, uint64_t stack_top) = nullptr;
    void* enter_ctx = nullptr;
};

#if defined(GIRAOS_BARE_METAL)
#if defined(__x86_64__)
// Entrada de producao x86_64: quadro iretq + enter_ring3_iretq.
// `root` aqui e o CR3 do kernel (desenho B'): enter_ring3_iretq constroi
// o quadro iretq ANTES de qualquer escrita em CR3 e recarrega o mesmo
// CR3 (flush de TLB — as paginas espelhadas passam a valer).
inline void enter_x86_production(void* /*ctx*/, uint32_t /*pid*/, uint64_t root, uint64_t entry,
                                 uint64_t stack_top) noexcept {
    ring3_x86::IretFrame frame{};
    if (!ring3_x86::build_iret_frame(entry, stack_top, frame)) {
        return;  // nunca acontece: o lancador ja validou o quadro.
    }
    gira_ring3_use_user_kstack(true);           // [N2-RSP0] TSS.rsp0 dedicado
    ring3_x86::enter_ring3_iretq(root, frame);  // [[noreturn]]
}
#elif defined(__aarch64__)
// Entrada de producao ARM64: quadro EL0 + enter_el0_eret.
inline void enter_arm64_production(void* /*ctx*/, uint32_t /*pid*/, uint64_t root, uint64_t entry,
                                   uint64_t stack_top) noexcept {
    el0_arm64::El0TrapFrame tf{};
    if (!el0_arm64::build_el0_frame(entry, stack_top, tf)) {
        return;  // nunca acontece: o lancador ja validou o quadro.
    }
    el0_arm64::enter_el0_eret(root, tf);  // [[noreturn]]
}
#endif
#endif

// Hooks de producao (bare metal). No host/simulador, enter == nullptr e o
// lancador falha com "sem entrada (hook nulo)" — o gate fornece stubs.
inline LaunchHooks production_hooks() noexcept {
    LaunchHooks hooks{};
#if defined(GIRAOS_BARE_METAL)
#if defined(__x86_64__)
    hooks.enter = enter_x86_production;
#elif defined(__aarch64__)
    hooks.enter = enter_arm64_production;
#endif
#endif
    return hooks;
}

// Linha de falha visivel na serial; o boot SEMPRE segue (nunca panico).
inline void report_launch_failure(const char* reason) noexcept {
    if (g_serial_sink == nullptr || reason == nullptr) {
        return;
    }
    char line[128];
    size_t pos = 0;
    detail::append_str(line, sizeof(line), pos, "[GiraOS] primeiro processo: FALHOU (");
    detail::append_str(line, sizeof(line), pos, reason);
    detail::append_str(line, sizeof(line), pos, ")\n");
    g_serial_sink(line);
}

enum class LaunchFail : uint8_t {
    NONE = 0,
    NO_TABLE,
    NO_SERIAL,
    UNSUPPORTED_ARCH,
    NO_ENTER_HOOK,
    ELF_INVALID,
    CREATE_FAILED,
    NO_PROCESS,
    BAD_FRAME,
    NO_KERNEL_ROOT,  // x86_64 sem paginacao propria (g_pml4 == 0): sem espelho seguro
    MIRROR_FAILED,   // espelho de pagina na raiz do kernel falhou
};

struct LaunchOutcome {
    bool entered = false;  // true: a entrada retornou normalmente (stub host)
    LaunchFail fail = LaunchFail::NONE;
    uint32_t pid = 0;
    proc::ProcErr create_err = proc::ProcErr::OK;
};

// Espelha as paginas do processo para o lancador e, na falha, desfaz o
// espelho parcial ANTES de o processo ser destruido (P1-2 seg): sem a
// limpeza, as paginas ja espelhadas ficariam na raiz do kernel como
// entradas U/S=1 para fisicos liberados pelo destroy_process — aliases
// acessiveis a usuario para memoria do kernel (latente em v4.5.0,
// single-shot; P0 numa L2 multi-processo). A limpeza usa o mesmo unmap_fn
// do desespelho normal; paginas alem do ponto de falha nunca foram
// espelhadas e o unmap as ignora (o unmirror falha sem tocar quando nao
// ha slot da VA). Devolve LaunchFail::NONE no sucesso, MIRROR_FAILED na
// falha (com o espelho parcial ja desfeito).
template <typename MapFn, typename UnmapFn>
inline LaunchFail mirror_for_launch(uint32_t pid, MapFn&& map_fn, UnmapFn&& unmap_fn) noexcept {
    if (mirror_process_pages(pid, map_fn) < 0) {
        static_cast<void>(unmirror_process_pages(pid, unmap_fn));
        return LaunchFail::MIRROR_FAILED;
    }
    return LaunchFail::NONE;
}

// Constroi o ELF minimo da arquitetura, cria o processo e entra nele.
// Falha em qualquer sub-passo -> motivo na serial + retorno (boot segue).
// Em bare metal, o sucesso nunca retorna por aqui: o EXIT restaura o
// contexto da thread lancadora (save_launcher_context).
// Ordem (P2-5): create -> get_launch_info (snapshot sob lock) -> valida
// o quadro -> SO ENTAO set_first_pid -> espelho (x86_64) -> enter. Uma
// falha apos o create DESTROI o processo (nada de slot READY vazado nem
// de first_pid apontando para um processo que nunca entrou em Ring 3).
inline LaunchOutcome launch_first_process(vmm::Arch arch, const LaunchHooks& hooks) noexcept {
    LaunchOutcome out{};
    if (g_serial_sink == nullptr) {
        // Sem serial nao ha como relatar: falha silenciosa, boot segue.
        out.fail = LaunchFail::NO_SERIAL;
        return out;
    }
    if (g_table == nullptr) {
        report_launch_failure("sem tabela de processos");
        out.fail = LaunchFail::NO_TABLE;
        return out;
    }
    const bool is_x86 = (arch == vmm::Arch::X86_64);
    const bool is_arm = (arch == vmm::Arch::ARM64);
    if (!is_x86 && !is_arm) {
        report_launch_failure("arquitetura sem suporte");
        out.fail = LaunchFail::UNSUPPORTED_ARCH;
        return out;
    }
    if (hooks.enter == nullptr) {
        report_launch_failure("sem entrada (hook nulo)");
        out.fail = LaunchFail::NO_ENTER_HOOK;
        return out;
    }
    uint8_t elf[16384]{};
    size_t elf_len = 0;
    if (is_x86) {
        elf_len = ring3_x86::build_minimal_x86_elf64(elf, sizeof(elf));
    } else {
        elf_len = el0_arm64::build_minimal_arm64_elf64(elf, sizeof(elf));
    }
    if (elf_len == 0u) {
        report_launch_failure("ELF minimo invalido");
        out.fail = LaunchFail::ELF_INVALID;
        return out;
    }
    uint32_t pid = 0u;
    const proc::ProcErr err = g_table->create_from_elf64(arch, elf, elf_len, &pid);
    out.pid = pid;
    out.create_err = err;
    if (err != proc::ProcErr::OK || pid == 0u) {
        char reason[48];
        size_t pos = 0;
        detail::append_str(reason, sizeof(reason), pos, "create_from_elf64=");
        detail::append_i64(reason, sizeof(reason), pos,
                           static_cast<int64_t>(static_cast<int32_t>(err)));
        report_launch_failure(reason);
        out.fail = LaunchFail::CREATE_FAILED;
        return out;
    }
    // Falha daqui em diante: destroi o processo antes de retornar.
    proc::ProcessTable::LaunchInfo info{};
    if (!g_table->get_launch_info(pid, info)) {
        static_cast<void>(g_table->destroy_process(pid));
        report_launch_failure("processo nao encontrado apos create");
        out.fail = LaunchFail::NO_PROCESS;
        return out;
    }
    uint64_t root = 0;
    if (is_x86) {
        // [P0-1 seg] Desenho B': a entrada usa o CR3 DO KERNEL (raiz
        // unica), nao o CR3 do processo. O VmmSpace do processo continua
        // sendo o modelo de validacao (copy_from_user, W^X); o que
        // executa e a raiz do kernel + paginas do usuario espelhadas.
        root = info.root_phys;  // raiz do processo (so para validacao)
        if (!validate_launch_frame(arch, info.user_entry, info.user_stack_top, root)) {
            static_cast<void>(g_table->destroy_process(pid));
            report_launch_failure("quadro iretq invalido");
            out.fail = LaunchFail::BAD_FRAME;
            return out;
        }
    } else {
        // ARM64: o TTBR0 do processo valida o quadro; em bare metal a
        // entrada usa o TTBR0 do kernel com espelho ([N2-EL0], abaixo),
        // porque o kernel roda em identidade no TTBR0 (nao ha TTBR1).
        root = el0_arm64::encode_ttbr0(info.root_phys, info.asid);
        if (!validate_launch_frame(arch, info.user_entry, info.user_stack_top, root)) {
            static_cast<void>(g_table->destroy_process(pid));
            report_launch_failure("quadro EL0 invalido");
            out.fail = LaunchFail::BAD_FRAME;
            return out;
        }
    }
    set_first_pid(pid);
#if defined(GIRAOS_BARE_METAL) && (defined(__x86_64__) || defined(__aarch64__))
    // [P0-1 seg] Sem paginacao propria nao ha espelho seguro (as tabelas
    // do firmware nao sao nossas): falha visivel, boot segue.
    if (!gira_ring3_kernel_root_ready()) {
        static_cast<void>(g_table->destroy_process(pid));
        set_first_pid(0u);
        report_launch_failure("sem paginacao propria (sem espelho Ring 3)");
        out.fail = LaunchFail::NO_KERNEL_ROOT;
        return out;
    }
    // Espelha as paginas do processo na raiz do kernel (U/S=1) e entra
    // com o CR3 do kernel. A guarda nao e espelhada (mirror_process_pages).
    // [P1-2 seg] mirror_for_launch desfaz o espelho parcial na falha,
    // ANTES do destroy_process liberar os fisicos (ver o helper acima).
    if (mirror_for_launch(pid, [](uint64_t va, uint64_t pa, uint32_t perms) {
            return gira_ring3_mirror_page(va, pa, perms);
        }, [](uint64_t va) {
            return gira_ring3_unmirror_page(va);
        }) != LaunchFail::NONE) {
        static_cast<void>(g_table->destroy_process(pid));
        set_first_pid(0u);
        report_launch_failure("espelho na raiz do kernel falhou");
        out.fail = LaunchFail::MIRROR_FAILED;
        return out;
    }
    root = gira_ring3_kernel_cr3();
#endif
    if (g_clock_ms != nullptr) {
        g_launch_start_ms = g_clock_ms();
        g_launch_started = true;
    }
    hooks.enter(hooks.enter_ctx, pid, root, info.user_entry, info.user_stack_top);
    out.entered = true;
    return out;
}

// Entrada da thread lancadora (thread dedicada, nunca a thread 0).
// Salva o contexto, lanca o processo e — no caminho de volta do EXIT —
// imprime a linha de termino. Em bare metal, launch_first_process nao
// retorna no sucesso; no stub host, retorna e a linha sai aqui.
inline void launcher_thread_entry(void* /*arg*/) noexcept {
#if defined(__x86_64__)
    uint64_t caller_rsp = 0;
    asm volatile("movq %%rsp, %0" : "=r"(caller_rsp));
#elif defined(__aarch64__)
    uint64_t caller_rsp = 0;
    asm volatile("mov %0, sp" : "=r"(caller_rsp));
#else
    const uint64_t caller_rsp = 0;
#endif
#if defined(GIRAOS_BARE_METAL) && defined(__x86_64__)
    (void)caller_rsp;
    g_launcher_ctx_saved = true;
    const int resumed = gira_ring3_ctx_save(&g_launcher_ctx);
#else
    const int resumed = save_launcher_context(&g_launcher_ctx, caller_rsp);
#endif
    if (resumed != 0) {
#if defined(GIRAOS_BARE_METAL) && defined(__x86_64__)
        gira_ring3_use_user_kstack(false);
#endif
        // Voltamos do tratador de EXIT (restore_launcher_context) ou do
        // caminho de volta por falta (P1-3). A linha de termino sai aqui
        // (EXITED ou KILLED — report_first_process_exit le o snapshot).
        // [P2-6 seg] O contexto salvo morre aqui: um segundo restore
        // saltaria para um contexto morto. Limpa o flag e zera o struct.
        g_launcher_ctx_saved = false;
        report_first_process_exit();
        g_launcher_ctx = LauncherContext{};
#if defined(GIRAOS_BARE_METAL) && (defined(__x86_64__) || defined(__aarch64__))
        // Desfaz o espelho (melhor esforco; o boot segue de qualquer forma).
        if (g_first_pid != 0u) {
            static_cast<void>(unmirror_process_pages(g_first_pid, [](uint64_t va) {
                return gira_ring3_unmirror_page(va);
            }));
            // [PROC-P0-1] Libera frames + slot DEPOIS do desespelho; o pid nao
            // e mais usado apos isto (first_pid zerado).
            const bool freed = (g_table != nullptr) && g_table->destroy_process(g_first_pid);
            set_first_pid(0u);
            g_launch_started = false;
            if (g_serial_sink != nullptr) {
                g_serial_sink(freed ? "[GiraOS] primeiro processo: liberado (frames+slot)\n"
                                    : "[GiraOS] primeiro processo: FALHA ao liberar\n");
            }
        }
#endif
        return;
    }
#if defined(__x86_64__) || defined(__aarch64__)
#if defined(__x86_64__)
    const vmm::Arch arch = vmm::Arch::X86_64;
#else
    const vmm::Arch arch = vmm::Arch::ARM64;
#endif
    const LaunchHooks hooks = production_hooks();
    const LaunchOutcome out = launch_first_process(arch, hooks);
    if (out.entered) {
        report_first_process_exit();
    }
#else
    report_launch_failure("arquitetura sem suporte");
    return;
#endif
    // Se out.fail != NONE, o motivo ja foi para a serial e o boot segue.
}

// Cria a thread lancadora apos threads_start() (kernel_init). Falha ao
// criar a thread -> linha na serial, boot segue. Host/simulador ou
// arquitetura sem entrada Ring 3/EL0: nao faz nada.
using ThreadCreateFn = uint32_t (*)(const char* name, void (*entry)(void*), void* arg,
                                    bool start_paused);
inline void start_first_process(ThreadCreateFn thread_create) noexcept {
#if defined(GIRAOS_BARE_METAL) && (defined(__x86_64__) || defined(__aarch64__))
    const uint32_t tid = thread_create("Ring3Primeiro", launcher_thread_entry, nullptr, false);
    if (tid == 0u) {
        report_launch_failure("thread_create falhou");
    }
#else
    // [P2-9 hon] Sem GIRAOS_BARE_METAL o lancador e no-op SILENCIOSO por
    // desenho (o unico caminho de build do EFI e build.sh, que define a
    // macro). Uma linha na serial evita o smoke falhar sem diagnostico
    // se uma rota de build futura esquecer a macro.
    (void)thread_create;
    if (g_serial_sink != nullptr) {
        g_serial_sink("[GiraOS] primeiro processo: desativado (sem GIRAOS_BARE_METAL)\n");
    }
#endif
}

} // namespace ring3
