#pragma once
// v2.6 — apps novos: Lanterna (Morse ITU, temperatura de cor), campo de texto
// UTF-8, Central de telefonia (GiraLink: mensagem, recibos, digitando, eco;
// persistencia de agenda/mensagens/ligacoes no OmniFS) e roteador global.
#include "../ui/line_edit.hpp"
#include "../ui/apps/app_lanterna.hpp"
#include "../ui/telefonia_central.hpp"

namespace apps26test {

inline int soma(const int8_t* s, int n) { int t = 0; for (int i = 0; i < n; ++i) t += s[i] < 0 ? -s[i] : s[i]; return t; }

inline void test_lanterna() {
    int8_t q[128];
    // "PARIS " e a palavra-padrao da ITU: exatamente 50 unidades com o espaco final.
    int n = lanterna::compilar("PARIS", q, 128);
    CHECK(soma(q, n) == 50, "lanterna: PARIS = 50 unidades (padrao ITU-R M.1677)");
    n = lanterna::compilar("SOS", q, 128);
    CHECK(soma(q, n) == 34, "lanterna: SOS = 34 unidades (8 + 14 + 12)");
    // S = . . .  -> aceso em [0,1) [2,3) [4,5); apagado [5,8) (intervalo entre letras = 3)
    CHECK(lanterna::aceso(q, n, 200, 0) && !lanterna::aceso(q, n, 200, 200) && lanterna::aceso(q, n, 200, 400), "lanterna: pontos de S alternam a cada unidade");
    CHECK(!lanterna::aceso(q, n, 200, 5 * 200) && !lanterna::aceso(q, n, 200, 7 * 200 + 199), "lanterna: pausa de 3 unidades entre letras");
    CHECK(lanterna::aceso(q, n, 200, 8 * 200) && lanterna::aceso(q, n, 200, 10 * 200 + 199) && !lanterna::aceso(q, n, 200, 11 * 200), "lanterna: traco de O dura 3 unidades");
    CHECK(lanterna::aceso(q, n, 200, 34 * 200), "lanterna: sequencia repete apos a pausa de palavra (7)");
    n = lanterna::compilar("A B", q, 128);
    CHECK(soma(q, n) == (1 + 1 + 3 + 7) + (3 + 1 + 1 + 1 + 1 + 1 + 1 + 7), "lanterna: espaco vira pausa de 7 unidades");
    CHECK(lanterna::compilar("", q, 128) == 0 && !lanterna::aceso(q, 0, 200, 123), "lanterna: texto vazio nao acende");
    CHECK(lanterna::compilar("ÇÃ?!", q, 128) == 0, "lanterna: caracteres sem Morse sao ignorados");
    Color c27 = lanterna::kelvin(2700), c65 = lanterna::kelvin(6500), c40 = lanterna::kelvin(4000);
    CHECK(c27.r == 255 && c27.g > 160 && c27.g < 175 && c27.b > 75 && c27.b < 100, "lanterna: 2700 K = branco quente (255,~167,~87)");
    CHECK(c65.r == 255 && c65.g > 245 && c65.b > 240, "lanterna: 6500 K ~ branco neutro D65");
    CHECK(c40.r == 255 && c40.g > c27.g && c40.g < c65.g && c40.b > c27.b && c40.b < c65.b, "lanterna: curva de Planck monotona entre 2700 e 6500 K");
}

inline InputEvent tecla(Key k, uint32_t cp = 0) { InputEvent e; e.type = InputEvent::Type::KEY; e.key = k; e.cp = cp; return e; }

inline void test_line_edit() {
    LineEdit<8> le; le.focus = true;
    le.key(tecla(Key::CHAR, 'a')); le.key(tecla(Key::CHAR, 0xE7));   // "aç"
    CHECK(le.len == 3 && kstd::streq(le.buf, "a\xC3\xA7"), "campo: UTF-8 de 2 bytes");
    le.key(tecla(Key::BACKSPACE));
    CHECK(le.len == 1 && kstd::streq(le.buf, "a"), "campo: apagar remove o caractere inteiro (nao meio UTF-8)");
    for (int i = 0; i < 20; ++i) le.key(tecla(Key::CHAR, 'x'));
    CHECK(le.len == 6 && le.buf[6] == 0, "campo: nunca estoura o buffer (N-2 bytes + NUL)");
    CHECK(le.key(tecla(Key::ENTER)) == 2 && le.key(tecla(Key::ESC)) == 3 && !le.focus, "campo: Enter=2, Esc=3 e perde foco");
    CHECK(le.key(tecla(Key::CHAR, 'z')) == 0, "campo: sem foco ignora teclas");
    LineEdit<16> num; num.focus = true;
    auto ok = [](uint32_t c) { return c >= '0' && c <= '9'; };
    num.key(tecla(Key::CHAR, '2'), ok); num.key(tecla(Key::CHAR, 'b'), ok); num.key(tecla(Key::CHAR, '1'), ok);
    CHECK(kstd::streq(num.buf, "21"), "campo: filtro de caracteres (discador aceita so digitos)");
}

inline void dgram(telefonia::Central& c, const char* s) { c.gl_input(0xC0A84D0Au, reinterpret_cast<const uint8_t*>(s), kstd::strlen(s)); }

inline void test_central() {
    static telefonia::Central c;
    c.set_meu_numero("+5521911110000");
    dgram(c, "GLNK1|H|+5521988887777|Ana Lima|0|");
    const telefonia::Par* ps[4];
    CHECK(c.pares(ps, 4) == 1 && kstd::streq(ps[0]->nome, "Ana Lima") && ps[0]->ip == 0xC0A84D0Au, "giralink: anuncio registra o par (nome e IP)");
    dgram(c, "GLNK1|M|+5521988887777|Ana Lima|7|Oi! Tudo bem? | com barra");
    CHECK(c.msgs().size == 1 && !c.msgs()[0].saida && c.msgs()[0].via == telefonia::Via::GIRALINK && kstd::streq(c.msgs()[0].texto, "Oi! Tudo bem? | com barra"), "giralink: mensagem recebida (texto pode conter '|')");
    CHECK(c.nao_lidas() == 1 && c.nao_lidas("21988887777") == 1, "giralink: conta nao lidas por conversa (numero em qualquer formato)");
    c.marcar_lidas("+55 21 98888-7777");
    CHECK(c.nao_lidas() == 0, "giralink: marcar como lida");
    dgram(c, "GLNK1|M|+5521911110000|Eu|1|eco");
    CHECK(c.msgs().size == 1, "giralink: ignora o proprio anuncio/mensagem (eco de broadcast)");
    dgram(c, "LIXO|M|x|y|1|z"); dgram(c, "GLNK1|M"); dgram(c, "GLNK1|M||||");
    CHECK(c.msgs().size == 1, "giralink: datagramas malformados descartados");
    c.injetar_msg("+5521988887777", "resposta", true, telefonia::Via::GIRALINK, 100, telefonia::Estado::ENVIADA);
    dgram(c, "GLNK1|A|+5521988887777|Ana Lima|0|");
    CHECK(c.msgs()[1].estado == telefonia::Estado::ENTREGUE, "giralink: recibo de entrega");
    dgram(c, "GLNK1|R|+5521988887777|Ana Lima|0|");
    CHECK(c.msgs()[1].estado == telefonia::Estado::LIDA, "giralink: recibo de leitura");
    dgram(c, "GLNK1|A|+5521988887777|Ana Lima|0|");
    CHECK(c.msgs()[1].estado == telefonia::Estado::LIDA, "giralink: recibo atrasado nao regride o estado");
    dgram(c, "GLNK1|T|+5521988887777|Ana Lima|0|");
    CHECK(c.digitando_agora("+5521988887777"), "giralink: indicador 'digitando'");
    int idx[4];
    c.injetar_msg("+5521977776666", "outro", false, telefonia::Via::SMS, 200, telefonia::Estado::RECEBIDA);
    CHECK(c.conversas(idx, 4) == 2 && kstd::streq(c.msgs()[static_cast<size_t>(idx[0])].peer, "+5521977776666"), "mensagens: conversas ordenadas pela mais recente");
    char nm[64];
    CHECK(kstd::streq(c.nome_de("+5521988887777", nm, sizeof(nm)), "Ana Lima"), "mensagens: nome pelo par GiraLink quando nao esta na agenda");
    contatos::Contact k{}; kstd::strcpy_safe(k.fn, "Bruno Souza", sizeof(k.fn)); kstd::strcpy_safe(k.tel[0].num, "+5521977776666", sizeof(k.tel[0].num)); k.ntel = 1;
    c.agenda().add(k);
    CHECK(kstd::streq(c.nome_de("21977776666", nm, sizeof(nm)), "Bruno Souza"), "mensagens: identificador pela agenda");
    CHECK(!c.enviar("21955554444", "sem via") && c.msgs()[c.msgs().size - 1].estado == telefonia::Estado::FALHOU, "mensagens: sem modem nem par online o envio falha de forma honesta");
    c.injetar_lig("+5521977776666", telefonia::TipoLig::PERDIDA, 300, 0);
    c.injetar_lig("+5521988887777", telefonia::TipoLig::FEITA, 400, 125);

    // persistencia: salva no OmniFS e recarrega numa Central nova
    BootInfo bi{};
    static OmniFS fs; fs.init(bi, "x", "y");
    AppEnv env; env.fs = &fs; env.info = &bi;
    static telefonia::Central d;
    CHECK(c.msgs().size == 4, "mensagens: falha registrada");
    c.apagar_conversa("+5521955554444");
    CHECK(c.msgs().size == 3, "mensagens: apagar conversa remove so aquele interlocutor");
    // c nao tem fs: copia os dados para uma Central anexada ao OmniFS
    static telefonia::Central e; e.attach(env);
    for (size_t i = 0; i < c.msgs().size; ++i) { const telefonia::Msg& m = c.msgs()[i]; e.injetar_msg(m.peer, m.texto, m.saida, m.via, m.t, m.estado); }
    e.injetar_msg("+5521977776666", "linha1\nlinha2\tcom tab \\ barra", true, telefonia::Via::SMS, 500, telefonia::Estado::ENVIANDO);
    for (size_t i = 0; i < c.ligs().size; ++i) e.injetar_lig(c.ligs()[i].num, c.ligs()[i].tipo, c.ligs()[i].t, c.ligs()[i].dur_s);
    e.agenda().add(k);
    e.salvar();
    int dir = fs.resolve("/disco/telefonia", OmniFS::ROOT);
    CHECK(dir >= 0 && fs.find_child(dir, "mensagens.tsv") >= 0 && fs.find_child(dir, "agenda.vcf") >= 0 && fs.find_child(dir, "ligacoes.tsv") >= 0, "persistencia: grava agenda.vcf, mensagens.tsv e ligacoes.tsv");
    d.attach(env);
    CHECK(d.msgs().size == e.msgs().size && d.ligs().size == 2 && d.agenda().size() == 1, "persistencia: recarrega tudo numa Central nova");
    const telefonia::Msg& ult = d.msgs()[d.msgs().size - 1];
    CHECK(kstd::streq(ult.texto, "linha1\nlinha2\tcom tab \\ barra"), "persistencia: quebra de linha, tab e barra invertida preservados");
    CHECK(ult.estado == telefonia::Estado::FALHOU, "persistencia: envio interrompido pelo desligamento vira 'falhou' (nao fica 'enviando' para sempre)");
    CHECK(d.ligs()[1].dur_s == 125 && d.ligs()[0].tipo == telefonia::TipoLig::PERDIDA, "persistencia: historico de chamadas com duracao e tipo");
}

inline void test_apps26() {
    test_lanterna();
    test_line_edit();
    test_central();
    CHECK(!router::global().running(), "roteador global: parado ate o usuario ligar o compartilhamento");
}

} // namespace apps26test
