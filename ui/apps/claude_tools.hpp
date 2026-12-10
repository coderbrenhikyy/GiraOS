#pragma once
// GiraOS Elite v4.8 — Ferramentas do Assistente: o que a IA pode FAZER no GiraOS.
//   read_file, list_dir, flight_log   so leem (rodam sozinhas).
//   audit_report                      junta o estado do sistema de uma vez (registro de voo, sys, audit, pacotes salvos).
//   shell, write_file                 mudam algo: pedem confirmacao na tela (net/claude_agent.hpp), salvo no Piloto
//   save_update                       automatico e SO no escopo seguro (auto_ok): shell somente-leitura da lista branca,
//                                     gravar em /disco/assistente/. Tudo fora disso continua pedindo.
//   save_update grava um pacote de atualizacao (.md no formato do tools/giradev) em /disco/assistente/atualizacoes/:
//                                     correcao de CODIGO nao e aplicada aqui (o GiraOS nao tem compilador): vai para o PC.
// write_file so grava em /disco e /usuarios. Saida de ferramenta e texto; o agente a trunca em 8 KiB.
// LIMITE: o shell roda no GiraShell do desktop (comandos de rede assincronos respondem "aguarde"); nao ha como a IA
// desligar a confirmacao. Nao ha ferramenta para apagar arquivos nem para mudar a chave da API.
#include "../app_base.hpp"
#include "../../kernel/flight_log.hpp"
#include "../../net/claude_agent.hpp"

namespace claude {

class GiraTools final : public Tools {
public:
    void bind(OmniFS* fs, DeskServices* desk) { fs_ = fs; desk_ = desk; }

    const ToolSpec* specs(size_t& n) const override {
        static const ToolSpec T[] = {
            {"shell", "Roda UMA linha de comando no GiraShell (terminal do GiraOS) e devolve a saida. O usuario precisa autorizar.",
             "{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\",\"description\":\"linha de comando, ex.: ls /disco\"}},\"required\":[\"command\"]}"},
            {"read_file", "Le um arquivo de texto do GiraOS (primeiros 8 KiB).",
             "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"caminho, ex.: /usuarios/admin/notas.txt\"}},\"required\":[\"path\"]}"},
            {"list_dir", "Lista os itens de uma pasta do GiraOS.",
             "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"pasta, ex.: /disco\"}},\"required\":[\"path\"]}"},
            {"write_file", "Cria ou substitui um arquivo de texto em /disco ou /usuarios. O usuario precisa autorizar.",
             "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}"},
            {"audit_report", "Auditoria: devolve de uma vez o registro de voo (problemas), o comando sys, o audit e a lista de pacotes de atualizacao ja salvos. Comece por aqui.",
             "{\"type\":\"object\",\"properties\":{}}"},
            {"save_update", "Salva um pacote de atualizacao (.md) em /disco/assistente/atualizacoes/ com os achados e as correcoes de codigo no formato: ## `caminho/do/arquivo` + bloco com <<<<<<< BUSCAR / ======= / >>>>>>> SUBSTITUIR. O usuario leva o arquivo ao PC (tools/giradev) para compilar e testar.",
             "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"nome curto sem espacos, ex.: auditoria-001\"},\"content\":{\"type\":\"string\",\"description\":\"texto em markdown\"}},\"required\":[\"name\",\"content\"]}"},
            {"flight_log", "Le o fim do registro de voo (caixa-preta) do GiraOS: eventos, erros e anomalias de UI. which = \"problems\" (so erros/avisos) ou \"full\".",
             "{\"type\":\"object\",\"properties\":{\"which\":{\"type\":\"string\",\"enum\":[\"problems\",\"full\"]},\"lines\":{\"type\":\"integer\",\"description\":\"quantas linhas do fim (1 a 200)\"}}}"},
        };
        n = sizeof(T) / sizeof(T[0]);
        return T;
    }

    bool needs_confirm(const char* name, const char*) const override {
        return kstd::streq(name, "shell") || kstd::streq(name, "write_file") || kstd::streq(name, "save_update");
    }

