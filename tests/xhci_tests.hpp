// Testes da parte portavel do xHCI nativo (arch/xhci.hpp): uso HID -> scancode
// set 1 e o teclado boot (diferenca entre relatorios, modificadores, rollover e
// repeticao por software). O controlador em si (aneis, contextos, portas e
// enumeracao) e testado no QEMU (tests/qemu_usb_test.py).

namespace xhci_t {
// Procura na fila a proxima tecla apertada com o caractere cp (descarta o resto).
bool next_press(EventQueue& q, uint32_t cp, InputEvent* out = nullptr) {
    InputEvent e;
    while (q.pop(e)) if (e.type == InputEvent::Type::KEY && !e.released && e.cp == cp) { if (out) *out = e; return true; }
    return false;
}
bool any_press(EventQueue& q) {
    InputEvent e;
    bool p = false;
    while (q.pop(e)) if (e.type == InputEvent::Type::KEY && !e.released) p = true;
    return p;
}
} // namespace xhci_t

void test_xhci() {
    using namespace xhci_t;
    printf("-- USB xHCI nativo: uso HID -> scancode, teclado boot, rollover e repeticao\n");
    CHECK(xhci::usage_to_set1(0x04) == 0x1E && xhci::usage_to_set1(0x1D) == 0x2C, "xhci: a e z");
    CHECK(xhci::usage_to_set1(0x1E) == 0x02 && xhci::usage_to_set1(0x27) == 0x0B, "xhci: 1 e 0");
    CHECK(xhci::usage_to_set1(0x28) == 0x1C && xhci::usage_to_set1(0x2C) == 0x39 && xhci::usage_to_set1(0x29) == 0x01, "xhci: Enter, espaco e Esc");
    CHECK(xhci::usage_to_set1(0x52) == 0x148 && xhci::usage_to_set1(0x4F) == 0x14D && xhci::usage_to_set1(0x4C) == 0x153,
          "xhci: setas e Delete com prefixo E0");
    CHECK(xhci::usage_to_set1(0x3A) == 0x3B && xhci::usage_to_set1(0x43) == 0x44 && xhci::usage_to_set1(0x45) == 0x58, "xhci: F1, F10 e F12");
    CHECK(xhci::usage_to_set1(0x87) == 0x73 && xhci::usage_to_set1(0x64) == 0x56 && xhci::usage_to_set1(0x33) == 0x27,
          "xhci: teclas do ABNT2 (/?, \\| e c cedilha)");
    CHECK(xhci::usage_to_set1(0x00) == 0 && xhci::usage_to_set1(0x03) == 0 && xhci::usage_to_set1(0xE0) == 0, "xhci: usos sem tecla");
    // Todo uso de 0x04 a 0x65 (bloco principal, F1-F12, navegacao e numerico) tem tecla.
    bool all = true;
    for (int u = 0x04; u <= 0x65; ++u) if (u != 0x48 && !xhci::usage_to_set1(static_cast<uint8_t>(u))) all = false;
    CHECK(all, "xhci: bloco 0x04..0x65 inteiro mapeado (exceto Pause)");

    // Hubs: route string (um nibble por nivel) e velocidade pelo wPortStatus.
    CHECK(xhci::child_route(0, 0, 3) == 0x3, "hub: porta 3 de hub raiz -> route 3");
    CHECK(xhci::child_route(0x3, 1, 2) == 0x23, "hub: porta 2 de hub de nivel 1 (route 3) -> route 0x23");
    CHECK(xhci::child_route(0x23, 2, 4) == 0x423, "hub: porta 4 de hub de nivel 2 -> route 0x423");
    CHECK(xhci::child_route(0xFFFFF, 0, 1) == 0xFFFFF, "hub: route string nao passa de 20 bits");
    CHECK(xhci::hub_port_speed(1u << 10) == 3 && xhci::hub_port_speed(1u << 9) == 2 && xhci::hub_port_speed(1u) == 1,
          "hub: velocidade alta, baixa e plena pelo wPortStatus");
    CHECK(xhci::hub_port_speed((1u << 10) | (1u << 9)) == 3, "hub: alta tem prioridade sobre baixa (bits invalidos)");

    Ps2KeyboardDecoder k;
    k.set_layout(KbLayout::US);
    EventQueue q;
    InputEvent e;
    xhci::BootKeyboard kb;
    const uint8_t none[8] = {};
    const uint8_t shift_t[8] = {0x02, 0, 0x17, 0, 0, 0, 0, 0};
    kb.report(shift_t, 8, 1000, k, q);
    CHECK(next_press(q, 'T'), "xhci: Shift + t = T (layout US)");
    kb.report(none, 8, 1010, k, q);
    CHECK(!any_press(q), "xhci: soltar nao gera tecla apertada");
    const uint8_t ab[8] = {0, 0, 0x04, 0x05, 0, 0, 0, 0};
    kb.report(ab, 8, 2000, k, q);
    InputEvent e1, e2;
    CHECK(q.pop(e1) && q.pop(e2) && e1.cp == 'a' && e2.cp == 'b' && q.empty(), "xhci: duas teclas no mesmo relatorio, em ordem");
    const uint8_t roll[8] = {0, 0, 1, 1, 1, 1, 1, 1};
    kb.report(roll, 8, 2010, k, q);
    CHECK(q.empty(), "xhci: ErrorRollOver ignorado (nada solta nem aperta)");
    kb.tick(2400, k, q);
    CHECK(q.empty(), "xhci: sem repeticao antes de 500 ms");
    kb.tick(2501, k, q);
    CHECK(q.pop(e) && e.cp == 'b' && q.empty(), "xhci: repeticao da ultima tecla depois de 500 ms");
    kb.tick(2520, k, q);
    CHECK(q.empty(), "xhci: intervalo de 33 ms entre repeticoes");
    kb.tick(2535, k, q);
    CHECK(q.pop(e) && e.cp == 'b', "xhci: repeticao seguinte");
    kb.report(none, 8, 2600, k, q);
    any_press(q);
    kb.tick(5000, k, q);
    CHECK(!any_press(q), "xhci: soltar a tecla para a repeticao");
    const uint8_t up[8] = {0, 0, 0x52, 0, 0, 0, 0, 0};
    kb.report(up, 8, 6000, k, q);
    CHECK(q.pop(e) && e.key == Key::UP && !e.released, "xhci: seta para cima (E0 48)");
    kb.report(none, 8, 6010, k, q);
    CHECK(q.pop(e) && e.key == Key::UP && e.released, "xhci: soltura da seta (tecla de jogo)");
    const uint8_t ctrl_l[8] = {0x01, 0, 0x0F, 0, 0, 0, 0, 0};
    kb.report(ctrl_l, 8, 7000, k, q);
    CHECK(next_press(q, 'l', &e) && (e.mods & Mod::CTRL), "xhci: Ctrl + L");
    kb.report(none, 8, 7010, k, q);
    any_press(q);
    k.set_layout(KbLayout::ABNT2);
    const uint8_t cc[8] = {0, 0, 0x33, 0, 0, 0, 0, 0};
    kb.report(cc, 8, 8000, k, q);
    CHECK(next_press(q, 0xE7), "xhci: c cedilha no ABNT2");
    kb.report(none, 8, 8010, k, q);
    any_press(q);
    const uint8_t altgr_q[8] = {0x40, 0, 0x14, 0, 0, 0, 0, 0};   // AltGr + q = / no ABNT2
    kb.report(altgr_q, 8, 9000, k, q);
    CHECK(next_press(q, '/'), "xhci: AltGr (direito, E0 38) + q = / no ABNT2");
    kb.report(none, 8, 9010, k, q);
    any_press(q);
    kb.report(cc, 4, 9100, k, q);
    CHECK(q.empty(), "xhci: relatorio curto ignorado");
}

