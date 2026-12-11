/*
  MSX emulator for the ESP32-S3 (N16R8)

  - Z80 CPU, TMS9918/V9938/V9958 VDP, PSG, SCC, PPI, RTC, memory mapper, cartridge mappers,
    WD2793 and TC8566AF disk interfaces and the Sunrise IDE interface, following the
    architecture of openMSX (https://github.com/openmsx/openmsx), simplified for the
    microcontroller.
  - 3.5" ILI9486 480x320 LCD + XPT2046 touch, USB keyboard on the host port and a microSD card:
    same hardware and modules as the ESP32-S3_Writerdeck_LCD.

  Core 1: emulation (Arduino loop). Core 0: LCD output and USB host.
*/
#include <Arduino.h>

#include "Display.h"
#include "audio.h"
#include "config.h"
#include "debug.h"
#include "emulator.h"
#include "lang.h"
#include "lcd.h"
#include "menu.h"
#include "sd_card.h"
#include "storage.h"
#include "usb_keyboard.h"

SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() {
  Serial.begin(115200);
  debugBegin();
  delay(200);
  DBG(DBG_SYS, "MSX emulator ESP32-S3 - %u bytes of free PSRAM", (unsigned)ESP.getFreePsram());

  lcdBegin();
  if (!UsbKeyboard::begin()) DBG(DBG_SYS, "USB host did not start");
  if (!sdcard::mount(PIN_SD_CS, lcdSpi(), SD_FREQUENCY)) {
    DBG(DBG_SYS, "SD card: %s", sdcard::error());
  } else {
    DBG(DBG_SYS, "SD card %s mounted", sdcard::fsType());
    // The language comes from emulator.cfg, read before the first message
    storage::loadSettings();
    lang::set(lang::fromCode(storage::setting("language", "en").c_str()));
    // Creates /openmsx and writes what is missing (C-BIOS, README). The rest of the card is not touched.
    menu::message(TR("Preparing the SD card", "Preparando o cartao SD"),
                  TR("Checking the /openmsx folder...", "Conferindo a pasta /openmsx..."), false);
    if (!storage::prepare()) {
      menu::message(TR("SD card", "Cartao SD"),
                    TR("Could not create /openmsx on the card (write protected?).",
                       "Nao foi possivel criar /openmsx no cartao (protegido contra gravacao?)."),
                    false);
      delay(4000);
    }
  }
  lcdSetupTouch();

  audio::begin();
  if (!display::begin()) {
    menu::message(TR("Error", "Erro"),
                  TR("Not enough memory for the video frames (is the PSRAM enabled?)",
                     "Sem memoria para os quadros de video (PSRAM ligada?)"),
                  true);
  }
  emulator::begin();
}

void loop() { emulator::step(); }