    // Escopo seguro do Piloto automatico: leitura via shell da lista branca e gravacao so em /disco/assistente/.
    bool auto_ok(const char* name, const char* input) const override {
        json::Doc d;
        const char* in = input ? input : "{}";
        if (!d.parse(in, kstd::strlen(in))) return false;
        if (kstd::streq(name, "save_update")) return true;
        if (kstd::streq(name, "write_file")) { const char* p = d.str(d.get(d.root(), "path")); return path_ok(p) && kstd::starts_with(p, "/disco/assistente/"); }
        if (!kstd::streq(name, "shell")) return false;
        const char* c = d.str(d.get(d.root(), "command"));
        if (!c || !shell_line_ok(c)) return false;
        char first[24]; size_t k = 0;
        while (c[k] && c[k] != ' ' && k + 1 < sizeof(first)) { first[k] = c[k]; ++k; }
        first[k] = 0;
        if (desk_ && desk_->shell_is_alias(first)) return false;   // "ls" apelidado pode ser outra coisa
        for (const char* q = c; *q; ++q) if (*q == ';' || *q == '|' || *q == '&' || *q == '>' || *q == '<' || *q == '`' || *q == '$' || *q == '\n') return false;
        // Sem argumentos: so leitura. "bateria" COM argumentos muda o perfil de energia, por isso fica fora.
        // "ls" aceita argumentos (so lista). shortcut: lista fixa; ampliar so depois de revisar cada comando no ui/shell.hpp.
        static constexpr const char* SO_LEITURA[] = {"sys", "ps", "audit", "bateria", "help"};
        for (const char* w : SO_LEITURA) if (kstd::streq(c, w)) return true;
        if (kstd::streq(c, "ls") || (kstd::starts_with(c, "ls ") && kstd::strlen(c) < 200)) return true;
        return false;
    }

    const char* describe(const char* name, const char* input, char* buf, size_t cap) const override {
        json::Doc d;
        buf[0] = 0;
        const char* in = input ? input : "{}";
        const bool ok = d.parse(in, kstd::strlen(in));
        const char* a = ok ? d.str(d.get(d.root(), kstd::streq(name, "shell") ? "command" : "path")) : "";
        if (kstd::streq(name, "shell")) {
            kstd::strcpy_safe(buf, "rodar no terminal: ", cap);
            if (!shell_line_ok(a)) { kstd::strcat_safe(buf, "(comando recusado: longo demais, espacos repetidos ou caracteres de controle)", cap); return buf; }
        } else if (kstd::streq(name, "write_file")) {   // mostra tamanho e o comeco do conteudo, nao so o caminho
            kstd::strcpy_safe(buf, "gravar o arquivo: ", cap); kstd::strcat_safe(buf, a, cap);
            const int32_t ci = ok ? d.get(d.root(), "content") : -1;
            const char* body = ci >= 0 ? d.str(ci) : "";
            char num[24] = " ("; kstd::cat_u64(num, ci >= 0 ? d.str_len(ci) : 0, sizeof(num)); kstd::strcat_safe(num, " bytes): ", sizeof(num));
            kstd::strcat_safe(buf, num, cap);
            size_t L = kstd::strlen(buf), j = 0;
            for (; body[j] && j < 70 && L + 4 < cap; ++j) buf[L++] = (body[j] == '\n' || body[j] == '\r' || body[j] == '\t') ? ' ' : body[j];
            buf[L] = 0;
            if (body[j]) kstd::strcat_safe(buf, "...", cap);
            return buf;
        }
        else if (kstd::streq(name, "save_update")) { kstd::strcpy_safe(buf, "salvar pacote de atualizacao: ", cap); a = ok ? d.str(d.get(d.root(), "name")) : ""; }
        else { kstd::strcpy_safe(buf, name, cap); kstd::strcat_safe(buf, " ", cap); }
        kstd::strcat_safe(buf, a, cap);
        return buf;
    }

