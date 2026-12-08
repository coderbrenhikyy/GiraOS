#pragma once
// v2.6 — comandos de Terminal `clima` e `sms` (ui/shell_clima_sms.hpp)
#include "../ui/shell_clima_sms.hpp"
namespace climasmstest {
static char g_out[64][200]; static int g_tone[64]; static int g_n = 0;
inline void sink_fn(void*, const char* t, int tone) { if (g_n < 64) { kstd::strcpy_safe(g_out[g_n], t, 200); g_tone[g_n] = tone; ++g_n; } }
inline shelldrv::LineSink sink() { g_n = 0; return shelldrv::LineSink{nullptr, sink_fn}; }
inline bool has(const char* s) { for (int i = 0; i < g_n; ++i) if (kstd::contains(g_out[i], s)) return true; return false; }
inline void run(int argc, const char* const* a, bool sms) { static char buf[8][128]; char* v[8]; for (int i = 0; i < argc; ++i) { kstd::strcpy_safe(buf[i], a[i], 128); v[i] = buf[i]; } if (sms) climasms::cmd_sms(argc, v, sink()); else climasms::cmd_clima(argc, v, 0, sink()); }
inline void test_clima_sms_shell() {
    { const char* a[] = {"sms", "plano", "Bom dia, tudo certo?"}; run(3, a, true);
      CHECK(has("GSM-7") && has("partes: 1"), "sms plano: texto simples -> GSM-7, 1 parte"); }
    { const char* a[] = {"sms", "plano", "Ol\xC3\xA1 \xF0\x9F\x98\x80"}; run(3, a, true);
      CHECK(has("UCS-2"), "sms plano: emoji -> UCS-2"); }
    { const char* a[] = {"sms", "pdu", "+5521999990000", "teste"}; run(4, a, true);
      bool at = has("AT+CMGS="); bool hex = false; for (int i = 0; i < g_n; ++i) if (g_out[i][0] == '0' && g_out[i][1] == '0' && kstd::strlen(g_out[i]) > 20) hex = true;
      CHECK(at && hex, "sms pdu: gera AT+CMGS e PDU SMS-SUBMIT (SCA vazio 00)"); }
    { const char* a[] = {"sms"}; run(1, a, true); CHECK(has("uso: sms"), "sms sem argumentos mostra o uso"); }
    { const char* a[] = {"clima"}; run(1, a, false); CHECK(has("Local    :") && has("Servico  :") && has("sem dados"), "clima: estado sem rede e sem previsao"); }
    { const char* a[] = {"clima", "intervalo", "30"}; run(3, a, false); CHECK(clima::servico().intervalo_min() == 30 && has("30 min"), "clima intervalo 30"); }
    { const char* a[] = {"clima", "intervalo", "1"}; run(3, a, false); CHECK(clima::servico().intervalo_min() == 5, "clima intervalo minimo 5 min"); clima::servico().set_intervalo_min(30); }
}
} // namespace climasmstest