// v1.3: partes puras do driver NVMe (arch/nvme.hpp): PRP e textos do Identify.
inline void test_nvme_unit() {
    uint64_t list[512] = {};
    uint64_t p1 = 0, p2 = 0;
    const uint64_t base = 0x100000;
    CHECK(nvme::build_prp(base, 512, list, p1, p2) && p1 == base && p2 == 0, "nvme PRP: 1 pagina so usa PRP1");
    CHECK(nvme::build_prp(base, 8192, list, p1, p2) && p2 == base + 4096, "nvme PRP: 2 paginas = PRP2 aponta a 2a pagina");
    CHECK(nvme::build_prp(base, 65536, list, p1, p2) && p2 == nvme::phys(list) && list[0] == base + 4096 && list[14] == base + 15 * 4096,
          "nvme PRP: 16 paginas = PRP2 aponta a lista com as paginas 2..16");
    CHECK(!nvme::build_prp(base, 0, list, p1, p2), "nvme PRP: transferencia vazia recusada");
    CHECK(!nvme::build_prp(base, 4096u * 600, list, p1, p2), "nvme PRP: maior que uma lista recusada");
    const uint8_t raw[8] = {'Q', 'E', 0x01, 'M', 'U', ' ', ' ', ' '};
    char out[16];
    nvme::id_string(raw, 8, out, sizeof(out));
    CHECK(kstd::streq(out, "QE MU"), "nvme Identify: espacos finais cortados e byte de controle vira espaco");
}
