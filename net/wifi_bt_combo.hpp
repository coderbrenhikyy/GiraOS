#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Dispositivos combinados Wi-Fi + Bluetooth.
//
// A maioria dos chips modernos (Intel AX200/AX210/AX211, Realtek
// RTL8822BE/CE, MediaTek MT7921, Qualcomm QCA6174) e UM hardware com
// DUAS funcoes: o Wi-Fi aparece no PCI e o Bluetooth no USB (mesmo
// pacote, IDs diferentes). Contar os dois lados como dispositivos
// independentes duplica o hardware e confunde a Central; ignora-los
// como "um so" perde uma das funcoes.
//
// Regra deste modulo: um Combo e UM dispositivo fisico com dois lados
// logicos (wifidet::Device + btdet::Controller) que compartilham o mesmo
// firmware de radio quando o fabricante usa um unico blob, ou firmwares
// separados quando a tabela wdb indica arquivos diferentes (ex.: AX200:
// iwlwifi-cc-a0-*.ucode no PCI + intel/ibt-20-1-3.sfi no USB).
//
// Freestanding: "wifi_detect.hpp" e "bt_detect.hpp".

#include "wifi_detect.hpp"
#include "bt_detect.hpp"

namespace combo {

// Um par Wi-Fi+BT que pertence ao mesmo hardware. `paired` so e true
// quando os dois lados foram identificados e ligados pelo mesmo chip
// wdb (mesmo nome de familia) ou por correlacao explicita do chamador.
struct Pair {
    bool present = false;
    bool paired = false;
    wifidet::Device wifi{};
    btdet::Controller bt{};
    char family[48] = ""; // ex.: "Intel Wi-Fi 6 AX200"
};

// Heuristica de modelo: dois nomes de chip compartilham um token de
// modelo quando o mesmo token (com digito, >= 4 caracteres, ex. "AX200")
// aparece nos dois. Serve para casar as duas metades de um combo quando
// a tabela separa o lado PCI (Wi-Fi) do lado USB (BT) — ex. AX200 PCI
// 8086:2723 "Intel Wi-Fi 6 AX200" vs BT USB 8087:0029 "Intel AX200
// Bluetooth 5". Heuristica documentada: nao e prova de mesmo hardware;
// a prova vem de pair_explicit() (mesmo slot/pacote, via hw::Inventory).
inline bool shared_model_token(const char* a, const char* b) {
    if (!a || !b) return false;
    char tok[24];
    for (const char* p = a; *p;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int n = 0;
        bool has_digit = false;
        while (*p && *p != ' ' && n < 23) {
            if (*p >= '0' && *p <= '9') has_digit = true;
            tok[n++] = *p++;
        }
        while (*p && *p != ' ') ++p; // token longo demais: descarta
        tok[n] = 0;
        if (n >= 4 && has_digit) {
            // Token presente em b como palavra inteira?
            for (const char* q = b; *q;) {
                while (*q == ' ') ++q;
                const char* start = q;
                int m = 0;
                while (*q && *q != ' ') { ++q; ++m; }
                if (m == n) {
                    bool eq = true;
                    for (int i = 0; i < n; ++i) if (start[i] != tok[i]) eq = false;
                    if (eq) return true;
                }
            }
        }
    }
    return false;
}

// Liga um Device Wi-Fi e um Controller BT no mesmo Pair quando o lado
// Wi-Fi declara combo (w.combo) E os nomes compartilham um token de
// modelo. Nao exige b.combo: a tabela marca a metade BT como BLUETOOTH,
// nao como WIFI_BT_COMBO, entao o flag do lado BT nao e confiavel.
// Nao inventa par: sem evidencia, devolve present=false.
inline bool pair_from_chip(const wifidet::Device& w, const btdet::Controller& b, Pair& out) {
    out = Pair{};
    if (!w.present || !b.present) return false;
    if (!w.combo) return false;
    if (w.chip && b.chip && w.chip == b.chip) {
        // Mesmo ponteiro de Chip (caso raro, tabela unificada).
    } else if (!shared_model_token(w.name, b.name)) {
        return false;
    }
    out.present = true;
    out.paired = true;
    out.wifi = w;
    out.bt = b;
    kstd::strcpy_safe(out.family, w.name, sizeof(out.family));
    return true;
}

// Correlacao explicita: o chamador (hw::Inventory) afirma que estes dois
// lados sao o mesmo hardware fisico (mesmo slot / mesmo pacote). Exige
// apenas o flag combo do lado Wi-Fi e os dois lados presentes; o nome de
// familia vem do lado Wi-Fi.
inline bool pair_explicit(const wifidet::Device& w, const btdet::Controller& b, Pair& out) {
    out = Pair{};
    if (!w.present || !b.present || !w.combo) return false;
    out.present = true;
    out.paired = true;
    out.wifi = w;
    out.bt = b;
    kstd::strcpy_safe(out.family, w.name, sizeof(out.family));
    return true;
}

// Estado agregado para a Central: o pior estado dos dois lados vence,
// porque um combo "meio pronto" nao deve aparecer como pronto.
// Ordem de gravidade: ABSENT < READY < NO_RADIO/NO_TRANSPORT < DETECTED <
// FIRMWARE_* (o firmware e o gargalo mais comum).
inline const char* pair_state_name(const Pair& p) {
    if (!p.present) return "sem combo";
    bool w_bad = (p.wifi.state == wifidet::State::FIRMWARE_MISSING ||
                  p.wifi.state == wifidet::State::FIRMWARE_UNPINNED ||
                  p.wifi.state == wifidet::State::FIRMWARE_CORRUPT);
    bool b_bad = (p.bt.state == btdet::State::FIRMWARE_MISSING ||
                  p.bt.state == btdet::State::FIRMWARE_UNPINNED ||
                  p.bt.state == btdet::State::FIRMWARE_CORRUPT);
    if (w_bad || b_bad) return "firmware pendente";
    if (p.wifi.state == wifidet::State::NO_RADIO || p.bt.state == btdet::State::NO_TRANSPORT)
        return "pronto (driver/transporte pendente)";
    if (p.wifi.state == wifidet::State::READY && p.bt.state == btdet::State::READY) return "pronto";
    return "detectado";
}

} // namespace combo
