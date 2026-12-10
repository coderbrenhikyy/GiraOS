// Ferramentas do Assistente (ui/apps/claude_tools.hpp): escopo do Piloto automatico e pacote de atualizacao.
#include <cstdio>
#include <string>
#include "../ui/apps/claude_tools.hpp"

static int p = 0, f = 0;
#define CHECK(c, m) do { if (c) ++p; else { ++f; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)
static uint8_t g_arena[64u << 20];

struct FakeDesk : DeskServices {
    void notify(const char*, const char*, Tone) override {}
    void open_app(int) override {}
    void open_file(int) override {}
    void apply_appearance() override {}
    void request_redraw() override {}
    bool rotate_screen(int) override { return true; }
    int screen_rotation() const override { return 0; }
    bool run_shell(const char* line, kbuf& out) override { lit_(out, "saida de "); lit_(out, line); return true; }
    bool alias_ls = false;
    bool shell_is_alias(const char* n) override { return alias_ls && kstd::streq(n, "ls"); }
    static void lit_(kbuf& o, const char* s) { o.append(s, kstd::strlen(s)); }
};

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    BootInfo bi{}; OmniFS fs; fs.init(bi, "x", "y");
    FakeDesk desk; claude::GiraTools t; t.bind(&fs, &desk);
    auto ok = [&](const char* n, const char* in) { return t.auto_ok(n, in); };
    CHECK(ok("shell", "{\"command\":\"sys\"}"), "sys liberado");
    CHECK(ok("shell", "{\"command\":\"ls /disco\"}"), "ls liberado");
    CHECK(!ok("shell", "{\"command\":\"reboot\"}"), "reboot pede");
    CHECK(!ok("shell", "{\"command\":\"sys; reboot\"}"), "encadeado pede");
    CHECK(!ok("shell", "{\"command\":\"ls > /disco/x\"}"), "redirecionamento pede");
    CHECK(!ok("shell", "{\"command\":\"system\"}"), "prefixo de palavra nao vale");
    CHECK(!ok("shell", "{\"command\":\"bateria perfil economia\"}"), "bateria com argumento muda perfil: pede");
    CHECK(ok("shell", "{\"command\":\"bateria\"}"), "bateria sem argumento e leitura");
    CHECK(ok("shell", "{\"command\":\"audit\"}"), "audit liberado");
    CHECK(!ok("shell", "{\"command\":\"audit fix\"}"), "audit com argumento pede");
    CHECK(!ok("shell", "{\"command\":\"ps kill 3\"}"), "ps com argumento pede");
    CHECK(!ok("shell", "{\"command\":\"lsx\"}"), "lsx nao e ls");
    CHECK(!ok("shell", "{\"command\":\"ls  ;x\"}") && !ok("shell", "{\"command\":\"ls   /disco\"}"), "espacos repetidos nunca sao automaticos");
    desk.alias_ls = true;
    CHECK(!ok("shell", "{\"command\":\"ls\"}"), "ls apelidado pede autorizacao");
    desk.alias_ls = false;
    CHECK(t.needs_confirm("save_update", "{}"), "save_update pede sem Piloto");
    { kbuf o2; CHECK(!t.run("shell", "{\"command\":\"echo ok          ; rm /disco/x\"}", o2), "shell com espacos repetidos e recusado"); o2.release(); }
    { kbuf o2; CHECK(!t.run("shell", "{\"command\":\"alias ls=energia perfil economia\"}", o2), "assistente nao cria apelido"); o2.release(); }
    { char b[320]; t.describe("write_file", "{\"path\":\"/disco/a.txt\",\"content\":\"linha1\\nlinha2\"}", b, sizeof(b));
      CHECK(std::string(b).find("(13 bytes)") != std::string::npos && std::string(b).find("linha1 linha2") != std::string::npos, "autorizacao mostra tamanho e conteudo"); }
    CHECK(ok("write_file", "{\"path\":\"/disco/assistente/a.md\",\"content\":\"x\"}"), "gravar na pasta do assistente");
    CHECK(!ok("write_file", "{\"path\":\"/disco/outro.txt\",\"content\":\"x\"}"), "gravar fora pede");
    CHECK(!ok("write_file", "{\"path\":\"/disco/assistente/../x\",\"content\":\"x\"}"), ".. pede");
    CHECK(!ok("shell", "lixo"), "JSON invalido pede");
    kbuf o;
    CHECK(t.run("save_update", "{\"name\":\"auditoria-001\",\"content\":\"# achados\"}", o), "save_update grava");
    CHECK(fs.resolve("/disco/assistente/atualizacoes/auditoria-001.md", OmniFS::ROOT) >= 0, "arquivo existe com .md");
    o.release();
    CHECK(!t.run("save_update", "{\"name\":\"../x\",\"content\":\"a\"}", o), "nome com .. recusado");
    o.release();
    CHECK(!t.run("save_update", "{\"name\":\"a b\",\"content\":\"a\"}", o), "nome com espaco recusado");
    o.release();
    CHECK(t.run("audit_report", "{}", o) && std::string(o.data, o.size).find("saida de audit") != std::string::npos &&
          std::string(o.data, o.size).find("auditoria-001.md") != std::string::npos, "audit_report junta sys/audit e pacotes");
    o.release();
    std::printf("[claude_tools] PASS=%d FAIL=%d\n", p, f);
    return f ? 1 : 0;
}
