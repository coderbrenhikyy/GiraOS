#pragma once
// GiraOS v2.6 — comandos de Terminal `clima` e `sms`.
//   clima [atualizar|intervalo N]  : estado do servico de previsao (local, fontes, proximas horas, avisos)
//   sms plano <texto>              : codificacao (GSM-7/UCS-2), unidades e partes (como a operadora cobra)
//   sms pdu <numero> <texto>       : PDUs SMS-SUBMIT prontos para AT+CMGS (modo PDU, 3GPP TS 23.040)
// Saida por LineSink (mesmo formato dos outros comandos de driver), testavel no host.
#include "shell_drivers.hpp"
#include "../kernel/weather/servico.hpp"
#include "../kernel/telephony/sms_pdu.hpp"

namespace climasms {

inline void fx(char* o, size_t cap, double v, int casas) { clima::fmt_fixo(v, casas, o, cap); }

inline const char* etapa_nome(clima::Servico::Etapa e) {
    using E = clima::Servico::Etapa;
    switch (e) {
        case E::PARADO: return "aguardando";
        case E::LOCAL: return "descobrindo a localizacao";
        case E::BUSCA: return "buscando cidade";
        case E::PREVISAO: return "baixando previsao (8 modelos)";
        case E::METAR: return "lendo a estacao METAR";
        case E::AVISOS: return "lendo avisos do INMET";
        case E::PRONTO: return "pronto";
        default: return "erro";
    }
}

// agora = epoch UTC (0 = desconhecido)
inline void cmd_clima(int argc, char** argv, int64_t agora, shelldrv::LineSink out) {
    clima::Servico& s = clima::servico();
    char l[200];
    if (argc >= 2 && kstd::streq(argv[1], "atualizar")) { s.atualizar_agora(); out.out("Clima: atualizacao pedida (o app/servico busca no proximo ciclo).", 1); return; }
    if (argc >= 3 && kstd::streq(argv[1], "intervalo")) {
        uint32_t m = 0; for (const char* p = argv[2]; *p >= '0' && *p <= '9'; ++p) m = m * 10 + static_cast<uint32_t>(*p - '0');
        s.set_intervalo_min(m);
        kstd::strcpy_safe(l, "Clima: atualiza a cada ", sizeof(l)); kstd::cat_u64(l, s.intervalo_min(), sizeof(l)); kstd::strcat_safe(l, " min", sizeof(l));
        out.out(l, 1); return;
    }
    if (argc >= 2 && !kstd::streq(argv[1], "status")) { out.out("uso: clima [status|atualizar|intervalo <min>]", 2); return; }

    const clima::Lugar& lu = s.lugar();
    kstd::strcpy_safe(l, "Local    : ", sizeof(l));
    if (lu.valido) {
        kstd::strcat_safe(l, lu.nome, sizeof(l)); if (lu.uf[0]) { kstd::strcat_safe(l, " / ", sizeof(l)); kstd::strcat_safe(l, lu.uf, sizeof(l)); }
        char a[24]; kstd::strcat_safe(l, "  (", sizeof(l)); fx(a, sizeof(a), lu.lat, 3); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, ", ", sizeof(l));
        fx(a, sizeof(a), lu.lon, 3); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, lu.manual ? ", escolhido)" : ", automatico por IP)", sizeof(l));
    } else kstd::strcat_safe(l, "ainda nao definido (automatico por IP ao conectar)", sizeof(l));
    out.out(l);
    kstd::strcpy_safe(l, "Servico  : ", sizeof(l)); kstd::strcat_safe(l, etapa_nome(s.etapa()), sizeof(l));
    kstd::strcat_safe(l, ", a cada ", sizeof(l)); kstd::cat_u64(l, s.intervalo_min(), sizeof(l)); kstd::strcat_safe(l, " min", sizeof(l));
    if (s.ultima_atualizacao() && agora >= s.ultima_atualizacao()) {
        kstd::strcat_safe(l, ", ultima ha ", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>((agora - s.ultima_atualizacao()) / 60), sizeof(l)); kstd::strcat_safe(l, " min", sizeof(l));
    }
    out.out(l, s.etapa() == clima::Servico::Etapa::ERRO ? 3 : 0);
    if (s.etapa() == clima::Servico::Etapa::ERRO && s.erro()) { kstd::strcpy_safe(l, "Erro     : ", sizeof(l)); kstd::strcat_safe(l, s.erro(), sizeof(l)); out.out(l, 3); }

    const clima::Motor& m = s.motor();
    if (!m.horas()) { out.out("Previsao : sem dados ainda (precisa de rede; abra o app Clima ou rode 'clima atualizar')", 2); return; }
    kstd::strcpy_safe(l, "Fontes   : ", sizeof(l));
    for (int i = 0; i < m.modelos(); ++i) { if (i) kstd::strcat_safe(l, ", ", sizeof(l)); kstd::strcat_safe(l, m.modelo_nome(i), sizeof(l)); }
    out.out(l);
    if (s.estacao()) {
        kstd::strcpy_safe(l, "Estacao  : ", sizeof(l)); kstd::strcat_safe(l, s.estacao()->icao, sizeof(l)); kstd::strcat_safe(l, " ", sizeof(l)); kstd::strcat_safe(l, s.estacao()->nome, sizeof(l));
        char a[16]; fx(a, sizeof(a), s.estacao_km(), 0); kstd::strcat_safe(l, " a ", sizeof(l)); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, " km", sizeof(l));
        if (m.tem_obs() && clima::ok(m.obs().temp)) { fx(a, sizeof(a), m.obs().temp, 1); kstd::strcat_safe(l, ", observado ", sizeof(l)); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, " C", sizeof(l)); }
        out.out(l);
    }
    out.out("Proximas horas (combinado, faixa p10-p90, chuva, concordancia dos modelos):");
    const int i0 = agora ? m.indice(agora) : 0;
    for (int k = 0; k < 6 && i0 + k < m.horas(); ++k) {
        const clima::Hora& h = m.hora(i0 + k);
        char a[16];
        kstd::strcpy_safe(l, "  +", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(k), sizeof(l)); kstd::strcat_safe(l, "h  ", sizeof(l));
        fx(a, sizeof(a), h.v[clima::T], 1); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, " C  [", sizeof(l));
        fx(a, sizeof(a), h.p10_t, 1); kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, " .. ", sizeof(l)); fx(a, sizeof(a), h.p90_t, 1); kstd::strcat_safe(l, a, sizeof(l));
        kstd::strcat_safe(l, "]  chuva ", sizeof(l)); fx(a, sizeof(a), clima::ok(h.v[clima::PROB]) ? h.v[clima::PROB] : 0, 0); kstd::strcat_safe(l, a, sizeof(l));
        kstd::strcat_safe(l, "%  ", sizeof(l)); kstd::strcat_safe(l, clima::descricao_wmo(static_cast<int>(h.v[clima::CODIGO])), sizeof(l));
        kstd::strcat_safe(l, "  conc. ", sizeof(l)); kstd::cat_u64(l, h.concordancia, sizeof(l)); kstd::strcat_safe(l, "%", sizeof(l));
        out.out(l);
    }
    clima::Aviso prop[6];
    const int np = m.avisos_proprios(agora, prop, 6);
    if (!m.n_inmet() && !np) out.out("Avisos   : nenhum aviso ativo para este local", 1);
    for (int k = 0; k < m.n_inmet(); ++k) {
        kstd::strcpy_safe(l, "INMET    : ", sizeof(l)); kstd::strcat_safe(l, clima::grau_nome(m.inmet(k).grau), sizeof(l)); kstd::strcat_safe(l, " - ", sizeof(l)); kstd::strcat_safe(l, m.inmet(k).titulo, sizeof(l));
        out.out(l, m.inmet(k).grau >= clima::Grau::PERIGO ? 3 : 2);
    }
    for (int k = 0; k < np; ++k) { kstd::strcpy_safe(l, "GiraOS   : ", sizeof(l)); kstd::strcat_safe(l, prop[k].titulo, sizeof(l)); out.out(l, 2); }
}

