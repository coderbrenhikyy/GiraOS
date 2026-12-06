#pragma once
// Assistente de bem-estar do GiraOS Elite v2.1 — lembretes de pausa, agua
// e refeicao. Freestanding: so "../include/types.hpp". Logica pura, com
// relogio injetado (now_ms + minuto do dia + indice do dia): testavel com
// relogio simulado; quem mostra o lembrete e o DesktopEnvironment (toast),
// quem decide a hora e o relogio de parede (Shell::now_local()).
//
// Regras de nao-invasao (todas testadas em tests/goose_tests.hpp):
//   - no maximo 1 lembrete pendente por vez e 1 por intervalo: enquanto
//     houver um lembrete sem resposta, nenhum outro dispara;
//   - botao "agora nao" (snooze()): adia aquele tipo pelo tempo
//     configurado (padrao 15 min) sem perder o lembrete;
//   - modo silencioso/noturno: dentro do horario de silencio nada
//     dispara; o lembrete fica devido e aparece quando o silencio acaba;
//   - nunca interrompe video em tela cheia nem chamada: o lembrete fica
//     devido e aparece quando o video/chamada termina;
//   - responder "feito" (acknowledge()) reinicia o contador daquele tipo.
// Refeicao: dispara uma vez por dia em cada horario configurado
// (padrao almoco 12:00 e jantar 19:00); se o usuario ja comeu naquele
// dia (acknowledge(MEAL)), nao repete.
#include "../include/types.hpp"

namespace wellness {

enum class Kind : uint8_t { NONE = 0, PAUSE = 1, WATER = 2, MEAL = 3 };

struct Config {
    bool     enabled = true;
    uint32_t pause_every_min = 50;   // 0 = lembrete de pausa desligado
    uint32_t water_every_min = 90;   // 0 = lembrete de agua desligado
    // Horarios de refeicao em minutos do dia (-1 = slot nao usado).
    int16_t  meal_minutes[4] = {12 * 60, 19 * 60, -1, -1};
    // Horario de silencio/noturno [quiet_from, quiet_to) em minutos do
    // dia; aceita virar a meia-noite (ex.: 22:00 -> 07:00).
    int16_t  quiet_from_min = 22 * 60;
    int16_t  quiet_to_min = 7 * 60;
    uint32_t snooze_min = 15;        // adiamento do "agora nao"
    bool     silent = false;         // modo silencioso: conta, nao mostra
};

// Textos em pt-BR usados pelo toast do desktop (sem alocacao).
inline const char* title_for(Kind k) {
    switch (k) {
        case Kind::PAUSE: return "Hora de uma pausa";
        case Kind::WATER: return "Hora de beber agua";
        case Kind::MEAL:  return "Hora de comer";
        default:          return "";
    }
}
inline const char* body_for(Kind k) {
    switch (k) {
        case Kind::PAUSE: return "Levante, alongue-se e descanse os olhos por alguns minutos.";
        case Kind::WATER: return "Beba um copo de agua. Seu corpo agradece.";
        case Kind::MEAL:  return "Voce ja comeu alguma coisa? Faca uma refeicao tranquila.";
        default:          return "";
    }
}

class Assistant {
public:
    void init(const Config& cfg, uint64_t now_ms, int32_t day_index, int32_t minute_of_day) {
        cfg_ = cfg;
        last_pause_ms_ = now_ms;
        last_water_ms_ = now_ms;
        last_meal_day_ = day_index;
        last_meal_minute_ = -1;
        pending_ = Kind::NONE;
        snoozed_kind_ = Kind::NONE;
        snoozed_until_ms_ = 0;
        last_minute_ = minute_of_day;
        seen_day_ = day_index;
        due_meal_minute_ = -1;
    }

    void set_config(const Config& cfg) { cfg_ = cfg; }
    const Config& config() const { return cfg_; }

    // Verdadeiro quando o minuto do dia esta dentro do horario de silencio.
    bool in_quiet_hours(int32_t minute_of_day) const {
        int32_t from = cfg_.quiet_from_min, to = cfg_.quiet_to_min;
        if (from < 0 || to < 0 || from == to) return false;
        if (from < to) return minute_of_day >= from && minute_of_day < to;
        return minute_of_day >= from || minute_of_day < to;   // vira a meia-noite
    }

