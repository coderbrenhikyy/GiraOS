// Fase 2 — Rodada 2, Parte A (P1/P2 rastreados da Fase 1, .fase1/r3_adv_arch_hooks.md)
//
// P1 (ARCH-05, P2-MEDIO): janela de NMI/#MC em SWAPGS em arch/x86_64/kernel_x86.cpp.
//   O stub comum decidia SWAPGS so pelo RPL do CS interrompido. NMI/#MC podem
//   interromper o stub com IF=0 dentro da janela (entre a entrada e o `swapgs`,
//   ou entre o `swapgs` de saida e o `iretq`): ai o CS ja e de kernel (RPL 0),
//   mas GS_BASE ainda e o de usuario — o tratador aninhado executaria
//   `incl %gs:40` / `movq %gs:0, %rbx` sobre GS de usuario.
//   O fix (producao): entrada paranoica `gira_isr_paranoid` (vetores 2 e 18)
//   que decide pelo proprio GS_BASE via RDMSR (bit 63: 1 = kernel, 0 = usuario),
//   normaliza com WRMSR e marca o bit 8 do slot `vec`; a saida restaura o par
//   (GS_BASE, KERNEL_GS_BASE) com UM UNICO SWAPGS atomico quando a marca esta
//   presente. Este teste REPRODUZ a falha com a logica antiga (modelo passo a
//   passo, antes) e prova que a logica nova fecha a janela em todos os
//   entrelacamentos — inclusive aninhamento NMI-dentro-de-#MC e no estado
//   intermediario (PerCpu, PerCpu) — e amarra o modelo ao assembly real por
//   varredura do fonte (gira_isr_paranoid + RDMSR/WRMSR + marca + masking).
//
// P2 (ordem seal() vs fixups em assembly): kernel/main.cpp sela g_pf_fixups
//   SEM que nenhum codigo de producao tenha registrado fixup; os unicos
//   "fixups" em assembly (gira_msr_rd/wr_insn -> *_fault) sao resolvidos por
//   comparacao direta de RIP em on_exception(), nunca via FixupTable. Ou seja:
//   NAO-PROBLEMA de ordem — nao ha registro tardio para reordenar. O teste
//   prova isso por grep executavel nos fontes de producao + comportamento da
//   FixupTable (registro apos seal() e rejeitado, lookup apos seal() funciona).
//
// O QUE ESTE TESTE NAO PROVA (limites honestos): nao executa o assembly real
// (sem QEMU/hardware); o modelo em host replica a logica do stub passo a
// passo e a varredura confere que o assembly real contem essa logica. A
// janela so existe com NMI/#MC reais, que nao ha como gerar neste host.
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>

#include "kernel/page_fault.hpp"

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

// ---------------------------------------------------------------------------
// Util: leitura de fonte para amarrar o modelo ao codigo real (fail-closed:
// se o arquivo nao abrir, o check falha em vez de passar em silencio).
// ---------------------------------------------------------------------------
std::string read_file_text(const char* rel) {
    std::string base = __FILE__;
    const size_t slash = base.find_last_of('/');
    const std::string dir = (slash == std::string::npos) ? std::string(".")
                                                         : base.substr(0, slash);
    const std::string cands[2] = {std::string(rel), dir + "/../" + rel};
    for (const std::string& p : cands) {
        std::ifstream in(p, std::ios::binary);
        if (!in) continue;
        return std::string(std::istreambuf_iterator<char>(in),
                           std::istreambuf_iterator<char>());
    }
    return std::string();
}

size_t count_occurrences(const std::string& hay, const char* needle) {
    const size_t len = std::strlen(needle);
    if (len == 0 || hay.empty()) return 0;
    size_t n = 0;
    size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += len;
    }
    return n;
}

