// GiraLink L1 — A/B + watchdog (modulo ISOLADO, host-testavel).
//
// Todas as transicoes da maquina de estados (agent_spec.md 5):
// STABLE --patch--> TRYING --heartbeat em 90 s--> PROMOTED --settle--> STABLE
// TRYING --90 s sem heartbeat / smoke falhou--> REVERTED --settle--> STABLE.
// Patch em cima de patch e recusado. O modulo NAO esta integrado no boot
// (divergencia registrada em boot/ab_watchdog.hpp); aqui so a logica.
#include "../include/types.hpp"
#include "../boot/ab_watchdog.hpp"
#include <cstdio>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

int main() {
    using namespace giralink;

    // ---- Estado inicial -------------------------------------------------
    {
        AbWatchdog ab;
        CHECK(ab.state == AbState::STABLE && ab.stable == AbSlot::A && ab.trying == AbSlot::A,
              "init: STABLE no slot A");
        CHECK(ab.boot_slot() == AbSlot::A, "init: boot_slot() = A");
        CHECK(!ab.heartbeat(1000), "init: heartbeat em STABLE recusa");
        CHECK(!ab.smoke_failed(), "init: smoke_failed em STABLE recusa");
        CHECK(!ab.tick(100000), "init: tick em STABLE nao reverte");
        ab.settle();
        CHECK(ab.state == AbState::STABLE, "init: settle em STABLE nao muda nada");
    }

    // ---- Patch A -> B, heartbeat em 45 s promove -------------------------
    {
        AbWatchdog ab;
        CHECK(ab.start_try(1000), "patch A->B: start_try aceita em STABLE");
        CHECK(ab.state == AbState::TRYING && ab.trying == AbSlot::B, "patch A->B: TRYING no B");
        CHECK(ab.boot_slot() == AbSlot::B, "patch A->B: boot_slot() = B (teste)");
        CHECK(!ab.start_try(2000), "patch-on-patch: 2o start_try em TRYING recusa");
        CHECK(ab.trying == AbSlot::B, "patch-on-patch: continua tentando o B");
        CHECK(ab.heartbeat(1000 + 45000), "promote: heartbeat aos 45 s aceita");
        CHECK(ab.state == AbState::PROMOTED && ab.stable == AbSlot::B, "promote: PROMOTED, estavel vira B");
        CHECK(ab.boot_slot() == AbSlot::B, "promote: boot_slot() = B");
        ab.settle();
        CHECK(ab.state == AbState::STABLE && ab.stable == AbSlot::B && ab.trying == AbSlot::B,
              "promote: settle volta a STABLE no B");
    }

    // ---- Alternancia: proximo patch testa o A -----------------------------
    {
        AbWatchdog ab;
        CHECK(ab.start_try(0) && ab.heartbeat(45000), "ciclo: A->B promovido");
        ab.settle();
        CHECK(ab.start_try(100000), "ciclo: 2o patch aceita em STABLE");
        CHECK(ab.trying == AbSlot::A, "ciclo: 2o patch testa o A");
        CHECK(ab.heartbeat(100000 + 89000), "ciclo: heartbeat aos 89 s promove o A");
        CHECK(ab.stable == AbSlot::A, "ciclo: estavel volta a ser A");
        ab.settle();
        CHECK(ab.state == AbState::STABLE && ab.stable == AbSlot::A, "ciclo: STABLE no A de novo");
    }

    // ---- Limite dos 90 s: heartbeat exatamente aos 90 s aceita ------------
    {
        AbWatchdog ab;
        ab.start_try(5000);
        CHECK(ab.heartbeat(5000 + 90000), "limite: heartbeat exatamente aos 90 s aceita (> 90 s, nao >=)");
        CHECK(ab.state == AbState::PROMOTED, "limite: promoveu aos 90 s exatos");
    }
    {
        AbWatchdog ab;
        ab.start_try(5000);
        CHECK(!ab.heartbeat(5000 + 90001), "limite: heartbeat aos 90 s + 1 ms recusa (tarde demais)");
        CHECK(ab.state == AbState::TRYING, "limite: segue TRYING apos heartbeat tardio");
        CHECK(ab.tick(5000 + 90001), "limite: tick apos 90 s reverte");
        CHECK(ab.state == AbState::REVERTED && ab.trying == AbSlot::A && ab.boot_slot() == AbSlot::A,
              "limite: REVERTED volta ao A");
        ab.settle();
        CHECK(ab.state == AbState::STABLE && ab.stable == AbSlot::A, "limite: settle volta a STABLE no A");
    }

    // ---- Sem heartbeat: tick nao reverte antes dos 90 s ---------------------
    {
        AbWatchdog ab;
        ab.start_try(0);
        CHECK(!ab.tick(89999), "tick: aos 89,999 s nao reverte");
        CHECK(!ab.tick(90000), "tick: exatamente aos 90 s nao reverte (> 90 s, nao >=)");
        CHECK(ab.state == AbState::TRYING, "tick: segue TRYING aos 90 s exatos");
        CHECK(ab.tick(90001), "tick: aos 90 s + 1 ms reverte");
        CHECK(ab.state == AbState::REVERTED, "tick: REVERTED");
    }

    // ---- Smoke falhou: reversao imediata ------------------------------------
    {
        AbWatchdog ab;
        ab.start_try(1000);
        CHECK(ab.smoke_failed(), "smoke: falha no slot de teste reverte na hora");
        CHECK(ab.state == AbState::REVERTED && ab.stable == AbSlot::A && ab.boot_slot() == AbSlot::A,
              "smoke: REVERTED ao A sem esperar 90 s");
        ab.settle();
        CHECK(ab.state == AbState::STABLE, "smoke: settle volta a STABLE");
        // Apos reverter, um novo patch pode tentar o B de novo.
        CHECK(ab.start_try(2000) && ab.trying == AbSlot::B, "smoke: novo patch apos reversao testa o B");
    }

    // ---- Heartbeat com relogio voltando ---------------------------------------
    {
        AbWatchdog ab;
        ab.start_try(10000);
        CHECK(!ab.heartbeat(9000), "relogio: heartbeat antes do inicio do try recusa");
        CHECK(ab.state == AbState::TRYING, "relogio: segue TRYING");
    }

    // ---- Heartbeat apos PROMOTED/REVERTED nao vale ----------------------------
    {
        AbWatchdog ab;
        ab.start_try(0);
        CHECK(ab.heartbeat(1000), "pos: heartbeat promove");
        CHECK(!ab.heartbeat(2000), "pos: 2o heartbeat (PROMOTED) recusa");
        CHECK(ab.heartbeats == 1, "pos: exatamente 1 heartbeat contado");
        ab.settle();
        AbWatchdog ab2;
        ab2.start_try(0);
        ab2.smoke_failed();
        CHECK(!ab2.heartbeat(1000), "pos: heartbeat em REVERTED recusa");
    }

    // ---- Contagem de heartbeats --------------------------------------------------
    {
        AbWatchdog ab;
        ab.start_try(0);
        // So o 1o heartbeat promove; os demais sao recusados (estado mudou).
        CHECK(ab.heartbeat(1000) && ab.heartbeats == 1, "contagem: 1 heartbeat ate promover");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
