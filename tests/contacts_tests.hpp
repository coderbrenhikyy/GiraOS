#pragma once
// v2.6 — Contatos (vCard 2.1/3.0/4.0, CSV Google/Outlook, busca T9, mescla)
// e CardDAV (Base64, XML multistatus, descoberta RFC 6764 + REPORT + PUT).
#include "../kernel/contacts.hpp"
#include "../net/carddav.hpp"

namespace contest {

inline void test_vcard() {
    // vCard 3.0 do iCloud: dobra de linha, grupos (item1.), parametros TYPE, escapes.
    const char* icloud =
        "BEGIN:VCARD\r\nVERSION:3.0\r\nPRODID:-//Apple Inc.//iOS 18//EN\r\n"
        "N:Guimar\xC3\xA3""es;Jo\xC3\xA3o;;;\r\nFN:Jo\xC3\xA3o Guimar\xC3\xA3""es\r\n"
        "ORG:Constru\xC3\xA7\xC3\xB5""es Rio;\r\n"
        "item1.TEL;type=CELL;type=pref:(21) 99876-5432\r\n"
        "TEL;TYPE=WORK:+55 21 3333-4444\r\n"
        "EMAIL;type=INTERNET;type=HOME:joao@example.com\r\n"
        "NOTE:linha um\\nlinha dois\\, com v\xC3\xADrgula e uma nota longa que o servidor do\r\n"
        "  iCloud dobrou\r\n"
        "BDAY:1990-05-12\r\nUID:ABCD-1234\r\nEND:VCARD\r\n"
        // vCard 2.1 de celular antigo: QUOTED-PRINTABLE com quebra suave
        "BEGIN:VCARD\r\nVERSION:2.1\r\n"
        "N;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:Concei=C3=A7=C3=A3o;Maria;;;\r\n"
        "FN;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:Maria Concei=C3=A7=\r\n"
        "=C3=A3o\r\n"
        "TEL;CELL:021987654321\r\nEND:VCARD\r\n";
    kvec<contatos::Contact> v;
    size_t n = contatos::parse_vcards(icloud, kstd::strlen(icloud), v, "icloud");
    CHECK(n == 2, "contatos: dois vCards lidos (3.0 iCloud + 2.1 QP)");
    if (n == 2) {
        const contatos::Contact& a = v[0];
        CHECK(kstd::streq(a.fn, "Jo\xC3\xA3o Guimar\xC3\xA3""es") && kstd::streq(a.given, "Jo\xC3\xA3o") && kstd::streq(a.family, "Guimar\xC3\xA3""es"), "contatos: FN/N com acentos");
        CHECK(a.ntel == 2 && kstd::streq(a.tel[0].tipo, "celular") && kstd::streq(a.tel[1].tipo, "trabalho"), "contatos: telefones com tipos (grupo item1. aceito)");
        CHECK(kstd::streq(a.tel[0].num, "+5521998765432"), "contatos: telefone normalizado em E.164 (+55 DDD)");
        CHECK(a.nemail == 1 && kstd::streq(a.email[0].addr, "joao@example.com"), "contatos: e-mail");
        CHECK(kstd::starts_with(a.note, "linha um\nlinha dois, com v") && kstd::ends_with(a.note, "o servidor do iCloud dobrou"), "contatos: escapes \\n \\, e desdobra de linha");
        CHECK(kstd::streq(a.uid, "ABCD-1234") && kstd::streq(a.bday, "1990-05-12") && kstd::streq(a.org, "Constru\xC3\xA7\xC3\xB5""es Rio"), "contatos: UID, aniversario, empresa");
        CHECK(kstd::streq(v[1].fn, "Maria Concei\xC3\xA7\xC3\xA3o") && kstd::streq(v[1].family, "Concei\xC3\xA7\xC3\xA3o"), "contatos: QUOTED-PRINTABLE com quebra suave (vCard 2.1)");
        CHECK(kstd::streq(v[1].tel[0].num, "+5521987654321"), "contatos: 0 + DDD + numero vira +55");
        // ida e volta
        kbuf b; contatos::serialize(a, b);
        kvec<contatos::Contact> w;
        CHECK(contatos::parse_vcards(b.data, b.size, w, "local") == 1 && kstd::streq(w[0].fn, a.fn) && kstd::streq(w[0].note, a.note) && w[0].ntel == 2 && kstd::streq(w[0].tel[1].num, a.tel[1].num), "contatos: serializar -> ler devolve o mesmo contato");
        bool fold_ok = true; size_t col = 0;
        for (size_t i = 0; i < b.size; ++i) { if (b.data[i] == '\n') col = 0; else if (b.data[i] != '\r' && ++col > 75) fold_ok = false; }
        CHECK(fold_ok, "contatos: linhas dobradas em 75 octetos (RFC 6350)");
        b.release(); w.release();
    }
    v.release();
}

inline void test_book() {
    contatos::Book bk;
    contatos::Contact c{};
    kstd::strcpy_safe(c.fn, "Ana Lu\xC3\xADsa Prado", sizeof(c.fn)); kstd::strcpy_safe(c.tel[0].num, "(21) 98888-1111", 24); c.ntel = 1; bk.add(c);
    contatos::Contact d{}; kstd::strcpy_safe(d.fn, "Bruno Costa", sizeof(d.fn)); kstd::strcpy_safe(d.tel[0].num, "11 97777-2222", 24); d.ntel = 1; d.fav = true; bk.add(d);
    contatos::Contact e{}; kstd::strcpy_safe(e.fn, "\xC3\x89rica Alves", sizeof(e.fn)); kstd::strcpy_safe(e.email[0].addr, "erica@ex.com", 64); e.nemail = 1; bk.add(e);
    uint32_t ids[8];
    int k = bk.search("lui", ids, 8);
    CHECK(k == 1 && kstd::streq(bk.by_id(ids[0])->fn, "Ana Lu\xC3\xADsa Prado"), "contatos: busca ignora acento (lui -> Luisa)");
    k = bk.search("erica", ids, 8);
    CHECK(k == 1 && bk.by_id(ids[0])->nemail == 1, "contatos: busca 'erica' acha 'Erica'");
    k = bk.search("27", ids, 8);                       // T9: B=2 R=7 -> "Br"uno
    CHECK(k >= 1 && kstd::streq(bk.by_id(ids[0])->fn, "Bruno Costa"), "contatos: discador T9 (27 -> Bruno)");
    k = bk.search("1111", ids, 8);
    CHECK(k == 1 && kstd::starts_with(bk.by_id(ids[0])->fn, "Ana"), "contatos: busca por final do numero");
    const contatos::Contact* who = bk.caller("+5521988881111");
    CHECK(who && kstd::starts_with(who->fn, "Ana"), "contatos: identificador de chamadas casa formatos diferentes");
    CHECK(!bk.caller("+5521900000000"), "contatos: numero desconhecido nao identifica ninguem");
    // mescla: mesmo telefone em outro formato -> nao duplica
    const char* dup = "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ana Prado\r\nTEL:+55 21 98888-1111\r\nEMAIL:ana@ex.com\r\nEND:VCARD\r\n"
                      "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Carlos Novo\r\nTEL:+55 31 3222-0000\r\nEND:VCARD\r\n";
    contatos::Book::ImportResult r = bk.import_vcf(dup, kstd::strlen(dup), "google");
    CHECK(r.lidos == 2 && r.novos == 1 && r.mesclados == 1 && bk.size() == 4, "contatos: importacao mescla duplicado por telefone");
    const contatos::Contact* ana = bk.caller("21988881111");
    CHECK(ana && ana->nemail == 1 && kstd::streq(ana->email[0].addr, "ana@ex.com"), "contatos: mescla acrescenta o e-mail novo");
    // CSV do Google Contatos
    const char* csv =
        "Name,Given Name,Family Name,Organization 1 - Name,E-mail 1 - Value,Phone 1 - Type,Phone 1 - Value\r\n"
        "\"Dias, Pedro\",Pedro,Dias,\"Acme, Ltda\",pedro@ex.com,Mobile,+55 21 97000-0001\r\n"
        "Lia,Lia,,,lia@ex.com,Home,2133330002\r\n";
    r = bk.import_csv(csv, kstd::strlen(csv));
    CHECK(r.lidos == 2 && r.novos == 2, "contatos: CSV do Google (aspas e virgulas dentro de campos)");
    const contatos::Contact* pd = bk.caller("+5521970000001");
    CHECK(pd && kstd::streq(pd->org, "Acme, Ltda") && kstd::streq(pd->fn, "Dias, Pedro"), "contatos: CSV preserva campos com virgula");
    bk.sort_by_name();
    bool sorted = true;
    for (size_t i = 1; i < bk.v.size; ++i) { char a[64], b[64]; contatos::fold(bk.v[i - 1].fn, a, 64); contatos::fold(bk.v[i].fn, b, 64); if (kstd::strcmp(a, b) > 0) sorted = false; }
    CHECK(sorted && contatos::lower_ascii('E') == 'e', "contatos: ordem alfabetica sem acento (Erica entre Dias e Lia)");
    kbuf out; bk.export_vcf(out);
    kvec<contatos::Contact> back;
    CHECK(contatos::parse_vcards(out.data, out.size, back, "local") == bk.size(), "contatos: exportar .vcf e reler devolve todos");
    out.release(); back.release();
    CHECK(bk.remove(ids[0]) && bk.size() == 5, "contatos: remover");
    bk.release();
}

inline void test_carddav() {
    char b[64];
    carddav::b64_encode(reinterpret_cast<const uint8_t*>("Man"), 3, b, sizeof(b)); bool ok = kstd::streq(b, "TWFu");
    carddav::b64_encode(reinterpret_cast<const uint8_t*>("Ma"), 2, b, sizeof(b)); ok = ok && kstd::streq(b, "TWE=");
    carddav::b64_encode(reinterpret_cast<const uint8_t*>("M"), 1, b, sizeof(b)); ok = ok && kstd::streq(b, "TQ==");
    carddav::b64_encode(reinterpret_cast<const uint8_t*>(""), 0, b, sizeof(b)); ok = ok && b[0] == 0;
    CHECK(ok, "carddav: Base64 RFC 4648 (vetores de teste, preenchimento)");
    CHECK(carddav::b64_encode(reinterpret_cast<const uint8_t*>("abcdef"), 6, b, 8) == 0, "carddav: Base64 recusa buffer pequeno");

    carddav::Sync s;
    s.set_offline(true);
    s.configure("https://contacts.icloud.com/", "joao@icloud.com", "abcd-efgh-ijkl-mnop");
    CHECK(kstd::streq(s.auth_header(), "Authorization: Basic am9hb0BpY2xvdWQuY29tOmFiY2QtZWZnaC1pamtsLW1ub3A=\r\n"), "carddav: cabecalho Basic correto");
    contatos::Book bk;
    contatos::Contact mine{}; kstd::strcpy_safe(mine.fn, "Local Somente", 64); kstd::strcpy_safe(mine.tel[0].num, "21 3000-0000", 24); mine.ntel = 1; bk.add(mine);
    static net::Stack none_stack; net::Stack* none = &none_stack;   // nunca usada em modo offline
    s.start(*none, &bk, "icloud");
    CHECK(s.step() == carddav::Step::PRINCIPAL && kstd::streq(s.last_method(), "PROPFIND") && kstd::streq(s.last_url(), "https://contacts.icloud.com/.well-known/carddav"), "carddav: descoberta comeca em /.well-known/carddav");
    const char* r1 = "<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\"><d:response><d:href>/</d:href><d:propstat><d:prop>"
                     "<d:current-user-principal><d:href>/1234567/principal/</d:href></d:current-user-principal></d:prop></d:propstat></d:response></d:multistatus>";
    s.feed(*none, carddav::Step::PRINCIPAL, r1, kstd::strlen(r1));
    CHECK(s.step() == carddav::Step::HOME && kstd::streq(s.last_url(), "https://contacts.icloud.com/1234567/principal/"), "carddav: principal -> PROPFIND do principal");
    // iCloud devolve home-set em OUTRO host (p12-contacts...) com prefixo sem 'd:'
    const char* r2 = "<multistatus xmlns=\"DAV:\"><response><href>/1234567/principal/</href><propstat><prop>"
                     "<addressbook-home-set xmlns=\"urn:ietf:params:xml:ns:carddav\"><href xmlns=\"DAV:\">https://p12-contacts.icloud.com:443/1234567/carddavhome/</href></addressbook-home-set>"
                     "</prop></propstat></response></multistatus>";
    s.feed(*none, carddav::Step::HOME, r2, kstd::strlen(r2));
    CHECK(s.step() == carddav::Step::BOOKS && kstd::streq(s.last_url(), "https://p12-contacts.icloud.com:443/1234567/carddavhome/"), "carddav: home-set absoluto (outro servidor) respeitado");
    const char* r3 = "<d:multistatus xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:carddav\">"
                     "<d:response><d:href>/1234567/carddavhome/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop></d:propstat></d:response>"
                     "<d:response><d:href>/1234567/carddavhome/card/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/><c:addressbook/></d:resourcetype><d:displayname>Card &amp; Cia</d:displayname></d:prop></d:propstat></d:response>"
                     "</d:multistatus>";
    int names = 0;
    carddav::multistatus(r3, kstd::strlen(r3), [&](const carddav::Resource& r, const char*, size_t) { if (kstd::streq(r.name, "Card & Cia") && r.addressbook) ++names; });
    CHECK(names == 1, "carddav: multistatus decodifica entidades e reconhece addressbook");
    s.feed(*none, carddav::Step::BOOKS, r3, kstd::strlen(r3));
    CHECK(s.step() == carddav::Step::FETCH && kstd::streq(s.last_method(), "REPORT") && kstd::streq(s.book_url(), "https://p12-contacts.icloud.com:443/1234567/carddavhome/card/"), "carddav: escolhe o catalogo (nao a colecao-pai) e faz REPORT");
    const char* r4 = "<d:multistatus xmlns:d=\"DAV:\" xmlns:card=\"urn:ietf:params:xml:ns:carddav\">"
                     "<d:response><d:href>/1234567/carddavhome/card/A1.vcf</d:href><d:propstat><d:prop><d:getetag>\"e-1\"</d:getetag>"
                     "<card:address-data>BEGIN:VCARD&#13;\nVERSION:3.0&#13;\nUID:A1&#13;\nFN:Tia N&#xEA;ide&#13;\nTEL;TYPE=CELL:+5521911112222&#13;\nEND:VCARD&#13;\n</card:address-data></d:prop></d:propstat></d:response>"
                     "<d:response><d:href>/1234567/carddavhome/card/B2.vcf</d:href><d:propstat><d:prop><d:getetag>\"e-2\"</d:getetag>"
                     "<card:address-data><![CDATA[BEGIN:VCARD\r\nVERSION:3.0\r\nUID:B2\r\nFN:Primo <Z\xC3\xA9>\r\nEND:VCARD\r\n]]></card:address-data></d:prop></d:propstat></d:response>"
                     "</d:multistatus>";
    s.feed(*none, carddav::Step::FETCH, r4, kstd::strlen(r4));
    const contatos::Contact* tia = bk.caller("21911112222");
    CHECK(s.received() == 2 && s.added() == 2 && tia && kstd::streq(tia->fn, "Tia N\xC3\xAAide") && kstd::streq(tia->etag, "e-1") && kstd::streq(tia->href, "/1234567/carddavhome/card/A1.vcf"), "carddav: REPORT importa vCards (entidades &#13; &#xEA;) com href/ETag");
    bool primo = false; for (size_t i = 0; i < bk.v.size; ++i) if (kstd::streq(bk.v[i].fn, "Primo <Z\xC3\xA9>")) primo = true;
    CHECK(primo, "carddav: vCard dentro de CDATA");
    CHECK(s.step() == carddav::Step::UPLOAD && kstd::streq(s.last_method(), "PUT") && kstd::starts_with(s.last_url(), "https://p12-contacts.icloud.com:443/1234567/carddavhome/card/") && kstd::ends_with(s.last_url(), ".vcf")
          && kstd::contains(s.last_body(), "FN:Local Somente"), "carddav: contato so local e enviado por PUT (If-None-Match)");
    const contatos::Contact* loc = bk.caller("2130000000");
    CHECK(loc && kstd::starts_with(loc->href, "/1234567/carddavhome/card/"), "carddav: contato enviado ganha href do servidor");
    // erros com mensagem clara
    carddav::Sync f; f.set_offline(true); f.configure("https://x.example", "u", "p"); f.start(*none, &bk, "carddav");
    f.feed(*none, carddav::Step::PRINCIPAL, "<multistatus/>", 14);
    CHECK(f.step() == carddav::Step::FAILED && kstd::contains(f.error(), "principal"), "carddav: resposta sem principal falha com mensagem clara");
    size_t cs, ce;
    CHECK(!carddav::xml_find("<a><b>sem fim", 13, 0, "b", cs, ce), "carddav: XML truncado nao le fora do buffer");
    s.release(); f.release(); bk.release();
}

inline void test_contacts() {
    test_vcard();  
    test_book();   
    test_carddav();
}

} // namespace contest