bool contains(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// P1 — modelo do par (IA32_GS_BASE, IA32_KERNEL_GS_BASE).
// U  = base GS de usuario (0 no boot; tambem testada como TLS alto de usuario).
// K  = PerCpu desta CPU (endereco de kernel, bit 63 == 1).
// ---------------------------------------------------------------------------
constexpr uint64_t kUserGsBase  = 0x00007F0000001000ULL; // TLS de usuario (bit 63 == 0)
constexpr uint64_t kUserGsZero  = 0x0000000000000000ULL; // base de usuario no boot
constexpr uint64_t kKernelGs    = 0xFFFF800000100000ULL; // PerCpu (bit 63 == 1)

struct Msrs {
    uint64_t gs  = 0; // IA32_GS_BASE
    uint64_t kgs = 0; // IA32_KERNEL_GS_BASE
};

inline bool is_kernel_addr(uint64_t a) noexcept { return (a >> 63) != 0ULL; }

inline void swapgs_model(Msrs& s) noexcept {
    const uint64_t t = s.gs;
    s.gs = s.kgs;
    s.kgs = t;
}

// --- Logica ANTIGA (antes do fix): SWAPGS condicional so pelo RPL do CS. ---
// Devolve true se fez swapgs. Na janela, o CS interrompido e de kernel
// (RPL 0) e a logica antiga NAO faz swapgs — mesmo com GS de usuario.
inline bool old_entry_swapgs(Msrs& s, uint32_t interrupted_cs_rpl) noexcept {
    if (interrupted_cs_rpl == 3u) {
        swapgs_model(s);
        return true;
    }
    return false;
}

inline bool old_exit_swapgs(Msrs& s, uint32_t return_cs_rpl) noexcept {
    return old_entry_swapgs(s, return_cs_rpl);
}

// --- Logica NOVA (gira_isr_paranoid): passo a passo, fiel ao assembly. ---
// Passos: 0 = le GS_BASE; 1 = le KERNEL_GS_BASE; 2 = WRMSR GS_BASE;
// 3 = WRMSR KERNEL_GS_BASE (marca). `nested` (se dado) roda apos o passo
// `inject_step`, simulando NMI/#MC aninhado no meio da sequencia.
// Devolve `changed` (true = normalizou GS e marcou o bit 8 de `vec`).
bool new_paranoid_entry_steps(Msrs& s, int inject_step,
                              const std::function<void(Msrs&)>& nested) {
    const uint64_t cur = s.gs; // passo 0: RDMSR IA32_GS_BASE
    if (is_kernel_addr(cur)) {
        if (inject_step == 0 && nested) nested(s);
        return false; // GS ja e de kernel: nada a normalizar, sem marca
    }
    if (inject_step == 0 && nested) nested(s);
    const uint64_t other = s.kgs; // passo 1: RDMSR IA32_KERNEL_GS_BASE
    if (inject_step == 1 && nested) nested(s);
    s.gs = other; // passo 2: WRMSR IA32_GS_BASE = PerCpu; estado (K, K)
    if (inject_step == 2 && nested) nested(s);
    s.kgs = cur; // passo 3: WRMSR IA32_KERNEL_GS_BASE = base de usuario; (K, U)
    if (inject_step == 3 && nested) nested(s);
    return true; // changed: saida deve restaurar com SWAPGS
}

// Saida paranoica: UM UNICO SWAPGS atomico quando `changed` (sem janela).
inline void new_paranoid_exit(bool changed, Msrs& s) noexcept {
    if (changed) swapgs_model(s);
}

// Um ciclo paranoico completo (entrada + corpo + saida). Devolve true se o
// corpo rodou com GS de kernel e o par voltou exatamente ao estado anterior.
bool nested_paranoid_cycle(Msrs& s, bool& handler_saw_kernel_gs) {
    const Msrs before = s;
    const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
    handler_saw_kernel_gs = is_kernel_addr(s.gs);
    new_paranoid_exit(changed, s);
    return s.gs == before.gs && s.kgs == before.kgs;
}

// ---------------------------------------------------------------------------
// P1 — reproducao da falha com a logica antiga (ECC: falha ANTES do fix).
// ---------------------------------------------------------------------------
void test_p1_old_logic_reproduces_bug() {
    // Janela de ENTRADA: interrupcao vinda de Ring 3; o stub ainda nao fez
    // swapgs (GS = U), mas o CS empilhado pela NMI ja e de kernel (RPL 0).
    {
        Msrs s{kUserGsBase, kKernelGs};
        const bool swapped = old_entry_swapgs(s, 0u); // NMI ve CS RPL 0
        check(!swapped, "[P1-repro] logica antiga: NMI na janela de entrada nao faz swapgs");
        check(s.gs == kUserGsBase,
              "[P1-repro] logica antiga: tratador de NMI roda com GS de usuario na janela de entrada (BUG)");
        check(!is_kernel_addr(s.gs),
              "[P1-repro] logica antiga: %gs:40 / %gs:0 do tratador apontam para TLS de usuario");
    }
    // Janela de SAIDA: stub ja fez swapgs (GS = U), prestes a executar iretq.
    {
        Msrs s{kUserGsBase, kKernelGs}; // par apos o swapgs de saida: (U, K)
        const bool swapped = old_entry_swapgs(s, 0u);
        check(!swapped, "[P1-repro] logica antiga: NMI na janela de saida nao faz swapgs");
        check(s.gs == kUserGsBase,
              "[P1-repro] logica antiga: tratador de NMI roda com GS de usuario na janela de saida (BUG)");
    }
    // Base de usuario 0 (valor real no boot): o bug nao depende do valor.
    {
        Msrs s{kUserGsZero, kKernelGs};
        (void)old_entry_swapgs(s, 0u);
        check(s.gs == kUserGsZero,
              "[P1-repro] logica antiga: bug tambem com base GS de usuario == 0 (valor do boot)");
    }
    // Controle: fora da janela a logica antiga acerta (o bug e so na janela).
    {
        Msrs s{kUserGsBase, kKernelGs};
        check(old_entry_swapgs(s, 3u) && s.gs == kKernelGs,
              "[P1-controle] logica antiga acerta para NMI vinda de Ring 3 (RPL 3)");
        Msrs t{kKernelGs, kUserGsBase};
        check(!old_entry_swapgs(t, 0u) && t.gs == kKernelGs,
              "[P1-controle] logica antiga acerta para NMI vinda de Ring 0 fora da janela");
    }
}

// ---------------------------------------------------------------------------
// P1 — logica nova fecha a janela (todos os cenarios + aninhamento).
// ---------------------------------------------------------------------------
void test_p1_new_logic_closes_window() {
    // NMI na janela de ENTRADA (GS = U, CS RPL 0): normaliza, corpo com K,
    // saida restaura (U, K) e o stub externo retoma com GS de usuario — o
    // swapgs dele entao funciona (U -> K) em vez de inverter para U.
    {
        Msrs s{kUserGsBase, kKernelGs};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(changed, "[P1-fix] janela de entrada: entrada paranoica normaliza GS");
        check(s.gs == kKernelGs && s.kgs == kUserGsBase,
              "[P1-fix] janela de entrada: par vira (PerCpu, usuario)");
        check(is_kernel_addr(s.gs),
              "[P1-fix] janela de entrada: corpo do tratador roda com GS de kernel");
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-fix] janela de entrada: saida restaura (usuario, PerCpu)");
    }
    // NMI na janela de SAIDA (no iretq): mesmo comportamento.
    {
        Msrs s{kUserGsBase, kKernelGs};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(changed && s.gs == kKernelGs,
              "[P1-fix] janela de saida (iretq): corpo roda com GS de kernel");
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-fix] janela de saida (iretq): saida restaura par para o iretq");
    }
    // NMI vinda de Ring 3 (caso comum): normaliza e restaura.
    {
        Msrs s{kUserGsBase, kKernelGs};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(changed, "[P1-fix] NMI de Ring 3: normaliza GS");
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-fix] NMI de Ring 3: retorno a Ring 3 com GS de usuario");
    }
    // NMI vinda de Ring 0 fora da janela: nao muda nada, sem marca.
    {
        Msrs s{kKernelGs, kUserGsBase};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(!changed, "[P1-fix] NMI de Ring 0: nao normaliza (GS ja e de kernel)");
        check(s.gs == kKernelGs && s.kgs == kUserGsBase,
              "[P1-fix] NMI de Ring 0: par permanece (PerCpu, usuario)");
        new_paranoid_exit(changed, s);
        check(s.gs == kKernelGs && s.kgs == kUserGsBase,
              "[P1-fix] NMI de Ring 0: saida nao toca no par");
    }
    // Base de usuario 0 (boot) e base TLS alta de usuario (LA48/LA57: o
    // teste e pelo bit 63, nao pelos bits 63:48).
    {
        Msrs s{kUserGsZero, kKernelGs};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(changed && s.gs == kKernelGs,
              "[P1-fix] base GS de usuario == 0 (boot): normaliza");
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsZero, "[P1-fix] base GS de usuario == 0: restaurada");
        Msrs t{0x0001000000000000ULL, kKernelGs}; // bit 48 setado, bit 63 limpo
        check(new_paranoid_entry_steps(t, -1, nullptr) && t.gs == kKernelGs,
              "[P1-fix] base de usuario com bit 48 setado (LA57): ainda classificada como usuario");
    }
    // Estado (PerCpu, 0) de antes da primeira entrada de usuario: nao muda.
    {
        Msrs s{kKernelGs, 0ULL};
        check(!new_paranoid_entry_steps(s, -1, nullptr),
              "[P1-fix] boot (PerCpu, 0): entrada paranoica nao faz nada");
    }
}

