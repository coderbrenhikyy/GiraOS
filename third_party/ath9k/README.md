# third_party/ath9k

Tabelas de inicialização do AR9565 (QCA9565), copiadas **sem alteração** do driver ath9k do Linux
(`drivers/net/wireless/ath/ath9k/`), licença ISC (aviso no topo de cada arquivo). Os valores de calibração
de rádio são dados da Qualcomm Atheros que não são publicados de outra forma; o resto do driver do GiraOS
é autoral. `tools/gen_ar9565_initvals.py` gera `arch/qca9565/ar9565_initvals.hpp` a partir daqui
(`make ar9565-initvals-check` confere que o header está em dia).
