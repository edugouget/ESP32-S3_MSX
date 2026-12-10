// teclado_msx.cpp - teclado USB -> matriz do MSX (ver teclado_msx.h)
#include "teclado_msx.h"

#include <string.h>

#include "usb_keyboard.h"

namespace teclado_msx {

namespace {

// (linha << 4) | bit; 0xFF = sem tecla no MSX
#define K(l, b) (uint8_t)(((l) << 4) | (b))
constexpr uint8_t NADA = 0xFF;

uint8_t tabela[256];
bool tabelaPronta = false;

void montarTabela() {
  memset(tabela, NADA, sizeof(tabela));
  // Letras: A..Z (HID 0x04..0x1D)
  const uint8_t letras[26] = {K(2, 6), K(2, 7), K(3, 0), K(3, 1), K(3, 2), K(3, 3), K(3, 4), K(3, 5), K(3, 6),
                              K(3, 7), K(4, 0), K(4, 1), K(4, 2), K(4, 3), K(4, 4), K(4, 5), K(4, 6), K(4, 7),
                              K(5, 0), K(5, 1), K(5, 2), K(5, 3), K(5, 4), K(5, 5), K(5, 6), K(5, 7)};
  for (int i = 0; i < 26; i++) tabela[0x04 + i] = letras[i];
  // 1..9, 0 (HID 0x1E..0x27)
  for (int i = 0; i < 9; i++) tabela[0x1E + i] = (i + 1) < 8 ? K(0, i + 1) : K(1, i + 1 - 8);
  tabela[0x27] = K(0, 0);
  tabela[0x28] = K(7, 7);   // Enter -> RETURN
  tabela[0x29] = K(7, 2);   // Esc
  tabela[0x2A] = K(7, 5);   // Backspace -> BS
  tabela[0x2B] = K(7, 3);   // Tab
  tabela[0x2C] = K(8, 0);   // Espaço
  tabela[0x2D] = K(1, 2);   // -
  tabela[0x2E] = K(1, 3);   // =
  tabela[0x2F] = K(1, 5);   // [
  tabela[0x30] = K(1, 6);   // ]
  tabela[0x31] = K(1, 4);   // barra invertida
  tabela[0x32] = K(1, 4);   // # (teclados ISO)
  tabela[0x33] = K(1, 7);   // ;
  tabela[0x34] = K(2, 0);   // '
  tabela[0x35] = K(2, 1);   // `
  tabela[0x36] = K(2, 2);   // ,
  tabela[0x37] = K(2, 3);   // .
  tabela[0x38] = K(2, 4);   // /
  tabela[0x39] = K(6, 3);   // CapsLock -> CAPS
  tabela[0x3A] = K(6, 5);   // F1
  tabela[0x3B] = K(6, 6);   // F2
  tabela[0x3C] = K(6, 7);   // F3
  tabela[0x3D] = K(7, 0);   // F4
  tabela[0x3E] = K(7, 1);   // F5
  tabela[0x3F] = K(7, 6);   // F6 -> SELECT
  tabela[0x40] = K(7, 4);   // F7 -> STOP
  tabela[0x48] = K(7, 4);   // Pause -> STOP
  tabela[0x49] = K(8, 2);   // Insert
  tabela[0x4A] = K(8, 1);   // Home
  tabela[0x4B] = K(7, 6);   // Page Up -> SELECT
  tabela[0x4C] = K(8, 3);   // Delete
  tabela[0x4D] = K(7, 4);   // End -> STOP
  tabela[0x4F] = K(8, 7);   // Direita
  tabela[0x50] = K(8, 4);   // Esquerda
  tabela[0x51] = K(8, 6);   // Baixo
  tabela[0x52] = K(8, 5);   // Cima
  // Teclado numérico
  tabela[0x54] = K(9, 2);   // /
  tabela[0x55] = K(9, 0);   // *
  tabela[0x56] = K(10, 5);  // -
  tabela[0x57] = K(9, 1);   // +
  tabela[0x58] = K(7, 7);   // Enter
  tabela[0x59] = K(9, 4);   // 1
  tabela[0x5A] = K(9, 5);   // 2
  tabela[0x5B] = K(9, 6);   // 3
  tabela[0x5C] = K(9, 7);   // 4
  tabela[0x5D] = K(10, 0);  // 5
  tabela[0x5E] = K(10, 1);  // 6
  tabela[0x5F] = K(10, 2);  // 7
  tabela[0x60] = K(10, 3);  // 8
  tabela[0x61] = K(10, 4);  // 9
  tabela[0x62] = K(9, 3);   // 0
  tabela[0x63] = K(10, 7);  // .
  tabela[0x85] = K(10, 6);  // , (teclado numérico ABNT2)
  tabela[0x64] = K(2, 5);   // tecla extra dos teclados ISO/ABNT2 (\|) -> tecla "morta" do MSX
  tabela[0x87] = K(2, 4);   // /? do ABNT2 -> /
  tabelaPronta = true;
}

uint8_t apertada_[32];     // bitset das teclas HID apertadas
uint8_t soltarDepois_[32]; // soltas no mesmo quadro em que foram apertadas
uint8_t apertouAgora_[32];
bool joystick_ = false;

inline bool temBit(const uint8_t* s, uint8_t k) { return s[k >> 3] & (1 << (k & 7)); }
inline void ligar(uint8_t* s, uint8_t k) { s[k >> 3] |= (1 << (k & 7)); }
inline void desligar(uint8_t* s, uint8_t k) { s[k >> 3] &= ~(1 << (k & 7)); }

inline void apertar(Estado& e, uint8_t k) {
  if (k != NADA) e.matriz[k >> 4] &= ~(1 << (k & 7));
}

}  // namespace

void definirJoystick(bool ligado) { joystick_ = ligado; }
bool joystick() { return joystick_; }

void soltarTudo() {
  memset(apertada_, 0, sizeof(apertada_));
  memset(soltarDepois_, 0, sizeof(soltarDepois_));
  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {}
}

bool atualizar(Estado& e) {
  if (!tabelaPronta) montarTabela();
  bool menu = false;

  // Teclas que foram apertadas e soltas no quadro anterior: soltam agora
  for (int i = 0; i < 32; i++) apertada_[i] &= ~soltarDepois_[i];
  memset(soltarDepois_, 0, sizeof(soltarDepois_));
  memset(apertouAgora_, 0, sizeof(apertouAgora_));

  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {
    if (ev.keycode == 0x45) {   // F12: menu
      if (ev.pressed) menu = true;
      continue;
    }
    if (ev.pressed) {
      ligar(apertada_, ev.keycode);
      ligar(apertouAgora_, ev.keycode);
    } else if (temBit(apertouAgora_, ev.keycode)) {
      ligar(soltarDepois_, ev.keycode);   // o MSX precisa ver a tecla em ao menos 1 quadro
    } else {
      desligar(apertada_, ev.keycode);
    }
  }
  const KeyboardStatus st = UsbKeyboard::status();
  if (!st.connected) memset(apertada_, 0, sizeof(apertada_));

  memset(e.matriz, 0xFF, sizeof(e.matriz));
  e.joy[0] = e.joy[1] = 0;
  for (int k = 4; k < 256; k++) {
    if (!temBit(apertada_, k)) continue;
    if (joystick_) {
      switch (k) {
        case 0x52: e.joy[0] |= 0x01; continue;   // cima
        case 0x51: e.joy[0] |= 0x02; continue;   // baixo
        case 0x50: e.joy[0] |= 0x04; continue;   // esquerda
        case 0x4F: e.joy[0] |= 0x08; continue;   // direita
        case 0x2C: e.joy[0] |= 0x10; break;      // espaço: botão A (e espaço)
        case 0x10: e.joy[0] |= 0x20; break;      // M: botão B (e M)
        default: break;
      }
    }
    apertar(e, tabela[k]);
  }
  // Modificadores (bit0 LCtrl, 1 LShift, 2 LAlt, 3 LGui, 4 RCtrl, 5 RShift, 6 RAlt, 7 RGui)
  const uint8_t m = st.connected ? st.modifiers : 0;
  if (m & 0x22) apertar(e, K(6, 0));   // SHIFT
  if (m & 0x11) apertar(e, K(6, 1));   // CTRL
  if (m & 0x04) apertar(e, K(6, 2));   // GRAPH
  if (m & 0x40) apertar(e, K(6, 4));   // CODE
  return menu;
}

}  // namespace teclado_msx