// Aninhamento: #MC (ou NMI) dentro da entrada paranoica, em CADA fronteira
// de passo, e dentro do corpo / ao redor da saida. Em todos os casos o
// tratador aninhado roda com GS de kernel e o externo completa correto.
void test_p1_nested_paranoid() {
    for (int inject = 0; inject <= 3; ++inject) {
        Msrs s{kUserGsBase, kKernelGs};
        bool nested_ok = false;
        bool nested_kernel = false;
        const bool changed = new_paranoid_entry_steps(
            s, inject, [&](Msrs& inner) {
                nested_ok = nested_paranoid_cycle(inner, nested_kernel);
            });
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      "[P1-aninhado] #MC aninhado apos passo %d da entrada: roda com GS de kernel e restaura o par",
                      inject);
        check(nested_ok && nested_kernel, msg);
        std::snprintf(msg, sizeof(msg),
                      "[P1-aninhado] #MC aninhado apos passo %d: entrada externa completa com GS de kernel",
                      inject);
        check(changed && s.gs == kKernelGs && s.kgs == kUserGsBase, msg);
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-aninhado] entrada externa: saida restaura o par apos aninhamento");
    }
    // #MC durante o corpo do tratador de NMI (par ja normalizado (K, U)).
    {
        Msrs s{kUserGsBase, kKernelGs};
        const bool changed = new_paranoid_entry_steps(s, -1, nullptr);
        check(changed && s.gs == kKernelGs, "[P1-aninhado] corpo de NMI: GS de kernel");
        bool nested_kernel = false;
        check(nested_paranoid_cycle(s, nested_kernel) && nested_kernel,
              "[P1-aninhado] #MC durante o corpo de NMI: roda com GS de kernel e restaura");
        check(s.gs == kKernelGs && s.kgs == kUserGsBase,
              "[P1-aninhado] #MC durante o corpo de NMI: par externo intacto");
        new_paranoid_exit(changed, s);
        check(s.gs == kUserGsBase, "[P1-aninhado] saida de NMI apos #MC aninhado restaura GS de usuario");
    }
    // NMI ao redor da saida atomica (antes e depois do SWAPGS unico).
    {
        Msrs s{kKernelGs, kUserGsBase}; // par normalizado (K, U), changed
        bool nested_kernel = false;
        check(nested_paranoid_cycle(s, nested_kernel) && nested_kernel,
              "[P1-aninhado] NMI antes do SWAPGS de saida: nao muda nada e restaura");
        new_paranoid_exit(true, s); // SWAPGS atomico -> (U, K)
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-aninhado] SWAPGS de saida restaura (usuario, PerCpu)");
        check(nested_paranoid_cycle(s, nested_kernel) && nested_kernel,
              "[P1-aninhado] NMI depois do SWAPGS de saida: normaliza e restaura");
        check(s.gs == kUserGsBase && s.kgs == kKernelGs,
              "[P1-aninhado] NMI depois do SWAPGS de saida: par final (usuario, PerCpu)");
    }
    // O estado intermediario (PerCpu, PerCpu) e benigno: uma entrada aninhada
    // ve GS de kernel e nao faz nada (nunca confunde PerCpu com usuario).
    {
        Msrs s{kKernelGs, kKernelGs};
        bool nested_kernel = false;
        check(nested_paranoid_cycle(s, nested_kernel) && nested_kernel,
              "[P1-aninhado] estado intermediario (PerCpu, PerCpu): aninhado ve GS de kernel");
        check(s.gs == kKernelGs && s.kgs == kKernelGs,
              "[P1-aninhado] estado intermediario (PerCpu, PerCpu): inalterado pelo aninhado");
    }
}

