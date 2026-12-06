#!/bin/sh
# script de build do sh_tools
NOME=sh_tools
DESTINO=/tmp/saida_sh
echo "construindo $NOME"
mkdir $DESTINO
echo "artefato de $NOME" > $DESTINO/artefato.txt
cat $DESTINO/artefato.txt
ls $DESTINO
echo "pronto"

