#pragma once
// GiraLink L1 — A/B + watchdog (ISOLADO, host-testavel).
//
// DIVERGENCIA REGISTRADA: este modulo existe e e testado, mas NAO esta
// integrado no caminho de boot. O bootloader hoje desliga o watchdog UEFI
// (boot/uefi_boot.cpp:542,1025) e nao tem slots A/B (analise 3.8). A
// integracao e L2, apos validacao em QEMU. O agente da L1 RECUSA
// file.patch (op_denied) justamente porque nao ha slot B.
//
// Maquina de estados (agent_spec.md 5):
//   STABLE_A --patch--> TRY_B --heartbeat em 90 s--> PROMOTE_B (B vira estavel)
//   TRY_B --sem heartbeat em 90 s / smoke falhou--> REVERT_A (volta ao A)
//   PROMOTE_B --proximo patch--> TRY_A (o A vira o slot de teste da vez)
// Sem alocacao, sem E/S: so decisoes. O bootloader da L2 le o estado
// persistido e age; aqui so existe a logica + os testes.
#include "../include/types.hpp"  // boot/ -> include/ (os headers de net/giralink/ usam ../../include/)

namespace giralink {

enum class AbSlot : uint8_t { A = 0, B = 1 };
enum class AbState : uint8_t {
    STABLE = 0,    // slot estavel em uso; o outro e o fallback
    TRYING = 1,    // bootado no slot de teste, aguardando heartbeat
    PROMOTED = 2,  // slot de teste virou estavel (transitorio, vira STABLE)
    REVERTED = 3,  // voltou ao estavel apos falha (transitorio, vira STABLE)
};

inline constexpr uint64_t AB_WATCHDOG_MS = 90 * 1000;  // 90 s (agent_spec.md 5)

struct AbWatchdog {
    AbSlot  stable = AbSlot::A;    // slot estavel atual
    AbSlot  trying = AbSlot::A;    // slot sob teste (== stable fora de TRYING)
    AbState state = AbState::STABLE;
    uint64_t try_started_ms = 0;   // inicio do boot no slot de teste
    uint64_t heartbeats = 0;       // heartbeats recebidos durante TRYING

    AbSlot other(AbSlot s) const { return s == AbSlot::A ? AbSlot::B : AbSlot::A; }

    // Um patch assinado chegou: o proximo boot vai para o outro slot.
    // So vale a partir de STABLE (nao ha patch em cima de patch).
    bool start_try(uint64_t now_ms) {
        if (state != AbState::STABLE) return false;
        trying = other(stable);
        state = AbState::TRYING;
        try_started_ms = now_ms;
        heartbeats = 0;
        return true;
    }

    // Heartbeat do agente no slot de teste. Primeiro heartbeat dentro de
    // 90 s = slot saudavel: promove (vira o novo estavel).
    bool heartbeat(uint64_t now_ms) {
        if (state != AbState::TRYING) return false;
        if (now_ms < try_started_ms) return false;
        if (now_ms - try_started_ms > AB_WATCHDOG_MS) return false;  // tarde demais
        ++heartbeats;
        stable = trying;
        state = AbState::PROMOTED;
        return true;
    }

    // Smoke test falhou no slot de teste: reverte na hora, sem esperar 90 s.
    bool smoke_failed() {
        if (state != AbState::TRYING) return false;
        trying = stable;
        state = AbState::REVERTED;
        return true;
    }

    // Tick do bootloader: sem heartbeat em 90 s, volta sozinho ao estavel.
    // Retorna true quando reverteu neste tick.
    bool tick(uint64_t now_ms) {
        if (state != AbState::TRYING) return false;
        if (now_ms >= try_started_ms && now_ms - try_started_ms > AB_WATCHDOG_MS) {
            trying = stable;
            state = AbState::REVERTED;
            return true;
        }
        return false;
    }

    // O bootloader confirmou a promocao/reversao no proximo boot: volta a STABLE.
    void settle() {
        if (state == AbState::PROMOTED || state == AbState::REVERTED) {
            trying = stable;
            state = AbState::STABLE;
        }
    }

    // Slot que o bootloader deve bootar agora.
    AbSlot boot_slot() const { return state == AbState::TRYING ? trying : stable; }
};

} // namespace giralink