// A marca no slot `vec` (bit 8) e a mascara: o despacho ve o vetor real.
void test_p1_vec_flag_mask() {
    constexpr uint64_t kFlag = 1ULL << 8;
    check(((2ULL | kFlag) & 0xFFULL) == 2ULL,
          "[P1-mascara] vec NMI marcado (2|0x100) & 0xFF == 2");
    check(((18ULL | kFlag) & 0xFFULL) == 18ULL,
          "[P1-mascara] vec #MC marcado (18|0x100) & 0xFF == 18");
    check((8ULL & 0xFFULL) == 8ULL && (8ULL & kFlag) == 0ULL,
          "[P1-mascara] vec #DF (8, sem marca) nao e confundido com paranoico");
    check((255ULL & kFlag) == 0ULL,
          "[P1-mascara] nenhum vetor real (0..255) tem o bit 8 setado");
    // A saida antiga (por CS de retorno) erraria o retorno para a janela;
    // a saida nova (pela marca) restaura GS de usuario mesmo com CS de kernel.
    {
        Msrs s{kKernelGs, kUserGsBase}; // par normalizado, retorno p/ janela (CS RPL 0)
        (void)old_exit_swapgs(s, 0u);  // saida antiga: nao faz swapgs
        check(s.gs == kKernelGs,
              "[P1-mascara] saida antiga no retorno a janela: deixaria GS de kernel (errado p/ o stub externo)");
        Msrs t{kKernelGs, kUserGsBase};
        new_paranoid_exit(true, t); // saida nova pela marca: SWAPGS
        check(t.gs == kUserGsBase,
              "[P1-mascara] saida nova pela marca: restaura GS de usuario no retorno a janela");
    }
}

