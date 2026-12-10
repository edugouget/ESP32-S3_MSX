#pragma once
/*
  cartao.h - Pasta /openmsx no cartão SD: tudo do emulador fica nela (nada na flash interna).

    /openmsx/bios/cbios/   C-BIOS (gravado pelo firmware se faltar)
    /openmsx/bios/         BIOS originais (msx2.rom, msx2ext.rom, disk.rom...) - opcional
    /openmsx/roms/         cartuchos (.rom .mx1 .mx2)
    /openmsx/discos/       imagens de disquete (.dsk)
    /openmsx/emulador.cfg  preferências (máquina, cartuchos, discos, tela, joystick)
    /openmsx/toque.cal     calibração do touch
    /openmsx/LEIA-ME.txt   explicação das pastas

  O resto do cartão não é tocado: o cartão nunca é formatado e nenhum arquivo fora de
  /openmsx é criado, alterado ou apagado. Dentro de /openmsx, arquivos que já existem
  também são mantidos (só o que falta é criado).
*/
#include <Arduino.h>

namespace cartao {

// Cria as pastas e grava os arquivos que faltam. Chamar depois de montar o SD.
// Devolve false se o cartão não está montado ou não aceitou gravação.
bool preparar();

// ---- Preferências em /openmsx/emulador.cfg (linhas "chave=valor")
void carregarAjustes();
String ajuste(const char* chave, const char* padrao = "");
int ajusteInt(const char* chave, int padrao);
void definirAjuste(const char* chave, const String& valor);
bool salvarAjustes();                 // só grava se algo mudou

// ---- Calibração do touch em /openmsx/toque.cal
bool lerCalibracao(uint16_t cal[5]);
bool gravarCalibracao(const uint16_t cal[5]);

}  // namespace cartao
