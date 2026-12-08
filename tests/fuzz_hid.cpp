#include "../arch/hid.hpp"
extern "C" {
    int printf(const char*, ...);
    struct timespec { long tv_sec; long tv_nsec; };
    int clock_gettime(int, struct timespec*);
}

static uint64_t now_ns() {
    struct timespec ts{};
    clock_gettime(1 /*CLOCK_MONOTONIC*/, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;
static uint32_t xorshift32() {
    g_rng ^= g_rng >> 12;
    g_rng ^= g_rng << 25;
    g_rng ^= g_rng >> 27;
    return static_cast<uint32_t>((g_rng * 0x2545F4914F6CDD1DULL) >> 32);
}

// Corpus de descritores HID reais (mouse, teclado, gamepad, tablet)
static const uint8_t CORPUS_MOUSE[] = {
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x03, 0x15,0x00, 0x25,0x01,
    0x95,0x03, 0x75,0x01, 0x81,0x02, 0x95,0x01, 0x75,0x05, 0x81,0x03,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x15,0x81, 0x25,0x7F,
    0x75,0x08, 0x95,0x02, 0x81,0x06, 0xC0, 0xC0
};
static const uint8_t CORPUS_KBD[] = {
    0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x05,0x07, 0x19,0xE0, 0x29,0xE7,
    0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x08, 0x81,0x02,
    0x95,0x01, 0x75,0x08, 0x81,0x01, 0x95,0x06, 0x75,0x08,
    0x15,0x00, 0x25,0x65, 0x05,0x07, 0x19,0x00, 0x29,0x65, 0x81,0x00, 0xC0
};
static const uint8_t CORPUS_GAMEPAD[] = {
    0x05,0x01, 0x09,0x05, 0xA1,0x01, 0x09,0x30, 0x09,0x31,
    0x15,0x00, 0x26,0xFF,0x00, 0x75,0x08, 0x95,0x02, 0x81,0x02,
    0x05,0x09, 0x19,0x01, 0x29,0x10, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x10, 0x81,0x02, 0xC0
};
static const uint8_t CORPUS_TABLET[] = {
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x09,0x30, 0x09,0x31,
    0x15,0x00, 0x26,0xFF,0x7F, 0x75,0x10, 0x95,0x02, 0x81,0x02, 0xC0
};

int main() {
    hid::Device dev{};
    // 1. Verificar corpus real
    if (!hid::parse(CORPUS_MOUSE, sizeof(CORPUS_MOUSE), dev) || dev.kind != hid::Kind::MOUSE) {
        printf("FAIL: corpus mouse\n"); return 1;
    }
    if (!hid::parse(CORPUS_KBD, sizeof(CORPUS_KBD), dev) || dev.kind != hid::Kind::KEYBOARD) {
        printf("FAIL: corpus keyboard\n"); return 1;
    }
    if (!hid::parse(CORPUS_GAMEPAD, sizeof(CORPUS_GAMEPAD), dev) || dev.kind != hid::Kind::GAMEPAD) {
        printf("FAIL: corpus gamepad\n"); return 1;
    }
    if (!hid::parse(CORPUS_TABLET, sizeof(CORPUS_TABLET), dev) || dev.kind != hid::Kind::TABLET) {
        printf("FAIL: corpus tablet\n"); return 1;
    }

    // 2. Verificar teto de 8192 bits e item longo 0xFE malformado
    uint8_t bad_long[] = { 0xFE, 0xFF, 0x00, 0x01, 0x02 };
    uint64_t bl0 = hid::diag().bad_long_items;
    hid::parse(bad_long, sizeof(bad_long), dev);
    if (hid::diag().bad_long_items <= bl0) {
        printf("FAIL: item longo 0xFE malformado nao contabilizado\n"); return 1;
    }

    // Estouro de 8192 bits (5x rcount=64 * rsize=32 = 10240 bits > 8192)
    uint8_t huge_bits[] = {
        0x05,0x01, 0x09,0x05, 0xA1,0x01, 0x09,0x30,
        0x75,0x20, 0x95,0x40,
        0x81,0x02, 0x81,0x02, 0x81,0x02, 0x81,0x02, 0x81,0x02, 0xC0
    };
    uint64_t rf0 = hid::diag().rejected_fields;
    hid::parse(huge_bits, sizeof(huge_bits), dev);
    if (hid::diag().rejected_fields <= rf0) {
        printf("FAIL: estouro > 8192 bits nao rejeitado\n"); return 1;
    }

    // 3. Fuzzing >= 1.000.000 entradas (mutacao do corpus + aleatorio) sob ASan+UBSan
    constexpr uint32_t ITERS = 1000000;
    const uint8_t* corpus[4] = { CORPUS_MOUSE, CORPUS_KBD, CORPUS_GAMEPAD, CORPUS_TABLET };
    const size_t clen[4] = { sizeof(CORPUS_MOUSE), sizeof(CORPUS_KBD), sizeof(CORPUS_GAMEPAD), sizeof(CORPUS_TABLET) };
    uint8_t buf[256]{};
    uint8_t rep[64]{};
    uint64_t t_start = now_ns();
    uint64_t max_single_ns = 0;
    uint32_t parsed_ok = 0;

    for (uint32_t it = 0; it < ITERS; ++it) {
        size_t len = 0;
        if ((it & 1) == 0) {
            int ci = it & 3;
            len = clen[ci];
            memcpy(buf, corpus[ci], len);
            int muts = 1 + (xorshift32() & 7);
            for (int m = 0; m < muts; ++m) buf[xorshift32() % len] = static_cast<uint8_t>(xorshift32());
            if ((xorshift32() & 15) == 0) len = xorshift32() % (len + 1);
        } else {
            len = xorshift32() % 128;
            for (size_t k = 0; k < len; ++k) buf[k] = static_cast<uint8_t>(xorshift32());
        }
        uint64_t t0 = (it & 1023) == 0 ? now_ns() : 0;
        bool ok = hid::parse(buf, len, dev);
        if (ok) {
            ++parsed_ok;
            // Garantir que nenhum campo excede MAX_REPORT_BITS
            for (int f = 0; f < dev.nf; ++f) {
                if (static_cast<uint32_t>(dev.f[f].bit) + dev.f[f].size > hid::MAX_REPORT_BITS) {
                    printf("FAIL: campo excedeu MAX_REPORT_BITS na iter %u\n", it);
                    return 1;
                }
            }
            if ((it & 31) == 0) {
                hid::PadState ps{};
                hid::decode_pad(dev, rep, sizeof(rep), ps);
            }
        }
        if (t0) {
            uint64_t dt = now_ns() - t0;
            if (dt > max_single_ns) max_single_ns = dt;
            // Bound de sanidade contra travamento patologico de UMA entrada, nao
            // SLA de latencia: o parse em si e da ordem de microssegundos e o
            // relogio de parede inclui desscheduling. 5 ms da margem sobre o
            // pior observado sob carga (1,62 ms); antes era 1 ms e falhava
            // ~1 em 5 execucoes do mesmo binario sob carga.
            if (dt > 5000000ULL) {
                printf("FAIL: entrada excedeu 5 ms (%llu ns)\n", (unsigned long long)dt);
                return 1;
            }
        }
    }
    uint64_t total_ms = (now_ns() - t_start) / 1000000ULL;
    printf("PASS: T-15 fuzz_hid %u entradas em %llu ms (max_sample=%llu ns, parsed=%u, rejected_fields=%llu, bad_long=%llu)\n",
           ITERS, (unsigned long long)total_ms, (unsigned long long)max_single_ns, parsed_ok,
           (unsigned long long)hid::diag().rejected_fields, (unsigned long long)hid::diag().bad_long_items);
    return 0;
}