// ---------------------------------------------------------------------------
// P1 — amarracao ao assembly real (o modelo acima replica ESTE codigo).
// ---------------------------------------------------------------------------
void test_p1_real_asm_present() {
    const std::string src = read_file_text("arch/x86_64/kernel_x86.cpp");
    check(!src.empty(), "[P1-fonte] arch/x86_64/kernel_x86.cpp legivel pelo teste");
    if (src.empty()) return;
    check(contains(src, "gira_isr_paranoid"),
          "[P1-fonte] existe gira_isr_paranoid");
    check(contains(src, "(gira_v == 2) || (gira_v == 18)"),
          "[P1-fonte] stubs dos vetores 2 (NMI) e 18 (#MC) vao para gira_isr_paranoid");
    check(contains(src, "jmp gira_isr_body"),
          "[P1-fonte] entrada paranoica cai no corpo compartilhado gira_isr_body");
    check(contains(src, "movl $0xC0000101, %ecx   # IA32_GS_BASE") &&
          contains(src, "movl $0xC0000102, %ecx   # IA32_KERNEL_GS_BASE"),
          "[P1-fonte] entrada paranoica usa RDMSR/WRMSR de IA32_GS_BASE e IA32_KERNEL_GS_BASE");
    check(contains(src, "orq $0x100, 24(%rsp)"),
          "[P1-fonte] entrada paranoica marca o bit 8 do slot vec");
    check(contains(src, "testq $0x100, (%rsp)"),
          "[P1-fonte] saida testa o bit 8 de vec para restaurar GS");
    check(contains(src, "kParanoidGsVecFlag"),
          "[P1-fonte] constante kParanoidGsVecFlag definida");
    check(count_occurrences(src, "f->vec & kVecRealMask") >= 5,
          "[P1-fonte] leitores de f->vec mascaram com kVecRealMask (panic/on_exception/dispatch)");
    check(contains(src, "testl $0x80000000, %edx"),
          "[P1-fonte] teste de GS usa o bit 63 (vale para LA48 e LA57), nao os bits 63:48");
}

// ---------------------------------------------------------------------------
// P2 — comportamento da FixupTable (ordem seal/registro).
// ---------------------------------------------------------------------------
void test_p2_fixup_table_order() {
    // Producao: a tabela e selada vazia em kernel_init(); nada registrado.
    pf::FixupTable empty;
    check(empty.size() == 0, "[P2] tabela de producao nasce vazia");
    empty.seal();
    check(empty.is_sealed(), "[P2] seal() de tabela vazia marca selada");
    check(!empty.register_fixup(0xFFFF800000100100ULL, 0xFFFF800000100200ULL),
          "[P2] registro apos seal() e rejeitado (a ordem do boot nao admite registro tardio)");
    check(empty.lookup(0xFFFF800000100100ULL) == 0ULL,
          "[P2] lookup de fixup nunca registrado retorna 0 apos seal()");
    // Ordem correta: registrar ANTES de selar funciona e sobrevive ao seal().
    pf::FixupTable t;
    constexpr uint64_t kCopyPc = 0xFFFF800000100300ULL;
    constexpr uint64_t kFixPc = 0xFFFF800000100400ULL;
    check(t.register_fixup(kCopyPc, kFixPc), "[P2] register_fixup antes de seal() sucede");
    t.seal();
    check(t.lookup(kCopyPc) == kFixPc,
          "[P2] lookup lock-free continua retornando o fixup apos seal()");
    check(!t.register_fixup(0xFFFF800000100500ULL, 0xFFFF800000100600ULL),
          "[P2] register_fixup apos seal() e rejeitado");
    check(!t.register_fixup(kCopyPc, 0xFFFF800000100999ULL),
          "[P2] atualizacao de entrada apos seal() tambem e rejeitada");
    // handle_fault com a tabela selada vazia (caso de producao): #PF de
    // kernel sem fixup vira KERNEL_PANIC, nunca FIXUP silencioso.
    pf::FaultContext ctx = pf::decode_x86_pf(0x1000ULL, kCopyPc, 0ULL, 1u);
    pf::FaultStats stats{};
    const pf::FaultResult r = pf::handle_fault(ctx, &empty, false, false, nullptr, nullptr, &stats);
    check(r.action == pf::Action::KERNEL_PANIC,
          "[P2] tabela selada vazia: #PF de kernel sem fixup vira KERNEL_PANIC (fail-closed)");
}

