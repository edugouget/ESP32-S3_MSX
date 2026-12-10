#!/usr/bin/env python3
"""Gera src/cbios_embutido.h com as ROMs do C-BIOS usadas pelo emulador.

O firmware grava estes arquivos em /openmsx/bios/cbios no cartão SD na primeira vez
(só os que faltarem). Uso: python3 tools/gerar_cbios_embutido.py
"""
import os

AQUI = os.path.dirname(os.path.abspath(__file__))
PASTA = os.path.join(AQUI, "..", "sd_exemplo", "openmsx", "bios", "cbios")
SAIDA = os.path.join(AQUI, "..", "src", "cbios_embutido.h")
ARQUIVOS = [
    "cbios_main_msx1.rom", "cbios_logo_msx1.rom",
    "cbios_main_msx2.rom", "cbios_logo_msx2.rom",
    "cbios_main_msx2+.rom", "cbios_logo_msx2+.rom",
    "cbios_sub.rom", "cbios_disk.rom",
    "LEIA-ME_cbios_licenca.txt",
]

with open(SAIDA, "w") as s:
    s.write("#pragma once\n// GERADO por tools/gerar_cbios_embutido.py - não editar.\n")
    s.write("// C-BIOS 0.33 (https://cbios.github.io), licença BSD: ver LEIA-ME_cbios_licenca.txt\n")
    s.write("#include <stddef.h>\n#include <stdint.h>\n\nnamespace cbios {\n\n")
    nomes = []
    for i, nome in enumerate(ARQUIVOS):
        dados = open(os.path.join(PASTA, nome), "rb").read()
        s.write(f"alignas(4) static const uint8_t ARQ{i}[{len(dados)}] = {{\n")
        for k in range(0, len(dados), 24):
            s.write("  " + ",".join(str(b) for b in dados[k:k + 24]) + ",\n")
        s.write("};\n\n")
        nomes.append((nome, i, len(dados)))
    s.write("struct Arquivo {\n  const char* nome;\n  const uint8_t* dados;\n  size_t tam;\n};\n\n")
    s.write("static const Arquivo ARQUIVOS[] = {\n")
    for nome, i, t in nomes:
        s.write(f'  {{"{nome}", ARQ{i}, {t}}},\n')
    s.write("};\n\n}  // namespace cbios\n")
print("gerado", SAIDA)