    // Avanca o estado. Retorna o tipo do lembrete que acaba de ficar
    // devido (e passa a pendente) ou Kind::NONE. Chamar ~1x/s com o
    // minuto do dia e o indice do dia vindos do relogio de parede.
    // fullscreen_video / in_call adiam a EXIBICAO, nao apagam o lembrete.
    Kind tick(uint64_t now_ms, int32_t day_index, int32_t minute_of_day,
              bool fullscreen_video, bool in_call) {
        if (day_index != seen_day_) {   // virou o dia: refeicao volta a valer
            seen_day_ = day_index;
            last_meal_minute_ = -1;
            if (pending_ == Kind::MEAL) pending_ = Kind::NONE;
        }
        last_minute_ = minute_of_day;
        if (!cfg_.enabled || cfg_.silent) return Kind::NONE;
        if (pending_ != Kind::NONE) return Kind::NONE;   // 1 pendente por vez
        if (in_quiet_hours(minute_of_day)) return Kind::NONE;
        if (fullscreen_video || in_call) return Kind::NONE;   // devido, mas nao interrompe

        // Refeicao tem prioridade: e um horario, nao um intervalo.
        if (meal_due(day_index, minute_of_day, now_ms)) {
            pending_ = Kind::MEAL;
            return pending_;   // due_meal_minute_ ja traz o slot (meal_due)
        }
        if (cfg_.pause_every_min > 0 && interval_due(last_pause_ms_, cfg_.pause_every_min, now_ms, Kind::PAUSE)) {
            pending_ = Kind::PAUSE;
            return pending_;
        }
        if (cfg_.water_every_min > 0 && interval_due(last_water_ms_, cfg_.water_every_min, now_ms, Kind::WATER)) {
            pending_ = Kind::WATER;
            return pending_;
        }
        return Kind::NONE;
    }

    Kind pending() const { return pending_; }

    // "Feito" / "Ja bebi" / "Ja comi": reinicia o contador daquele tipo.
    void acknowledge(Kind k, uint64_t now_ms, int32_t day_index) {
        if (k == Kind::NONE) return;
        if (pending_ == k) pending_ = Kind::NONE;
        if (k == snoozed_kind_) { snoozed_kind_ = Kind::NONE; snoozed_until_ms_ = 0; }
        if (k == Kind::PAUSE) last_pause_ms_ = now_ms;
        else if (k == Kind::WATER) last_water_ms_ = now_ms;
        else if (k == Kind::MEAL) { last_meal_day_ = day_index; last_meal_minute_ = due_meal_minute_; }
    }

    // "Agora nao": adia aquele tipo por snooze_min; o lembrete volta
    // sozinho depois, sem precisar de nova condicao de disparo.
    void snooze(uint64_t now_ms) {
        if (pending_ == Kind::NONE) return;
        snoozed_kind_ = pending_;
        snoozed_until_ms_ = now_ms + static_cast<uint64_t>(cfg_.snooze_min) * 60000ULL;
        // Pausa/agua: o prazo de adiamento vive em snoozed_until_ms_ e e
        // verificado em interval_due(); empurrar last_* adiaria duas vezes.
        if (snoozed_kind_ == Kind::MEAL) {
            // Adiar refeicao NAO a marca como feita: guarda o horario
            // adiado a parte, para o lembrete voltar quando o prazo passar.
            snoozed_meal_day_ = seen_day_;
            snoozed_meal_minute_ = due_meal_minute_;
            snoozed_meal_until_ms_ = snoozed_until_ms_;
        }
        pending_ = Kind::NONE;
    }

    // Quanto falta (ms) para o proximo lembrete de intervalo; 0 se algum
    // ja estiver devido. Refeicao nao entra aqui (e por horario).
    uint64_t ms_until_next(uint64_t now_ms) const {
        uint64_t best = 0;
        bool any = false;
        auto consider = [&](uint64_t last, uint32_t every_min) {
            if (every_min == 0) return;
            uint64_t due = last + static_cast<uint64_t>(every_min) * 60000ULL;
            uint64_t left = due > now_ms ? due - now_ms : 0;
            if (!any || left < best) { best = left; any = true; }
        };
        consider(last_pause_ms_, cfg_.pause_every_min);
        consider(last_water_ms_, cfg_.water_every_min);
        return any ? best : 0;
    }

