/*
  Emulador MSX para ESP32-S3 (N16R8)

  - CPU Z80, VDP TMS9918/V9938/V9958, PSG, SCC, PPI, RTC, memory mapper, mappers de
    cartucho e interface de disco WD2793, com a arquitetura do openMSX
    (https://github.com/openmsx/openmsx) simplificada para o microcontrolador.
  - LCD 3.5" ILI9486 480x320 + touch XPT2046, teclado USB na porta host e cartão microSD:
    mesmo hardware e módulos do ESP32-S3_Writerdeck_LCD.

  Núcleo 1: emulação (loop do Arduino). Núcleo 0: envio ao LCD e USB host.
*/
#include <Arduino.h>

#include "Display.h"
#include "audio.h"
#include "cartao.h"
#include "config.h"
#include "debug.h"
#include "disco_sd.h"
#include "emulador.h"
#include "lcd.h"
#include "menu.h"
#include "usb_keyboard.h"

SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() {
  Serial.begin(115200);
  debugBegin();
  delay(200);
  DBG(DBG_SYS, "Emulador MSX ESP32-S3 - PSRAM %u bytes livres", (unsigned)ESP.getFreePsram());

  lcdIniciar();
  if (!UsbKeyboard::begin()) DBG(DBG_SYS, "USB host nao iniciou");
  if (!discosd::montar(PIN_SD_CS, spiLcd(), SD_FREQUENCIA)) {
    DBG(DBG_SYS, "Cartao SD: %s", discosd::erro());
  } else {
    DBG(DBG_SYS, "Cartao SD %s montado", discosd::formato());
    // Cria /openmsx e grava o que faltar (C-BIOS, LEIA-ME). O resto do cartão não é tocado.
    menu::mensagem("Preparando o cartao SD", "Conferindo a pasta /openmsx...", false);
    if (!cartao::preparar()) {
      menu::mensagem("Cartao SD", "Nao foi possivel criar /openmsx no cartao (protegido contra gravacao?).", false);
      delay(4000);
    }
  }
  lcdPrepararToque();

  audio::iniciar();
  if (!display::iniciar()) {
    menu::mensagem("Erro", "Sem memoria para os quadros de video (PSRAM ligada?)", true);
  }
  emulador::iniciar();
}

void loop() { emulador::passo(); }