inline void cmd_sms(int argc, char** argv, shelldrv::LineSink out) {
    if (argc < 3 || (!kstd::streq(argv[1], "plano") && !kstd::streq(argv[1], "pdu")) || (kstd::streq(argv[1], "pdu") && argc < 4)) {
        out.out("uso: sms plano <texto>   |   sms pdu <numero> <texto>");
        out.out("     plano: mostra GSM-7 ou UCS-2, caracteres e quantas mensagens a operadora vai cobrar");
        out.out("     pdu  : gera os PDUs SMS-SUBMIT (AT+CMGF=0, AT+CMGS=<tam>) para o modem");
        return;
    }
    const bool pdu = kstd::streq(argv[1], "pdu");
    static char texto[1024]; texto[0] = 0;
    for (int i = pdu ? 3 : 2; i < argc; ++i) { if (texto[0]) kstd::strcat_safe(texto, " ", sizeof(texto)); kstd::strcat_safe(texto, argv[i], sizeof(texto)); }
    const sms::Plan p = sms::plan(texto);
    char l[200];
    kstd::strcpy_safe(l, "Codificacao: ", sizeof(l));
    kstd::strcat_safe(l, p.coding == sms::Coding::GSM7 ? "GSM-7 (alfabeto padrao)" : p.coding == sms::Coding::UCS2 ? "UCS-2 (acentos fora do GSM-7 ou emoji)" : "8 bits", sizeof(l));
    out.out(l);
    kstd::strcpy_safe(l, "Unidades   : ", sizeof(l)); kstd::cat_u64(l, p.units, sizeof(l)); kstd::strcat_safe(l, ", partes: ", sizeof(l)); kstd::cat_u64(l, p.parts, sizeof(l));
    kstd::strcat_safe(l, " (ate ", sizeof(l)); kstd::cat_u64(l, p.per_part, sizeof(l)); kstd::strcat_safe(l, " por parte)", sizeof(l));
    out.out(l, p.parts > 1 ? 2 : 1);
    if (!pdu) return;
    static sms::Submit parts[8];
    const uint32_t n = sms::build_submit(argv[2], texto, 0x42, parts, 8);
    if (!n) { out.out("texto longo demais (max. 8 partes) ou numero invalido", 3); return; }
    for (uint32_t i = 0; i < n; ++i) {
        kstd::strcpy_safe(l, "AT+CMGS=", sizeof(l)); kstd::cat_u64(l, parts[i].tpdu_len, sizeof(l));
        out.out(l, 1);
        // PDU pode passar de uma linha do console: quebra em pedacos de 96
        const char* h = parts[i].pdu_hex; const size_t len = kstd::strlen(h);
        for (size_t o = 0; o < len; o += 96) { char seg[100]; size_t k = 0; for (; k < 96 && o + k < len; ++k) seg[k] = h[o + k]; seg[k] = 0; out.out(seg); }
    }
}

} // namespace climasms
