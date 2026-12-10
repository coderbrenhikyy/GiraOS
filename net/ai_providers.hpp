#pragma once
// GiraOS Elite v4.8 — Provedores de IA do app "Assistente": o Claude (Anthropic) e outros com plano gratuito.
// Cada entrada diz COMO falar (formato, endereco, cabecalho de autenticacao) e O QUE mostrar ao usuario (onde pegar a
// chave, passo a passo, avisos). Os modelos padrao mudam com frequencia: o usuario pode trocar o nome do modelo na
// tela. "Plano gratuito" = existe um nivel sem custo na data desta versao (dez/2026); os LIMITES mudam, entao a tela
// manda o usuario conferir no site do provedor. Nada aqui e promessa de gratuidade.
#include "claude_api.hpp"

namespace claude {

enum class Auth : uint8_t { X_API_KEY, BEARER, NONE };

struct Provider {
    const char* id;          // identificador curto (grava no arquivo de configuracao)
    const char* name;        // nome mostrado
    Format      fmt;
    Auth        auth;
    const char* url;         // endpoint completo de chat; nos locais o usuario troca o endereco
    const char* model;       // modelo padrao
    bool        free_tier;   // tem nivel gratuito
    bool        editable_url;
    const char* key_url;     // pagina onde se cria a chave ("" = nao precisa)
    const char* key_hint;    // como a chave comeca (ajuda a perceber que colou a errada)
    const char* summary;     // 1 linha
    const char* steps[5];    // passo a passo (terminado por nullptr)
    const char* tip;         // dica / aviso
};

inline constexpr Provider PROVIDERS[] = {
    {"claude", "Claude (Anthropic)", Format::ANTHROPIC, Auth::X_API_KEY, "https://api.anthropic.com/v1/messages", "claude-sonnet-5-5",
     false, false, "https://platform.claude.com/settings/keys", "sk-ant-",
     "O melhor para programar e usar ferramentas. Pago por uso (o plano Pro do claude.ai NAO inclui a API).",
     {"Abra platform.claude.com e entre com o seu e-mail.", "Em Billing, adicione credito e defina um limite de gasto mensal.",
      "Em API Keys, crie uma chave. Ela aparece UMA vez: copie.", "Cole a chave aqui. Ela fica so na memoria e some ao desligar.", nullptr},
     "Conversas longas gastam mais: cada pergunta reenvia o historico. Comece com o limite de gasto baixo."},
    {"gemini", "Google Gemini", Format::OPENAI, Auth::BEARER, "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions", "gemini-3.8-flash",
     true, false, "https://aistudio.google.com/apikey", "AIza",
     "Plano gratuito generoso, bom em portugues. Precisa de conta Google.",
     {"Abra aistudio.google.com/apikey e entre com a conta Google.", "Toque em Criar chave de API.", "Copie a chave (comeca com AIza).",
      "Cole a chave aqui e toque em Testar.", nullptr},
     "No plano gratuito o Google pode usar suas conversas para melhorar produtos: nao envie dados pessoais."},
    {"groq", "Groq", Format::OPENAI, Auth::BEARER, "https://api.groq.com/openai/v1/chat/completions", "llama-3.3-70b-versatile",
     true, false, "https://console.groq.com/keys", "gsk_",
     "Muito rapido, plano gratuito com limites por minuto.",
     {"Abra console.groq.com e crie a conta.", "Em API Keys, toque em Create API Key.", "Copie a chave (comeca com gsk_).",
      "Cole a chave aqui e toque em Testar.", nullptr},
     "Se aparecer o erro 429, voce atingiu o limite gratuito: espere um minuto."},
    {"openrouter", "OpenRouter (modelos gratis)", Format::OPENAI, Auth::BEARER, "https://openrouter.ai/api/v1/chat/completions", "meta-llama/llama-3.3-70b-instruct:free",
     true, false, "https://openrouter.ai/keys", "sk-or-",
     "Uma chave para muitos modelos; os que terminam em :free nao cobram.",
     {"Abra openrouter.ai e crie a conta.", "Em Keys, crie uma chave.", "Copie a chave (comeca com sk-or-).",
      "Cole aqui. Mantenha o modelo terminado em :free para nao gastar.", nullptr},
     "Modelos gratis ficam indisponiveis de vez em quando: se der erro, troque o nome do modelo."},
    {"mistral", "Mistral", Format::OPENAI, Auth::BEARER, "https://api.mistral.ai/v1/chat/completions", "mistral-small-latest",
     false, false, "https://console.mistral.ai/api-keys", "",
     "Empresa europeia. A API e paga por uso (o plano gratis e so do app Le Chat).",
     {"Abra console.mistral.ai e crie a conta.", "Adicione um meio de pagamento se o painel pedir.", "Em API Keys, crie e copie a chave.",
      "Cole a chave aqui e toque em Testar.", nullptr},
     "Confira no site o preco atual antes de usar."},
    {"cerebras", "Cerebras", Format::OPENAI, Auth::BEARER, "https://api.cerebras.ai/v1/chat/completions", "gpt-oss-120b",
     false, false, "https://cloud.cerebras.ai", "csk-",
     "Respostas muito rapidas. Hoje oferece creditos de teste, nao um plano gratis aberto.",
     {"Abra cloud.cerebras.ai e crie a conta.", "Gere uma chave de API no painel.", "Copie a chave (comeca com csk-).",
      "Cole a chave aqui e toque em Testar.", nullptr},
     "Confira no site quais modelos e creditos estao disponiveis."},
    {"local", "Servidor local (Ollama)", Format::OPENAI, Auth::NONE, "http://192.168.0.10:11434/v1/chat/completions", "llama3.2",
     true, true, "", "",
     "Gratis e privado: roda no seu PC ou notebook da mesma rede. Sem chave, sem internet.",
     {"No PC, instale o Ollama (ollama.com) e rode: ollama pull llama3.2", "Deixe o Ollama aceitar a rede (variavel OLLAMA_HOST=0.0.0.0).",
      "Descubra o IP do PC na rede (ex.: 192.168.0.10).", "Aqui, troque o endereco pelo do seu PC e toque em Testar.", nullptr},
     "A conexao local e sem criptografia (http): use so numa rede em que voce confia. Modelos pequenos erram ao usar ferramentas."},
    {"custom", "Outro (compativel com OpenAI)", Format::OPENAI, Auth::BEARER, "https://", "",
     false, true, "", "",
     "Qualquer servico que aceite o formato /v1/chat/completions.",
     {"Veja na documentacao do servico o endereco de chat completions.", "Cole o endereco completo aqui.", "Escreva o nome do modelo.",
      "Cole a chave (se tiver) e toque em Testar.", nullptr},
     "Se o servico nao tiver chave, deixe o campo vazio."},
};
inline constexpr size_t N_PROVIDERS = sizeof(PROVIDERS) / sizeof(PROVIDERS[0]);

inline const Provider* find_provider(const char* id) {
    for (size_t i = 0; i < N_PROVIDERS; ++i) if (kstd::streq(PROVIDERS[i].id, id)) return &PROVIDERS[i];
    return nullptr;
}

// Cabecalhos da requisicao (terminados em \r\n). A chave nunca aparece fora deste buffer.
inline void build_headers(const Provider& p, const char* key, char* out, size_t cap) {
    out[0] = 0;
    if (p.auth == Auth::X_API_KEY) {
        kstd::strcat_safe(out, "x-api-key: ", cap); kstd::strcat_safe(out, key, cap); kstd::strcat_safe(out, "\r\nanthropic-version: ", cap);
        kstd::strcat_safe(out, API_VERSION, cap); kstd::strcat_safe(out, "\r\n", cap);
    } else if (p.auth == Auth::BEARER && key[0]) {
        kstd::strcat_safe(out, "Authorization: Bearer ", cap); kstd::strcat_safe(out, key, cap); kstd::strcat_safe(out, "\r\n", cap);
    }
    kstd::strcat_safe(out, "content-type: application/json\r\n", cap);
}

} // namespace claude
