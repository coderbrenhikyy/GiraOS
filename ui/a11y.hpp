#pragma once
// GiraOS Elite v4.5 — Arvore de acessibilidade (frente Acessibilidade, 2026-12-09).
//
// Estrutura que o Narrador le (e que uma ponte futura AT-SPI/UIA exporia): cada no tem
// papel, nome, estado, valor e pai/filhos. E preenchida a partir dos HotRects que os
// proprios widgets registraram no ultimo quadro (ui/widgets.hpp: rotulo, papel, estado
// e valor gravados por button/toggle/slider/segmented), entao a arvore nunca diverge do
// que esta desenhado. Raiz = area de trabalho; filhos = janelas visiveis (e o painel
// Wi-Fi/Bluetooth quando aberto); netos = controles focaveis em ordem de leitura.
// Freestanding: sem alocacao, sem libc.
#include "widgets.hpp"

namespace a11y {

enum class Role : uint8_t { DESKTOP, WINDOW, POPUP, BUTTON, TOGGLE, SLIDER, TAB, LIST_ITEM, TEXT_AREA, GENERIC };
enum : uint8_t { ST_FOCUSED = 1, ST_CHECKED = 2, ST_SELECTED = 4, ST_ACTIVE = 8, ST_CHECKABLE = 16 };

inline const char* role_name(Role r) {
    switch (r) {
        case Role::DESKTOP: return "área de trabalho";
        case Role::WINDOW: return "janela";
        case Role::POPUP: return "painel";
        case Role::BUTTON: return "botão";
        case Role::TOGGLE: return "interruptor";
        case Role::SLIDER: return "controle deslizante";
        case Role::TAB: return "guia";
        case Role::LIST_ITEM: return "item de lista";
        case Role::TEXT_AREA: return "área de texto";
        default: return "controle";
    }
}

struct Node {
    Role role = Role::GENERIC;
    uint8_t state = 0;
    int16_t value = -1;          // 0..1000 (deslizante); -1 = sem valor
    int16_t parent = -1, first_child = -1, last_child = -1, next_sibling = -1, child_count = 0;
    HitId id{};
    Rect r{0, 0, 0, 0};
    char name[64] = "";
};

// Nome de reserva para controles sem rotulo proprio (icones da barra de titulo, painel
// Wi-Fi/Bluetooth, Arquivos, Monitor). Devolve "" quando o tipo nao tem nome conhecido.
inline const char* fallback_name(Hit k) {
    switch (k) {
        case Hit::WIN_CLOSE: return "Fechar";
        case Hit::WIN_MIN: return "Minimizar";
        case Hit::WIN_MAX: return "Maximizar";
        case Hit::EXP_SIDE: return "Local na barra lateral";
        case Hit::EXP_ROW: return "Arquivo";
        case Hit::EXP_UP: return "Pasta acima";
        case Hit::EXP_NEW: return "Novo arquivo";
        case Hit::EXP_MKDIR: return "Nova pasta";
        case Hit::EXP_DEL: return "Excluir";
        case Hit::EXP_OPEN: return "Abrir";
        case Hit::EXP_BACK: return "Voltar";
        case Hit::EXP_FWD: return "Avançar";
        case Hit::EXP_VIEW: return "Modo de exibição";
        case Hit::EXP_SEARCH: return "Pesquisar arquivos";
        case Hit::EXP_SORT: return "Ordenar";
        case Hit::TM_ROW: return "Processo";
        case Hit::TM_NEW: return "Nova tarefa";
        case Hit::TM_KILL: return "Finalizar tarefa";
        case Hit::TM_PAUSE: return "Pausar ou retomar";
        case Hit::TM_TAB: return "Guia do monitor";
        case Hit::TM_SORT: return "Ordenar coluna";
        case Hit::WIFI_TOGGLE: return "Wi-Fi";
        case Hit::WIFI_REFRESH: return "Procurar redes";
        case Hit::WIFI_NET_CLICK: return "Rede Wi-Fi";
        case Hit::WIFI_SAVED_CONNECT: return "Rede salva";
        case Hit::WIFI_SAVED_FORGET: return "Esquecer rede";
        case Hit::WIFI_PASS_OK: return "Conectar";
        case Hit::WIFI_PASS_CANCEL: return "Cancelar";
        case Hit::WIFI_DISCONNECT: return "Desconectar";
        case Hit::WIFI_SAVED_AUTO: return "Conectar automaticamente";
        case Hit::WIFI_PASS_SHOW: return "Mostrar senha";
        case Hit::BT_TOGGLE: return "Bluetooth";
        case Hit::BT_REFRESH: return "Procurar dispositivos";
        case Hit::BT_PAIR_CLICK: return "Dispositivo Bluetooth";
        case Hit::BT_PAN_TOGGLE: return "Internet pelo celular";
        case Hit::BT_REMOVE: return "Remover dispositivo";
        case Hit::BT_SSP_ACCEPT: return "Confirmar código";
        case Hit::BT_SSP_REJECT: return "Recusar código";
        case Hit::TERM_BODY: return "Terminal";
        default: return "";
    }
}

inline Role role_from_hot(const HotRect& h) {
    switch (h.role) {
        case ROLE_BUTTON: return Role::BUTTON;
        case ROLE_TOGGLE_ON: case ROLE_TOGGLE_OFF: return Role::TOGGLE;
        case ROLE_SLIDER: return Role::SLIDER;
        case ROLE_TAB: return Role::TAB;
        default: break;
    }
    switch (h.kind) {
        case Hit::EXP_ROW: case Hit::TM_ROW: case Hit::WIFI_NET_CLICK: case Hit::WIFI_SAVED_CONNECT: case Hit::BT_PAIR_CLICK: return Role::LIST_ITEM;
        case Hit::TM_TAB: return Role::TAB;
        case Hit::WIFI_TOGGLE: case Hit::BT_TOGGLE: case Hit::WIFI_SAVED_AUTO: case Hit::BT_PAN_TOGGLE: return Role::TOGGLE;
        case Hit::TERM_BODY: return Role::TEXT_AREA;
        default: return Role::BUTTON;   // todo alvo clicavel sem papel declarado se comporta como botao
    }
}

inline uint8_t state_from_hot(const HotRect& h) {
    uint8_t s = 0;
    if (h.role == ROLE_TOGGLE_ON) s |= ST_CHECKED | ST_CHECKABLE;
    if (h.role == ROLE_TOGGLE_OFF) s |= ST_CHECKABLE;
    if (h.state & HSTATE_SELECTED) s |= ST_SELECTED;
    return s;
}

struct Tree {
    static constexpr int MAX = 2048 + 48;
    Node nodes[MAX]{};
    int n = 0;
    int unnamed = 0;     // controles sem rotulo proprio nem nome de reserva (lidos como "Controle")