    bool run(const char* name, const char* input, kbuf& out) override {
        json::Doc d;
        const char* in = input ? input : "{}";
        if (!d.parse(in, kstd::strlen(in))) return err(out, "argumentos invalidos (JSON)");
        const int32_t root = d.root();
        if (kstd::streq(name, "shell")) return do_shell(d.str(d.get(root, "command")), out);
        if (kstd::streq(name, "read_file")) return do_read(d.str(d.get(root, "path")), out);
        if (kstd::streq(name, "list_dir")) return do_list(d.str(d.get(root, "path")), out);
        if (kstd::streq(name, "write_file")) {
            const int32_t c = d.get(root, "content");
            return do_write(d.str(d.get(root, "path")), d.str(c), d.str_len(c), out);
        }
        if (kstd::streq(name, "audit_report")) return do_audit(out);
        if (kstd::streq(name, "save_update")) return do_update(d.str(d.get(root, "name")), d.str(d.get(root, "content")), d.str_len(d.get(root, "content")), out);
        if (kstd::streq(name, "flight_log")) {
            const int32_t l = d.get(root, "lines");
            return do_flight(kstd::streq(d.str(d.get(root, "which")), "full"), l >= 0 ? static_cast<int>(d.num(l, 50)) : 50, out);
        }
        return err(out, "ferramenta desconhecida");
    }

private:
    static bool err(kbuf& o, const char* m) { o.append(m, kstd::strlen(m)); return false; }
    static bool has_dotdot(const char* p) { for (; p[0] && p[1]; ++p) if (p[0] == '.' && p[1] == '.') return true; return false; }
    // Linha que cabe inteira na caixa de autorizacao: sem espacos repetidos (que esconderiam o fim) nem controle.
    static constexpr size_t SHELL_MAX = 120;
    static bool shell_line_ok(const char* c) {
        if (!c || !c[0] || kstd::strlen(c) > SHELL_MAX) return false;
        for (const char* q = c; *q; ++q) { if (static_cast<uint8_t>(*q) < 0x20 || static_cast<uint8_t>(*q) == 0x7F) return false; if (q[0] == ' ' && q[1] == ' ') return false; }
        return c[0] != ' ';
    }
    static bool path_ok(const char* p) { return p && p[0] == '/' && !has_dotdot(p) && kstd::strlen(p) < 120; }

