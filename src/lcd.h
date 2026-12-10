#pragma once
/*
  lcd.h - LCD 3.5" ILI9486 (480x320) + touch XPT2046, pelo TFT_eSPI.
  Adaptado do hardware.cpp do ESP32-S3_Writerdeck_LCD.

  O LCD, o touch e o cartão SD dividem o mesmo SPI: TODO acesso a eles passa pela TravaLcd
  (mutex recursivo), em qualquer tarefa.
*/
#include <Arduino.h>

class TFT_eSPI;
class SPIClass;

struct TravaLcd {
  TravaLcd();
  ~TravaLcd();
};

void lcdIniciar();                 // LCD em paisagem (sem o touch)
// Calibração do touch (arquivo /openmsx/toque.cal no SD). Chamar depois de preparar o SD.
// Tela tocada ao ligar = recalibrar.
void lcdPrepararToque();
TFT_eSPI& lcdTft();
SPIClass& spiLcd();                // SPI do LCD (já iniciado), dividido com touch e SD

// Envia um retângulo de pixels (RGB565 com os bytes trocados). stride = pixels por linha.
void lcdEnviar(int x, int y, int w, int h, const uint16_t* pixels, int stride);
void lcdPreencher(int x, int y, int w, int h, uint16_t cor565);

// Lê o touch: true se a tela está sendo tocada (x, y em coordenadas do LCD)
bool lcdToque(int& x, int& y);
void lcdCalibrarToque();
