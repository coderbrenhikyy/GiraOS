# Política de Segurança — GiraOS Elite v4.1 (T-34)

## Versões Suportadas
| Versão | Status |
| :--- | :--- |
| **v4.1** | Suportada (endurecimento de segurança Fase 1 + Fase 2) |
| ≤ v2.3 | Sem suporte (contém KHeap sem sincronização, HMAC mascarado como Ed25519 e escrita UEFI sem deny-list) |

## Modelo de Ameaças e Limites Honestos na v4.1
- **Privilégio atual:** o kernel bare-metal executa em Ring 0 (x86_64) / EL1 (ARM64). O isolamento Ring 3 / EL0 em hardware está planejado em `docs/PLANO-RING3-EL0.md` (T-30); `experimental/ring3_el0.hpp` é modelo em RAM.
- **Criptografia verificada:**
  - Assinatura de firmware/pacotes: **ECDSA P-256 + SHA-256** (`kernel/crypto/ecc.hpp`, chave privada exclusiva no host `tools/gira_sign.py`).
  - Dados em repouso: **ChaCha20-Poly1305** (`kernel/data_at_rest.hpp`) + **SHA-256** / raiz Merkle *(biblioteca pronta / validada em testes de host; integracao ao boot planejada)*.
  - Revogacao X.509 (`GIRA-36`, **MECANISMO PRONTO + PIPELINE ASSINADO, SEM DADOS EM PRODUCAO AINDA**): `net::x509::RevocationDenylist` (formato GDL1 assinado ECDSA P-256 com anti-rollback, expiracao, politica `FAIL_OPEN_WARN`/`FAIL_CLOSED_STRICT` e checagem de folha/intermediario/raiz); requer arquivo GDL1 assinado na particao de sistema para surtir efeito real.
  - Persistencia WAL (`R2-W1`): gravacao ping-pong atomica em banco inativo com `CHECKPOINT_END` + CRC agregado de banco.
  - Entropia: política estrita em `kernel/crypto/random.hpp` com testes SP 800-90B (RCT + APT) e driver `arch/virtio_rng.hpp`. Chaves de longa duração recusam entropia `WEAK`.
- **Superfície DMA:** sem IOMMU default-deny (VT-d/AMD-Vi/SMMU); `arch/iommu.hpp` implementa desabilitação de Bus-Master PCI *(biblioteca pronta / validada em testes de host; integração ao boot PCI planejada)*.
- **Compilação endurecida:** `-fstack-protector-strong`, `-fcf-protection=full` (x86_64), `-mbranch-protection=standard` (ARM64).

## Divulgação Responsável de Vulnerabilidades
1. Não abra issues públicas com exploits ativos.
2. Envie descrição, passos de reprodução (PoC com ASan/UBSan/TSan ou log serial QEMU) e impacto estimado aos mantenedores do projeto.
3. Prazo alvo de triagem: 7 dias úteis; correção crítica (P0): 14 dias.
