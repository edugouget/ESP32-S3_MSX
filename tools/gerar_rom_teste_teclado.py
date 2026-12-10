#!/usr/bin/env python3
"""Gera o cartucho de teste de teclado (ROM própria, sem direitos de terceiros).

Mostra na tela (SCREEN 0, 40 colunas) cada tecla digitada, usando só as rotinas da
BIOS (INITXT, CHGET, CHPUT); roda no C-BIOS, que não tem BASIC.

Saídas:
  sd_exemplo/openmsx/roms/teste_teclado.rom  (16 KB)
  src/rom_teste_teclado.h                    (só o código; o firmware completa os 16 KB
                                              e grava em /openmsx/roms se faltar)
Uso: python3 tools/gerar_rom_teste_teclado.py
"""
import os

AQUI = os.path.dirname(os.path.abspath(__file__))
ROM = os.path.join(AQUI, "..", "sd_exemplo", "openmsx", "roms", "teste_teclado.rom")
CAB = os.path.join(AQUI, "..", "src", "rom_teste_teclado.h")

INITXT, CHGET, CHPUT, LINL40 = 0x006C, 0x009F, 0x00A2, 0xF3AE
BASE, INICIO = 0x4000, 0x4010

cod, rot, pend = bytearray(), {}, []
def emite(*b): cod.extend(b)
def call(a): emite(0xCD, a & 0xFF, a >> 8)
def rotulo(n): rot[n] = INICIO + len(cod)
def jr(op, n): emite(op, 0); pend.append((len(cod) - 1, n))
def ld_hl(n): emite(0x21, 0, 0); pend.append((len(cod) - 2, n, "abs"))

emite(0x3E, 40); emite(0x32, LINL40 & 0xFF, LINL40 >> 8)   # ld a,40 / ld (LINL40),a
call(INITXT)                                              # SCREEN 0
emite(0xFB)                                               # ei
ld_hl("msg")
rotulo("l1"); emite(0x7E, 0xB7); jr(0x28, "eco")          # ld a,(hl) / or a / jr z,eco
call(CHPUT); emite(0x23); jr(0x18, "l1")                  # call CHPUT / inc hl / jr l1
rotulo("eco"); call(CHGET)                                # espera tecla
emite(0xFE, 13); jr(0x20, "p")                            # cp 13 / jr nz,p
call(CHPUT); emite(0x3E, 10)                              # Enter: CR + LF
rotulo("p"); call(CHPUT); jr(0x18, "eco")
rotulo("msg")
cod.extend(b"Teste de teclado - Emulador MSX\r\n"
           b"Digite algo (F12 abre o menu):\r\n\r\n\0")

for p in pend:
    alvo = rot[p[1]]
    if len(p) == 3:
        cod[p[0]], cod[p[0] + 1] = alvo & 0xFF, alvo >> 8
    else:
        d = alvo - (INICIO + p[0] + 1)
        assert -128 <= d < 128
        cod[p[0]] = d & 0xFF

img = bytearray(16384)
img[0:4] = b"AB" + bytes([INICIO & 0xFF, INICIO >> 8])
img[INICIO - BASE:INICIO - BASE + len(cod)] = cod
os.makedirs(os.path.dirname(ROM), exist_ok=True)
open(ROM, "wb").write(img)

usado = (INICIO - BASE) + len(cod)
with open(CAB, "w") as s:
    s.write("#pragma once\n// GERADO por tools/gerar_rom_teste_teclado.py - não editar.\n")
    s.write("// Cartucho de teste de teclado (código próprio). Os primeiros bytes da ROM de 16 KB;\n")
    s.write("// o resto é zero.\n#include <stddef.h>\n#include <stdint.h>\n\n")
    s.write("namespace rom_teste {\nstatic constexpr const char* NOME = \"teste_teclado.rom\";\n")
    s.write("static constexpr size_t TAM_ROM = 16384;\n")
    s.write(f"static const uint8_t INICIO[{usado}] = {{\n")
    for k in range(0, usado, 16):
        s.write("  " + ",".join(f"0x{b:02X}" for b in img[k:min(k + 16, usado)]) + ",\n")
    s.write("};\n}  // namespace rom_teste\n")
print("ROM:", ROM, "| codigo", len(cod), "bytes")