    bool do_shell(const char* cmd, kbuf& out) {
        if (!desk_ || !cmd || !cmd[0]) return err(out, "comando vazio");
        if (!shell_line_ok(cmd)) return err(out, "comando recusado: ate 120 caracteres, sem espacos repetidos nem caracteres de controle");
        if ((kstd::starts_with(cmd, "alias ") || kstd::starts_with(cmd, "apelido ")))
            return err(out, "o assistente nao pode criar apelidos de comando");
        const bool ok = desk_->run_shell(cmd, out);
        if (!out.size) lit(out, "(sem saida)");
        return ok;
    }
    bool do_read(const char* path, kbuf& out) {
        if (!fs_ || !path_ok(path)) return err(out, "caminho invalido (use um caminho absoluto, sem ..)");
        const int n = fs_->resolve(path, OmniFS::ROOT);
        if (n < 0) return err(out, "arquivo nao encontrado");
        const OmniNode& nd = fs_->node(n);
        if (nd.is_dir) return err(out, "e uma pasta: use list_dir");
        const size_t want = nd.size_bytes < 8192 ? static_cast<size_t>(nd.size_bytes) : 8192;
        if (!out.reserve(want + 1)) return err(out, "sem memoria");
        size_t got = 0;
        if (want && !fs_->read_stream(n, 0, out.data, want, got)) return err(out, "falha ao ler");
        out.size = got;
        if (nd.size_bytes > want) lit(out, "\n[arquivo maior que 8 KiB: so o comeco]");
        return true;
    }
    bool do_list(const char* path, kbuf& out) {
        if (!fs_ || !path_ok(path)) return err(out, "caminho invalido");
        const int n = fs_->resolve(path, OmniFS::ROOT);
        if (n < 0) return err(out, "pasta nao encontrada");
        if (!fs_->node(n).is_dir) return err(out, "nao e uma pasta");
        int shown = 0;
        for (int c = fs_->node(n).first_child; c >= 0 && shown < 200; c = fs_->node(c).next_sibling, ++shown) {
            const OmniNode& nd = fs_->node(c);
            out.append(nd.name, kstd::strlen(nd.name));
            if (nd.is_dir) lit(out, "/"); else { lit(out, "  ("); append_uint(out, nd.size_bytes); lit(out, " bytes)"); }
            lit(out, "\n");
        }
        if (!shown) lit(out, "(pasta vazia)");
        return true;
    }
    bool do_write(const char* path, const char* data, size_t len, kbuf& out) {
        if (!fs_ || !path_ok(path)) return err(out, "caminho invalido");
        if (!kstd::starts_with(path, "/disco/") && !kstd::starts_with(path, "/usuarios/")) return err(out, "so e permitido gravar em /disco e /usuarios");
        if (len > 64 * 1024) return err(out, "conteudo maior que 64 KiB");
        char dir[128], name[64];
        kstd::strcpy_safe(dir, path, sizeof(dir));
        char* slash = nullptr;
        for (char* q = dir; *q; ++q) if (*q == '/') slash = q;
        if (!slash || !slash[1]) return err(out, "nome de arquivo ausente");
        kstd::strcpy_safe(name, slash + 1, sizeof(name));
        *slash = 0;
        const int parent = dir[0] ? fs_->mkdirs(OmniFS::ROOT, dir) : OmniFS::ROOT;
        if (parent < 0) return err(out, "nao foi possivel criar a pasta");
        int f = fs_->find_child(parent, name);
        if (f < 0) {
            f = fs_->create_bin(parent, name, false, data, len);
            if (f < 0) return err(out, "nao foi possivel criar o arquivo");
        } else if (fs_->node(f).is_dir) return err(out, "ja existe uma pasta com esse nome");
        else if (fs_->write_bin(f, data, len, false) != FsError::OK) return err(out, "o sistema recusou a gravacao (arquivo protegido?)");
        lit(out, "gravado: "); append_uint(out, len); lit(out, " bytes");
        return true;
    }
    // Um trecho do relatorio: titulo + no maximo `cap` bytes (do fim, se tail: o mais recente importa).
    static void section(kbuf& out, const char* title, const kbuf& src, size_t cap, bool tail) {
        lit(out, "\n=== "); out.append(title, kstd::strlen(title)); lit(out, " ===\n");
        if (!src.size) { lit(out, "(vazio)\n"); return; }
        size_t off = 0, n = src.size;
        if (n > cap) { if (tail) off = n - cap; n = cap; }
        out.append(src.data + off, n);
        if (src.size > cap) lit(out, "\n[cortado]");
        lit(out, "\n");
    }
    bool do_audit(kbuf& out) {
        kbuf a;
        do_flight(false, 40, a);              section(out, "registro de voo (problemas, ultimas 40 linhas)", a, 2600, true);  a.release();
        if (desk_) { desk_->run_shell("sys", a); section(out, "comando: sys", a, 1800, false); a.release();
                     desk_->run_shell("audit", a); section(out, "comando: audit", a, 1800, false); a.release(); }
        if (fs_) { const int n = fs_->resolve("/disco/assistente/atualizacoes", OmniFS::ROOT);
                   if (n >= 0 && fs_->node(n).is_dir) { for (int c = fs_->node(n).first_child; c >= 0; c = fs_->node(c).next_sibling) { a.append(fs_->node(c).name, kstd::strlen(fs_->node(c).name)); lit(a, "\n"); } }
                   section(out, "pacotes de atualizacao ja salvos", a, 600, false); a.release(); }
        return true;
    }
    bool do_update(const char* name, const char* data, size_t len, kbuf& out) {
        if (!name || !name[0] || kstd::strlen(name) > 48) return err(out, "nome invalido (1 a 48 caracteres)");
        for (const char* q = name; *q; ++q) { const char ch = *q; if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')) return err(out, "nome so pode ter letras, numeros, - _ ."); }
        if (has_dotdot(name)) return err(out, "nome invalido");
        char path[128];
        kstd::strcpy_safe(path, "/disco/assistente/atualizacoes/", sizeof(path)); kstd::strcat_safe(path, name, sizeof(path));
        const size_t nl = kstd::strlen(name);
        if (nl < 3 || !kstd::streq(name + nl - 3, ".md")) kstd::strcat_safe(path, ".md", sizeof(path));
        return do_write(path, data ? data : "", len, out);
    }
    bool do_flight(bool full, int lines, kbuf& out) {
        if (lines < 1) lines = 1;
        if (lines > 200) lines = 200;
        kbuf all;
        auto sink = [&](const char* p, size_t n) { all.append(p, n); };
        if (full) flightlog::dump_full(sink); else flightlog::dump_problems(sink);
        size_t start = all.size, seen = 0;     // as ultimas `lines` linhas
        while (start > 0 && seen <= static_cast<size_t>(lines)) { --start; if (all.data[start] == '\n' && start + 1 < all.size) ++seen; }
        if (seen > static_cast<size_t>(lines)) ++start;
        out.append(all.data ? all.data + start : "", all.size - start);
        if (!out.size) lit(out, "(registro vazio)");
        all.release();
        return true;
    }

    OmniFS* fs_ = nullptr;
    DeskServices* desk_ = nullptr;
};

} // namespace claude
