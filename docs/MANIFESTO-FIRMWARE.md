# Manifesto de firmware — formato e como fixar hashes

## 1. Por que existe um manifesto

Firmware de Wi-Fi/Bluetooth/tuner é código que roda **dentro do
dispositivo**, fora do controle do kernel. Carregar um blob errado (versão
trocada, arquivo corrompido, arquivo malicioso no lugar do original) pode
derrubar o rádio ou, pior, executar código não confiável no dispositivo.
Por isso este módulo **nunca carrega firmware sem hash fixado**, exceto com
confirmação explícita do usuário (ver `INTEGRACAO.md` §5).

O manifesto é a lista de hashes confiáveis. Ele vive junto com os blobs,
em `/disco/firmware/manifest.txt` (com fallback de leitura em
`/firmware/manifest.txt`, os mesmos dois caminhos de `fw_verify::verify`).

## 2. Formato (uma linha por firmware)

```
<sha256 em hex, 64 digitos minusculos>  <tamanho em bytes>  <nome do arquivo>
```

- É o formato de saída do `sha256sum`: hash, **dois espaços**, tamanho,
  **dois espaços**, nome. (O `sha256sum` clássico não tem o tamanho; aqui
  o tamanho é obrigatório porque `fw_verify` recusa arquivo maior que o
  esperado sem truncar.)
- Linhas em branco e linhas começando com `#` são ignoradas.
- O nome é só o nome base (`iwlwifi-cc-a0-50.ucode`), sem diretório:
  `fw_verify::valid_name` rejeita `/`, `..`, `\` e `:`.
- Tamanho máximo por blob: **16 MiB** (`fw_verify::MAX_BYTES`). Acima
  disso, `TOO_BIG` — o arquivo não é lido.

Exemplo (`/disco/firmware/manifest.txt`):

```
# GiraOS Elite v2.1 — firmwares fixados. Gerado em 2026-12-06.
# Formato: <sha256>  <tamanho>  <nome>
ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  3  iwlwifi-cc-a0-50.ucode
248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1  56  ibt-20-1-3.sfi
```

(Os hashes acima são os vetores NIST de exemplo — `ba7816bf…` é o
SHA-256 de "abc", `248d6a61…` é o do vetor de 56 bytes — **não são os
hashes reais** desses firmwares. Ver §3 para gerar os reais.)

## 3. Como fixar (gerar) os hashes — procedimento

No host de build, com os blobs **oficiais** (baixados do repositório do
fabricante ou extraídos do pacote do driver, com a origem registrada):

```sh
cd /caminho/dos/firmwares
sha256sum iwlwifi-cc-a0-50.ucode ibt-20-1-3.sfi rtw88/rtw8822b_fw.bin > /tmp/hashes.txt
# Adicionar o tamanho de cada arquivo (stat) no formato do manifesto:
while read -r h _ f; do
  printf '%s  %s  %s\n' "$h" "$(stat -c %s "$f")" "$f"
done < /tmp/hashes.txt > /disco/firmware/manifest.txt
```

Regras do procedimento (não pular nenhuma):

1. **Registrar a origem** de cada blob (URL do fabricante, versão do
   pacote, data) junto com o manifesto — o hash prova integridade, não
   procedência.
2. **Conferir o tamanho** no manifesto contra o arquivo real; se o
   tamanho divergir, `fw_verify` recusa (`HASH_MISMATCH` ou `TOO_BIG`).
3. **Nunca editar o manifesto à mão** para "fazer o hash bater": se o hash
   não bate, o blob está errado — baixar de novo da origem registrada.
4. O manifesto em si **não é assinado** nesta versão: quem tem acesso de
   escrita a `/disco/firmware/` pode trocar blob e manifesto juntos. Isto
   é um limite conhecido (ver §5). A proteção real é o disco ser
   só-leitura em produção / a imagem ser verificada no boot.

## 4. Como o código usa o manifesto

```cpp
fwverify::Reader reader{&meu_read, ctx};   // leitor OmniFS na v2.1
fwverify::HashFn hash_fn = &crypto::Sha256::hash;  // v2.0 (ou drvsha no harness)

// Linha do manifesto -> hash esperado + tamanho esperado:
fwverify::ManifestEntry e{};
if (fwverify::parse_manifest_line(linha, e)) {
    // e.hash[32], e.size, e.name
    fwverify::Result r = fwverify::verify(reader, hash_fn, e.name, e.hash, e.size);
    // r == fwverify::Result::OK  -> pode carregar
    // r == HASH_MISMATCH / TOO_BIG / ... -> nao carregar, mostrar na Central
}
```

Códigos de resultado (`fwverify::Result`): `OK`, `MISSING` (arquivo não
existe em nenhum dos dois caminhos), `EMPTY` (tamanho zero),
`TOO_BIG` (acima de 16 MiB ou acima do tamanho esperado),
`UNPINNED` (sem hash fixado — só com confirmação do usuário),
`HASH_MISMATCH`, `BAD_PATH` (nome inválido), `READ_ERROR`.

## 5. Limites honestos

- **O manifesto não é assinado.** Um atacante com escrita em
  `/disco/firmware/` pode trocar blob + manifesto. Assinatura do manifesto
  (ex.: Ed25519 com chave pública embutida no kernel) é trabalho futuro
  da v2.1 — está fora deste módulo.
- **Os nomes de firmware na tabela `wdb`** (`arch/wireless_db.hpp`) usam
  curingas (`iwlwifi-cc-a0-*.ucode`): o `*` é resolvido na hora de montar
  o manifesto (o nome real tem a versão no lugar do `*`). O código de
  verificação não expande curingas — o nome passado a `verify` tem que
  ser o nome exato do arquivo.
- **Hashes reais ainda não foram fixados** para nenhum firmware: este
  módulo entrega o mecanismo e o formato, não os blobs. Os blobs e seus
  hashes entram no instalador da v2.1 (§3 do procedimento acima).