    void clear() { n = 0; unnamed = 0; }
    int add(Role role, const char* name, int parent, HitId id, Rect r, uint8_t state = 0, int16_t value = -1) {
        if (n >= MAX) return -1;
        Node& d = nodes[n];
        d = Node{};
        d.role = role; d.state = state; d.value = value; d.id = id; d.r = r; d.parent = static_cast<int16_t>(parent);
        kstd::strcpy_safe(d.name, name ? name : "", sizeof(d.name));
        if (parent >= 0 && parent < n) {
            Node& p = nodes[parent];
            if (p.last_child >= 0) nodes[p.last_child].next_sibling = static_cast<int16_t>(n); else p.first_child = static_cast<int16_t>(n);
            p.last_child = static_cast<int16_t>(n);
            ++p.child_count;
        }
        return n++;
    }
    int add_control(const HotRect& h, int parent) {
        const char* nm = h.label[0] ? h.label : fallback_name(h.kind);
        if (!nm[0]) { nm = "Controle"; ++unnamed; }
        return add(role_from_hot(h), nm, parent, HitId{h.kind, h.arg}, h.r, state_from_hot(h), h.value);
    }
    int find(HitId id, int scope = -1) const {
        for (int i = 0; i < n; ++i) {
            if (nodes[i].id != id || nodes[i].role == Role::WINDOW || nodes[i].role == Role::POPUP || nodes[i].role == Role::DESKTOP) continue;
            if (scope < 0 || nodes[i].parent == scope) return i;
        }
        return -1;
    }
    int find_container(HitId id) const {
        for (int i = 0; i < n; ++i) if ((nodes[i].role == Role::WINDOW || nodes[i].role == Role::POPUP) && nodes[i].id == id) return i;
        return -1;
    }
    // Integridade: pai valido, lista de filhos consistente com child_count, sem ciclo, todo
    // no (fora a raiz) alcancavel da raiz. why recebe o primeiro defeito.
    bool validate(char* why, size_t cap) const {
        if (n == 0) { kstd::strcpy_safe(why, "arvore vazia", cap); return false; }
        if (nodes[0].parent != -1 || nodes[0].role != Role::DESKTOP) { kstd::strcpy_safe(why, "raiz invalida", cap); return false; }
        int reached = 1;
        for (int i = 0; i < n; ++i) {
            const Node& d = nodes[i];
            if (i > 0 && (d.parent < 0 || d.parent >= i)) { kstd::strcpy_safe(why, "pai invalido em ", cap); kstd::strcat_safe(why, d.name, cap); return false; }
            int cnt = 0;
            for (int c = d.first_child; c >= 0; c = nodes[c].next_sibling) {
                if (c <= i || c >= n || nodes[c].parent != i || ++cnt > d.child_count) { kstd::strcpy_safe(why, "lista de filhos inconsistente em ", cap); kstd::strcat_safe(why, d.name, cap); return false; }
            }
            if (cnt != d.child_count) { kstd::strcpy_safe(why, "contagem de filhos errada em ", cap); kstd::strcat_safe(why, d.name, cap); return false; }
            reached += cnt;
            if (i > 0 && !d.name[0]) { kstd::strcpy_safe(why, "no sem nome", cap); return false; }
        }
        if (reached != n) { kstd::strcpy_safe(why, "no inalcancavel da raiz", cap); return false; }
        why[0] = 0;
        return true;
    }
};

// Texto falado pelo Narrador: "Nome, papel[, estado][, valor]" (ex.: "Volume, controle
// deslizante, 40%"; "Alto contraste, interruptor, ligado"; "Wi-Fi e rede, guia, selecionada").
inline void describe(const Node& d, char* out, size_t cap) {
    kstd::strcpy_safe(out, d.name[0] ? d.name : "Controle", cap);
    kstd::strcat_safe(out, ", ", cap);
    kstd::strcat_safe(out, role_name(d.role), cap);
    if (d.state & ST_CHECKABLE) kstd::strcat_safe(out, (d.state & ST_CHECKED) ? ", ligado" : ", desligado", cap);
    if (d.state & ST_SELECTED) kstd::strcat_safe(out, ", selecionada", cap);
    if (d.value >= 0) { kstd::strcat_safe(out, ", ", cap); kstd::cat_u64(out, static_cast<uint64_t>((d.value + 5) / 10), cap); kstd::strcat_safe(out, "%", cap); }
}
inline void describe(const Tree& t, int idx, char* out, size_t cap) {
    if (idx < 0 || idx >= t.n) { kstd::strcpy_safe(out, "", cap); return; }
    describe(t.nodes[idx], out, cap);
}

} // namespace a11y