// ---------------------------------------------------------------------------
// P2 — NAO-PROBLEMA: prova por grep executavel de que nenhum fixup de
// assembly e registrado depois do seal() em producao.
// ---------------------------------------------------------------------------
void test_p2_no_late_asm_fixup() {
    const std::string main_cpp = read_file_text("kernel/main.cpp");
    const std::string kx86 = read_file_text("arch/x86_64/kernel_x86.cpp");
    const std::string uacc = read_file_text("kernel/user_access.hpp");
    const std::string pfh = read_file_text("kernel/page_fault.hpp");
    check(!main_cpp.empty(), "[P2-fonte] kernel/main.cpp legivel pelo teste");
    check(!kx86.empty(), "[P2-fonte] arch/x86_64/kernel_x86.cpp legivel pelo teste");
    check(!uacc.empty(), "[P2-fonte] kernel/user_access.hpp legivel pelo teste");
    check(!pfh.empty(), "[P2-fonte] kernel/page_fault.hpp legivel pelo teste");
    if (main_cpp.empty() || kx86.empty() || uacc.empty() || pfh.empty()) return;

    check(count_occurrences(main_cpp, "g_pf_fixups.seal();") == 1,
          "[P2-fonte] kernel_init() sela g_pf_fixups exatamente uma vez");
    check(count_occurrences(main_cpp, "register_fixup") == 0,
          "[P2-fonte] NENHUM register_fixup em kernel/main.cpp (nada registrado antes nem depois do seal)");
    check(count_occurrences(kx86, "register_fixup") == 0,
          "[P2-fonte] NENHUM register_fixup em kernel_x86.cpp (nenhum fixup de assembly via FixupTable)");
    check(count_occurrences(kx86, "FixupTable") == 0,
          "[P2-fonte] kernel_x86.cpp nem menciona FixupTable");
    check(count_occurrences(uacc, "register_fixup") == 0,
          "[P2-fonte] NENHUM register_fixup em user_access.hpp (nao existe copy_from_user com fixup)");
    check(count_occurrences(pfh, "register_fixup") >= 1,
          "[P2-fonte] a definicao de FixupTable::register_fixup existe (o mecanismo existe; so nao e usado)");
    // Os unicos fixups em assembly sao os de RDMSR/WRMSR seguro, resolvidos
    // por comparacao direta de RIP em on_exception() — fora da FixupTable.
    check(contains(kx86, "gira_msr_rd_insn") && contains(kx86, "gira_msr_wr_insn"),
          "[P2-fonte] fixups de assembly MSR existem como rotulos (gira_msr_*_insn)");
    check(contains(kx86, "f->rip == reinterpret_cast<uint64_t>(gira_msr_rd_insn)"),
          "[P2-fonte] on_exception() resolve o fixup MSR por comparacao de RIP, nao por FixupTable");
    check(contains(pfh, "[P2] INVARIANTE DE ORDEM"),
          "[P2-fonte] page_fault.hpp documenta o invariante de ordem (registrar antes do seal)");
}

} // namespace

int main() {
    test_p1_old_logic_reproduces_bug();
    test_p1_new_logic_closes_window();
    test_p1_nested_paranoid();
    test_p1_vec_flag_mask();
    test_p1_real_asm_present();
    test_p2_fixup_table_order();
    test_p2_no_late_asm_fixup();

    std::fprintf(stderr, "fase1_p1a_test: PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
