// Fase 2 — Rodada 2 (dedup Nota 7): regressao comportamental da consolidacao
// de duplicatas CRC32/SHA256 e do desktop.
//
// Cobre, com vetores conhecidos (antes/depois da deduplicacao, mesmos valores):
//   * CRC-32/IEEE ("", "abc", "123456789") em TODOS os pontos de entrada que
//     antes tinham implementacao propria: archive, fat32 (convencao de estado
//     bruto), installer64, perf, crc32hw (referencia) e o canonico hashaccel
//     (byte-a-byte e slicing-by-8), incluindo encadeamento por blocos.
//   * CRC-32C/Castagnoli ("", "abc", "123456789") em crc32hw e hashaccel,
//     incluindo seed encadeado e HW-vs-escalar, e a distincao IEEE != C.
//   * CRC-32/MPEG-2 (variante distinta, NAO unificada): valor proprio.
//   * SHA-256 (FIPS 180-4: "", "abc", vetor de 56 bytes, 1.000.000 x 'a'),
//     one-shot e incremental, HW (SHA-NI) vs. software.
//   * ui/desktop.hpp: smoke de compilacao do TU (o arquivo inclui o desktop
//     + desktop_impl.hpp) e chamada real a um metodo movido para fora da
//     classe (`DesktopEnvironment::count_gif_frames`), provando que as
//     definicoes fora-da-classe existem e linkam.
//
// Compilar e rodar com ASan+UBSan -Werror (mesmas flags do Makefile;
// o HAL do host e necessario porque ui/desktop.hpp puxa codigo que usa
// hal::* — mesmo padrao de tests/_telq.cpp e tests/run_integracao.sh):
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase2_dedup_test.cpp arch/host/hal_host.cpp
//       -o build/host/fase2_dedup_test
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../arch/hash_accel.hpp"
#include "../kernel/archive.hpp"
#include "../kernel/crc32_hw.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/installer_stream64.hpp"
#include "../kernel/perf_bench.hpp"
#include "../kernel/media/broadcast.hpp"
#include "../ui/desktop.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

bool hex_eq(const uint8_t* got, const char* want_hex, size_t n) {
    static const char* H = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        if (H[got[i] >> 4] != want_hex[2 * i] || H[got[i] & 15] != want_hex[2 * i + 1]) return false;
    }
    return true;
}

void test_crc32_ieee_vectors() {
    static const uint8_t empty_byte = 0;
    const uint8_t* empty = &empty_byte;
    const uint8_t abc[] = {'a', 'b', 'c'};
    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    // Vetores padrao do CRC-32/IEEE (ZIP/PNG/GZIP).
    check(archive::crc32(empty, 0) == 0x00000000u, "ieee archive crc32('')=0");
    check(archive::crc32(abc, 3) == 0x352441C2u, "ieee archive crc32('abc')=0x352441C2");
    check(archive::crc32(digits, 9) == 0xCBF43926u, "ieee archive crc32('123456789')=0xCBF43926");
    check(archive::crc32_update(archive::crc32_update(0, digits, 5), digits + 5, 4) == 0xCBF43926u,
          "ieee archive crc32 encadeado por blocos");
    check(fat32::crc32(empty, 0) == 0x00000000u, "ieee fat32 crc32('')=0");
    check(fat32::crc32(abc, 3) == 0x352441C2u, "ieee fat32 crc32('abc')=0x352441C2");
    check(fat32::crc32(digits, 9) == 0xCBF43926u, "ieee fat32 crc32('123456789')=0xCBF43926");
    // Convencao de estado bruto do fat32: comeca em 0xFFFFFFFF, fecha com ~.
    check(~fat32::crc32_update(fat32::crc32_update(0xFFFFFFFFu, digits, 5), digits + 5, 4) == 0xCBF43926u,
          "ieee fat32 crc32_update encadeado (estado bruto)");
    check(installer64::crc32_update(0, empty, 0) == 0x00000000u, "ieee installer64 crc32('')=0");
    check(installer64::crc32_update(0, abc, 3) == 0x352441C2u, "ieee installer64 crc32('abc')=0x352441C2");
    check(installer64::crc32_update(installer64::crc32_update(0, digits, 5), digits + 5, 4) == 0xCBF43926u,
          "ieee installer64 crc32 encadeado por blocos");
    uint32_t t[256];
    perf::crc32_tabela(t);
    check(perf::crc32(empty, 0, t) == 0x00000000u, "ieee perf crc32('')=0");
    check(perf::crc32(abc, 3, t) == 0x352441C2u, "ieee perf crc32('abc')=0x352441C2");
    check(perf::crc32(digits, 9, t) == 0xCBF43926u, "ieee perf crc32('123456789')=0xCBF43926");
    uint32_t ti[256];
    crc32hw::tabela_ieee(ti);
    check(crc32hw::ieee_escalar(empty, 0, ti) == 0x00000000u, "ieee crc32hw ieee_escalar('')=0");
    check(crc32hw::ieee_escalar(abc, 3, ti) == 0x352441C2u, "ieee crc32hw ieee_escalar('abc')=0x352441C2");
    check(crc32hw::ieee_escalar(digits, 9, ti) == 0xCBF43926u, "ieee crc32hw ieee_escalar('123456789')=0xCBF43926");
    check(hashaccel::crc32_ieee(empty, 0) == 0x00000000u, "ieee hashaccel crc32_ieee('')=0");
    check(hashaccel::crc32_ieee(abc, 3) == 0x352441C2u, "ieee hashaccel crc32_ieee('abc')=0x352441C2");
    check(hashaccel::crc32_ieee(digits, 9) == 0xCBF43926u, "ieee hashaccel crc32_ieee('123456789')=0xCBF43926");
    check(hashaccel::crc32_ieee_byte_update(0, digits, 9) == 0xCBF43926u,
          "ieee hashaccel byte-a-byte('123456789')=0xCBF43926");
    check(hashaccel::crc32_ieee_update(hashaccel::crc32_ieee_update(0, digits, 5), digits + 5, 4) == 0xCBF43926u,
          "ieee hashaccel slicing-by-8 encadeado por blocos");
    // Slicing-by-8 == byte-a-byte em todos os comprimentos 0..1024.
    uint8_t buf[1024];
    for (size_t i = 0; i < sizeof(buf); ++i) buf[i] = static_cast<uint8_t>((i * 31 + 7) & 0xFF);
    bool slic_ok = true;
    for (size_t n = 0; n <= sizeof(buf); ++n) {
        if (hashaccel::crc32_ieee(buf, n) != hashaccel::crc32_ieee_byte_update(0, buf, n)) { slic_ok = false; break; }
    }
    check(slic_ok, "ieee slicing-by-8 == byte-a-byte em 0..1024 bytes");
    // Todos os pontos de entrada concordam no mesmo buffer de 1 KiB.
    const uint32_t ref = hashaccel::crc32_ieee(buf, sizeof(buf));
    check(archive::crc32(buf, sizeof(buf)) == ref, "ieee archive == canonico em 1 KiB");
    check(fat32::crc32(buf, sizeof(buf)) == ref, "ieee fat32 == canonico em 1 KiB");
    check(installer64::crc32_update(0, buf, sizeof(buf)) == ref, "ieee installer64 == canonico em 1 KiB");
    check(perf::crc32(buf, sizeof(buf), t) == ref, "ieee perf == canonico em 1 KiB");
    check(crc32hw::ieee_escalar(buf, sizeof(buf), ti) == ref, "ieee crc32hw == canonico em 1 KiB");
}

