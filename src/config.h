#pragma once
/*
  config.h - Pinos e constantes do Emulador MSX para ESP32-S3 (N16R8).

  Mesmo hardware do ESP32-S3_Writerdeck_LCD. Evitados de propósito:
    GPIO 0, 3, 45, 46  -> strapping
    GPIO 19, 20        -> USB nativo (D-/D+), usado pelo teclado (host)
    GPIO 26..32        -> flash SPI
    GPIO 33..37        -> PSRAM octal
    GPIO 43, 44        -> UART0 (Serial de depuração)
*/
#include <Arduino.h>

// ---------------- LCD + touch ----------------
// Pinos do LCD e do touch no platformio.ini (build_flags do TFT_eSPI):
//   MISO 13, MOSI 11, SCLK 12, LCD_CS 10, DC 9, RST 8, TOUCH_CS 14
constexpr int LCD_LARGURA = 480;
constexpr int LCD_ALTURA  = 320;
constexpr uint16_t TOQUE_LIMIAR_Z = 250;   // pressão mínima para contar um toque

// ---------------- Cartão microSD ----------------
// No MESMO SPI do LCD e do touch, só com o CS próprio. 4 MHz: no SPI dividido com o LCD o
// cartão recusa gravações a 10 MHz (ver Writerdeck). Não suba sem testar gravação.
constexpr uint8_t  PIN_SD_CS     = 6;
constexpr uint32_t SD_FREQUENCIA = 4000000;

// ---------------- Som (opcional) ----------------
// Saída I2S para um DAC/amplificador tipo MAX98357A ou PCM5102. -1 = sem som (o PSG e o
// SCC continuam emulados, só não há saída). Pinos livres sugeridos: BCLK 4, LRCK 5, DOUT 7.
constexpr int PIN_I2S_BCLK = -1;
constexpr int PIN_I2S_LRCK = -1;
constexpr int PIN_I2S_DOUT = -1;
constexpr uint32_t AUDIO_TAXA = 22050;     // amostras por segundo

// ---------------- Pastas no cartão SD ----------------
// Tudo do emulador fica em /openmsx no cartão (ver cartao.h). A flash interna não guarda
// arquivos nem preferências; o resto do cartão não é alterado.
constexpr const char* PASTA_BIOS   = "/openmsx/bios";
constexpr const char* PASTA_ROMS   = "/openmsx/roms";
constexpr const char* PASTA_DISCOS = "/openmsx/discos";

// ---------------- Emulação ----------------
constexpr uint32_t RAM_MAPPER_KB = 256;    // RAM do MSX2 (memory mapper) na PSRAM
