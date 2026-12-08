---
name: fuzz-parser
description: Gera e executa harnesses de fuzzing mutacional e corpus adversarial sob ASan+UBSan para todos os parsers de entrada nao confiavel do GiraOS.
---
# Fuzzing de Parsers (GiraOS)

**Alvos obrigatorios:** PPP (`net/ppp.hpp`), DHCP (`net/dhcp.hpp`), DNS (`net/dns.hpp`), HTTP (`net/http.hpp`), TLS (`net/tls.hpp`), X.509 (`net/x509.hpp`), IPv6/NDP (`net/ipv6.hpp`), FAT32/GPT (`kernel/fat32_rw.hpp`), USB descriptors (`arch/usb_universal.hpp`).

1. Para cada parser, exercite entradas: vazias, truncadas (1..N bytes), campos de tamanho maximos (`0xFFFF`/`0xFFFFFFFF`), ponteiros/offsets fora de faixa e mutacoes pseudoaleatorias deterministicas (bit-flip, splice, insert, truncate).
2. Compile com `-std=c++20 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined`.
3. Qualquer crash, OOB, UB ou loop excessivo deve virar teste de regressao RED->GREEN antes da correcao.
4. No CI com `clang++`, execute tambem alvos `-fsanitize=fuzzer,address,undefined`.
