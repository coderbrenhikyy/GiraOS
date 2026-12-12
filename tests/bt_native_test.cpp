// Teste de host do coordenador do Bluetooth nativo (arch/bt_native.hpp): sem barramento/aparelho
// ele falha fechado e explica; a classe do dispositivo vem do Class of Device. O bring-up em si
// e coberto por tests/xhci_ar3012_test.cpp; hardware real: runbook 7.x.
#include <cstdio>
#include "../arch/bt_native.hpp"
// HAL de mentira: o teste nunca chega a esperar por hardware (sem barramento/aparelho).
namespace hal { uint64_t ticks_per_second() { return 1000; } uint64_t read_ticks() { static uint64_t t; return t += 10; } void cpu_relax() {} void serial_write(const char*) {} }
static int g_pass = 0, g_fail = 0;
#define CHECK(c, m) do { if (c) ++g_pass; else { ++g_fail; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)
int main() {
    using bt_stack::DeviceClass;
    CHECK(btnative::class_of(0x5A020C) == DeviceClass::PHONE, "COD 0x5A020C (smartphone) -> telefone");
    CHECK(btnative::class_of(0x240404) == DeviceClass::AUDIO, "COD 0x240404 (fone) -> audio");
    CHECK(btnative::class_of(0x002540) == DeviceClass::KEYBOARD, "COD 0x002540 (teclado) -> teclado");
    CHECK(btnative::class_of(0x002508) == DeviceClass::GAMEPAD, "COD 0x002508 (controle) -> gamepad");
    CHECK(btnative::class_of(0x000100) == DeviceClass::OTHER, "COD de computador -> outro");
    btnative::Native n;
    CHECK(!n.start(nullptr, nullptr, nullptr, bt_stack::stack()) && n.state() == btnative::State::NO_BUS,
          "sem xHCI: falha fechada com estado NO_BUS");
    n.poll(0);
    CHECK(!n.inquiry() && !bt_stack::stack().powered(), "sem aparelho: sem varredura e a pilha nao finge estar ligada");
    xhci::Bus empty{};
    btnative::Native m;
    CHECK(!m.start(&empty, nullptr, nullptr, bt_stack::stack()) && m.state() == btnative::State::NOT_FOUND,
          "barramento sem AR3012: NOT_FOUND");
    std::printf("[bt_native] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
