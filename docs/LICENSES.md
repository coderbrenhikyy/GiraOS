# Auditoria de Licenças — GiraOS Elite v2.4 (T-34)

| Componente / Diretório | Origem | Licença | Observações |
| :--- | :--- | :--- | :--- |
| `boot/`, `arch/`, `kernel/`, `net/`, `ui/`, `include/` | Código próprio freestanding C++20 | Proprietária / Projeto GiraOS Elite | Zero dependência de libc/STL nos binários bare-metal |
| `docs/licencas/` | Fontes tipográficas embutidas (geradas por `tools/gen_fonts.py`) | Ver arquivos individuais em `docs/licencas/` | Verificar licença OFL/Apache2 antes de redistribuição comercial |
| `tools/` | Scripts auxiliares Python 3 (`gira_sign.py`, `design_lint.py`, `qemu_verify_v22.py`, etc.) | Projeto GiraOS Elite | Biblioteca padrão Python 3 apenas (zero pacotes PyPI externos) |
| `tests/` | Suítes de testes C++20/Python + fuzzers | Projeto GiraOS Elite | Sem binários proprietários de terceiros |