void test_crc32c_vectors() {
    static const uint8_t empty_byte = 0;
    const uint8_t* empty = &empty_byte;
    const uint8_t abc[] = {'a', 'b', 'c'};
    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    // Vetores padrao do CRC-32C/Castagnoli.
    check(crc32hw::crc32c(empty, 0, 0) == 0x00000000u, "crc32c crc32c('')=0");
    check(crc32hw::crc32c(abc, 3, 0) == 0x364B3FB7u, "crc32c crc32c('abc')=0x364B3FB7");
    check(crc32hw::crc32c(digits, 9, 0) == 0xE3069283u, "crc32c crc32c('123456789')=0xE3069283");
    check(crc32hw::crc32c(digits + 5, 4, crc32hw::crc32c(digits, 5, 0)) == 0xE3069283u,
          "crc32c crc32c encadeado por seed");
    uint32_t tc[256];
    crc32hw::tabela(tc);
    check(crc32hw::escalar(empty, 0, tc) == 0x00000000u, "crc32c escalar('')=0");
    check(crc32hw::escalar(digits, 9, tc) == 0xE3069283u, "crc32c escalar('123456789')=0xE3069283");
    cpu::detect(false);
    const cpu::Features& f = cpu::features();
    check(crc32hw::calcular(digits, 9, f, tc) == 0xE3069283u, "crc32c calcular('123456789')=0xE3069283");
    if (f.sse42) {
        check(crc32hw::calcular(digits, 9, f, nullptr) == 0xE3069283u,
              "crc32c calcular com tabela nula usa HW quando disponivel");
    }
    {
        cpu::Features nofeat{};
        check(crc32hw::calcular(digits, 9, nofeat, tc) == 0xE3069283u, "crc32c calcular escalar('123456789')");
        check(crc32hw::calcular(digits, 9, nofeat, nullptr) == 0x00000000u,
              "crc32c calcular escalar sem tabela retorna 0 (contrato)");
    }
    check(crc32hw::confere_check_value(f, tc), "crc32c confere_check_value");
    check(hashaccel::crc32c(empty, 0, f) == 0x00000000u, "crc32c hashaccel crc32c('')=0");
    check(hashaccel::crc32c(abc, 3, f) == 0x364B3FB7u, "crc32c hashaccel crc32c('abc')=0x364B3FB7");
    check(hashaccel::crc32c(digits, 9, f) == 0xE3069283u, "crc32c hashaccel crc32c('123456789')=0xE3069283");
    check(hashaccel::crc32c_sw_update(0, digits, 9) == 0xE3069283u, "crc32c hashaccel escalar('123456789')");
    check(hashaccel::crc32c_update(hashaccel::crc32c_update(0, digits, 5, f), digits + 5, 4, f) == 0xE3069283u,
          "crc32c hashaccel encadeado por blocos");
    if (f.sse42) {
        check(hashaccel::crc32c(digits, 9, f) == hashaccel::crc32c_sw_update(0, digits, 9),
              "crc32c HW (SSE4.2) == escalar");
    }
    // crc32hw e hashaccel concordam; IEEE e CRC-32C sao numeros diferentes (G-04).
    check(crc32hw::crc32c(digits, 9, 0) == hashaccel::crc32c(digits, 9, f), "crc32c crc32hw == hashaccel");
    check(hashaccel::crc32_ieee(digits, 9) != hashaccel::crc32c(digits, 9, f),
          "CRC-32/IEEE != CRC-32C no mesmo vetor (0xCBF43926 != 0xE3069283)");
    // CRC-32/MPEG-2: variante distinta (polinomio nao refletido 0x04C11DB7),
    // mantida separada de proposito — valor proprio, diferente dos dois.
    check(bcast::crc32_mpeg2(digits, 9) == 0x0376E6E7u, "mpeg2 crc32_mpeg2('123456789')=0x0376E6E7");
    check(bcast::crc32_mpeg2(digits, 9) != hashaccel::crc32_ieee(digits, 9) &&
              bcast::crc32_mpeg2(digits, 9) != hashaccel::crc32c(digits, 9, f),
          "mpeg2 distinto de IEEE e de CRC-32C");
}

