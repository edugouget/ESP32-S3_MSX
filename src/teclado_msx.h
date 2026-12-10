#pragma once
/*
  teclado_msx.h - Teclado USB (HID) -> matriz de teclado do MSX (11 linhas x 8 colunas).

  Mapeamento por POSIÇÃO (layout internacional do MSX, igual ao openMSX "positional"):
    Teclas de letras/números/símbolos  -> mesma posição no MSX
    Shift / Ctrl / CapsLock            -> SHIFT / CTRL / CAPS
    Alt esquerdo                       -> GRAPH          Alt direito (AltGr) -> CODE
    F1..F5                             -> F1..F5         F6 -> SELECT        F7 -> STOP
    Home / Insert / Delete / Backspace -> HOME / INS / DEL / BS
    End / Pause                        -> STOP           Page Up -> SELECT
    Setas / teclado numérico           -> setas / teclado numérico do MSX
    F12                                -> abre o menu do emulador
*/
#include <stdint.h>

namespace msx { class MSXMotherBoard; }

namespace teclado_msx {

struct Estado {
  uint8_t matriz[11];   // bit 0 = apertada
  uint8_t joy[2];       // bit 1 = apertado
};

// Lê os eventos do teclado USB e monta a matriz. Devolve true se F12 (menu) foi apertado.
bool atualizar(Estado& e);
void soltarTudo();

// Setas + Espaço/M viram o joystick 1 (as setas deixam de ser teclas)
void definirJoystick(bool ligado);
bool joystick();

}  // namespace teclado_msx
