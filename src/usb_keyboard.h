#pragma once
#include <Arduino.h>

#include "HIDReportParser.h"   // MouseInput

// Driver mínimo de USB Host para teclado HID (protocolo boot) no ESP32-S3.
// Roda em duas tasks no core 0 e entrega eventos por fila.

struct KeyEvent {
  uint8_t keycode;    // HID usage (0x04 = 'a' ...)
  uint8_t modifiers;  // bitmask: bit0 LCtrl, 1 LShift, 2 LAlt, 3 LGui, 4..7 lado direito
  bool pressed;       // true = pressionou, false = soltou
  char ascii;         // caractere imprimível (layout US) ou 0
};

struct KeyboardStatus {
  bool connected;
  uint16_t vid;
  uint16_t pid;
  uint8_t modifiers;
  uint8_t keys[6];
  bool capsLock;
  bool numLock;
  bool scrollLock;
  uint32_t reports;  // relatórios HID recebidos
  uint32_t errors;   // erros de transferência
};

// Um dispositivo USB com ao menos uma interface HID aberta (para mostrar na tela)
struct DispositivoUsb {
  uint8_t addr;
  uint16_t vid, pid;
  char nome[32];      // "product" do USB (ou fabricante, ou "VID:PID")
  bool teclado, mouse, midia;
};

namespace UsbKeyboard {
// Instala o USB Host e inicia as tasks. Chamar uma vez no setup().
bool begin();

// Retira um evento da fila (não bloqueia). Retorna false se vazia.
bool poll(KeyEvent &ev);

// Cópia do estado atual (thread-safe).
KeyboardStatus status();

// true se há uma interface HID que NÃO é teclado boot (mouse, etc.) e nenhum teclado.
// (Dispositivos não-HID não geram aviso: a biblioteca HID só informa interfaces HID.)
bool outroDispositivo();

// Imprime contadores e estado do USB na Serial (categoria SYS).
void printStats();

// Modo ponte (app USB HID -> BLE). Com callbacks ligados, os relatórios vão para eles
// e o teclado NÃO gera teclas locais (nem muda Caps/Num: quem manda é o PC, por
// definirLeds). Os callbacks rodam na task do driver USB (núcleo 0): sejam rápidos.
// Passe nullptr nos três para voltar ao normal.
using CbTeclado = void (*)(const uint8_t *relatorio8);   // boot: [mods][0][6 teclas]
using CbMouse = void (*)(const MouseInput &m);
using CbMidia = void (*)(const uint16_t *usos, size_t n);
void modoPonte(CbTeclado teclado, CbMouse mouse, CbMidia midia);

// LEDs vindos do PC pela ponte (bit0 Num, bit1 Caps, bit2 Scroll): atualiza o estado
// e acende os LEDs do teclado físico.
void definirLeds(uint8_t leds);

// Copia a lista de dispositivos USB conectados. Devolve quantos.
int dispositivos(DispositivoUsb *out, int max);

// Nome curto de teclas especiais (Enter, F1, Seta...) ou nullptr.
const char *keyName(uint8_t keycode);
}  // namespace UsbKeyboard
