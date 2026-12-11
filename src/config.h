#pragma once
/*
  config.h - Pins and constants of the MSX emulator for the ESP32-S3 (N16R8).

  Same hardware as the ESP32-S3_Writerdeck_LCD. Avoided on purpose:
    GPIO 0, 3, 45, 46  -> strapping pins
    GPIO 19, 20        -> native USB (D-/D+), used by the keyboard (host)
    GPIO 26..32        -> SPI flash
    GPIO 33..37        -> octal PSRAM
    GPIO 43, 44        -> UART0 (debug Serial)
*/
#include <Arduino.h>

// ---------------- LCD + touch ----------------
// LCD and touch pins are in platformio.ini (TFT_eSPI build_flags):
//   MISO 13, MOSI 11, SCLK 12, LCD_CS 10, DC 9, RST 8, TOUCH_CS 14
constexpr int LCD_WIDTH  = 480;
constexpr int LCD_HEIGHT = 320;
constexpr uint16_t TOUCH_Z_THRESHOLD = 250;   // minimum pressure to count as a touch

// ---------------- microSD card ----------------
// On the SAME SPI bus as the LCD and the touch, with its own CS. 4 MHz: on the SPI shared with
// the LCD the card refuses writes at 10 MHz (see Writerdeck). Do not raise it without testing writes.
constexpr uint8_t  PIN_SD_CS    = 6;
constexpr uint32_t SD_FREQUENCY = 4000000;

// ---------------- Sound (optional) ----------------
// I2S output to a DAC/amplifier such as the MAX98357A or PCM5102. -1 = no sound (the PSG and
// the SCC are still emulated, there is just no output). Suggested free pins: BCLK 4, LRCK 5, DOUT 7.
constexpr int PIN_I2S_BCLK = -1;
constexpr int PIN_I2S_LRCK = -1;
constexpr int PIN_I2S_DOUT = -1;
constexpr uint32_t AUDIO_RATE = 22050;     // samples per second

// ---------------- Folders on the SD card ----------------
// Everything the emulator uses lives in /openmsx on the card (see storage.h). The internal flash
// keeps no files or settings, and the rest of the card is never changed.
constexpr const char* DIR_ROOT = "/openmsx";
constexpr const char* DIR_BIOS = "/openmsx/bios";
constexpr const char* DIR_ROMS = "/openmsx/roms";
constexpr const char* DIR_HDS  = "/openmsx/hds";   // hard disk images (IDE interface)
constexpr const char* DIR_CMOS = "/openmsx/cmos";  // RTC memory (BIOS settings) of each MSX2/2+ machine
// The disk and machine folders: storage::disksDir() and storage::machinesDir() return these, or
// the old Portuguese folders ("discos", "maquinas") when the card already has them.
constexpr const char* DIR_DISKS        = "/openmsx/disks";
constexpr const char* DIR_DISKS_OLD    = "/openmsx/discos";
constexpr const char* DIR_MACHINES     = "/openmsx/machines";   // machine descriptions (.txt)
constexpr const char* DIR_MACHINES_OLD = "/openmsx/maquinas";