    // ---- persistencia: texto "chave=valor" (uma linha por campo) ----
    // Salvo pelo desktop em /disco/uso/bem_estar.txt, como tempo.txt.
    void serialize(char* out, size_t n) const {
        out[0] = 0;
        kstd::strcat_safe(out, "pausa_ms=", n); kstd::cat_u64(out, last_pause_ms_, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "agua_ms=", n); kstd::cat_u64(out, last_water_ms_, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "refeicao_dia=", n); kstd::cat_i64(out, last_meal_day_, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "refeicao_min=", n); kstd::cat_i64(out, last_meal_minute_, n); kstd::strcat_safe(out, "\n", n);
    }
    // Devolve false se o texto nao tiver nenhum campo reconhecivel.
    bool parse(const char* text) {
        if (!text) return false;
        bool any = false;
        const char* p = text;
        while (*p) {
            const char* eol = p;
            while (*eol && *eol != '\n') ++eol;
            const char* eq = p;
            while (eq < eol && *eq != '=') ++eq;
            if (eq < eol) {
                char key[24] = "";
                size_t kl = static_cast<size_t>(eq - p);
                if (kl < sizeof(key)) {
                    for (size_t i = 0; i < kl; ++i) key[i] = p[i];
                    key[kl] = 0;
                    char val[24] = "";
                    size_t vl = static_cast<size_t>(eol - (eq + 1));
                    if (vl < sizeof(val)) {
                        for (size_t i = 0; i < vl; ++i) val[i] = eq[1 + i];
                        val[vl] = 0;
                        int64_t v = 0;
                        if (kstd::parse_i64(val, v)) {
                            if (kstd::streq(key, "pausa_ms")) { last_pause_ms_ = static_cast<uint64_t>(v); any = true; }
                            else if (kstd::streq(key, "agua_ms")) { last_water_ms_ = static_cast<uint64_t>(v); any = true; }
                            else if (kstd::streq(key, "refeicao_dia")) { last_meal_day_ = static_cast<int32_t>(v); any = true; }
                            else if (kstd::streq(key, "refeicao_min")) { last_meal_minute_ = static_cast<int32_t>(v); any = true; }
                        }
                    }
                }
            }
            p = *eol ? eol + 1 : eol;
        }
        return any;
    }

private:
    bool interval_due(uint64_t last, uint32_t every_min, uint64_t now_ms, Kind k) const {
        if (snoozed_kind_ == k && now_ms < snoozed_until_ms_) return false;
        uint64_t due = last + static_cast<uint64_t>(every_min) * 60000ULL;
        return now_ms >= due;
    }
    // Refeicao: passou de um horario configurado hoje e ainda nao foi
    // registrada (nem feita, nem adiada) para aquele horario.
    bool meal_due(int32_t day_index, int32_t minute_of_day, uint64_t now_ms) {
        for (int i = 0; i < 4; ++i) {
            int32_t m = cfg_.meal_minutes[i];
            if (m < 0) continue;
            if (minute_of_day < m) continue;              // horario ainda nao chegou
            if (last_meal_day_ == day_index && last_meal_minute_ == m) continue;  // ja registrada hoje
            // Adiada ("agora nao"): so volta depois do prazo de adiamento.
            if (snoozed_kind_ == Kind::MEAL && snoozed_meal_day_ == day_index &&
                snoozed_meal_minute_ == m && now_ms < snoozed_meal_until_ms_) continue;
            due_meal_minute_ = m;
            return true;
        }
        return false;
    }

    Config   cfg_{};
    uint64_t last_pause_ms_ = 0;
    uint64_t last_water_ms_ = 0;
    int32_t  last_meal_day_ = -1;
    int32_t  last_meal_minute_ = -1;
    int32_t  seen_day_ = 0;
    int32_t  last_minute_ = 0;
    int32_t  due_meal_minute_ = -1;
    Kind     pending_ = Kind::NONE;
    Kind     snoozed_kind_ = Kind::NONE;
    uint64_t snoozed_until_ms_ = 0;
    int32_t  snoozed_meal_day_ = -1;    // refeicao adiada ("agora nao")
    int32_t  snoozed_meal_minute_ = -1;
    uint64_t snoozed_meal_until_ms_ = 0;
};

} // namespace wellness