void test_sha256_vectors() {
    uint8_t out[32];
    // FIPS 180-4.
    crypto::Sha256::hash("", 0, out);
    check(hex_eq(out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 32),
          "sha256('')=e3b0c442...");
    crypto::Sha256::hash("abc", 3, out);
    check(hex_eq(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32),
          "sha256('abc')=ba7816bf...");
    const char* m56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    crypto::Sha256::hash(m56, 56, out);
    check(hex_eq(out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", 32),
          "sha256(vetor 56 bytes)=248d6a61...");
    // 1.000.000 x 'a' (incremental: 1000 blocos de 1000 bytes).
    {
        uint8_t blk[1000];
        std::memset(blk, 'a', sizeof(blk));
        crypto::Sha256 s;
        for (int i = 0; i < 1000; ++i) s.update(blk, sizeof(blk));
        s.final(out);
        check(hex_eq(out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", 32),
              "sha256(1M x 'a')=cdc76e5c...");
    }
    // Incremental == one-shot no mesmo buffer.
    {
        const uint8_t data[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        uint8_t o1[32], o2[32];
        crypto::Sha256::hash(data, sizeof(data), o1);
        crypto::Sha256 s;
        s.update(data, 5);
        s.update(data + 5, 4);
        s.final(o2);
        check(std::memcmp(o1, o2, 32) == 0, "sha256 incremental == one-shot");
    }
    // Caminho com HW (SHA-NI, quando presente) == referencia de software.
    {
        const uint8_t data[] = {'a', 'b', 'c'};
        uint8_t dhw[32], dsw[32];
        hashaccel::sha256(data, 3, dhw);
        hashaccel::sha256_sw(data, 3, dsw);
        check(std::memcmp(dhw, dsw, 32) == 0, "sha256 HW == SW em 'abc'");
        uint8_t big[4096];
        for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>(i * 7 + 1);
        hashaccel::sha256(big, sizeof(big), dhw);
        hashaccel::sha256_sw(big, sizeof(big), dsw);
        check(std::memcmp(dhw, dsw, 32) == 0, "sha256 HW == SW em 4 KiB");
    }
}

void test_desktop_smoke() {
    // A compilacao deste TU ja prova que ui/desktop.hpp + desktop_impl.hpp +
    // desktop_render.hpp formam um todo coerente (declaracoes + definicoes
    // fora-da-classe). Aqui: o tipo esta completo e as tabelas de ordem
    // continuam validas apos a consolidacao.
    check(sizeof(DesktopEnvironment) > 0, "desktop sizeof(DesktopEnvironment) > 0");
    check(win_order_ok(), "desktop WIN_ORDER lista cada janela exatamente uma vez");
    check(WIN_COUNT == 31, "desktop WIN_COUNT == 31");
    // Chamada real a um metodo movido para fora da classe (public static):
    // prova que a definicao em desktop_impl.hpp existe e linka.
    kbuf empty{};
    check(DesktopEnvironment::count_gif_frames(empty) == 0, "desktop count_gif_frames(vazio)=0");
    kbuf gif{};
    static const char gif_data[] = "\x21\xF9\x04\x00\x00\x00\x00\x21\xF9\x04\x00";
    gif.data = const_cast<char*>(gif_data);
    gif.size = sizeof(gif_data) - 1;
    check(DesktopEnvironment::count_gif_frames(gif) == 2, "desktop count_gif_frames(2 marcadores)=2");
}

} // namespace

int main() {
    test_crc32_ieee_vectors();
    test_crc32c_vectors();
    test_sha256_vectors();
    test_desktop_smoke();
    std::printf("[GiraOS Fase2 Dedup Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
