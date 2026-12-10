#include "lcd.h"

#include <TFT_eSPI.h>

#include "cartao.h"
#include "config.h"
#include "debug.h"

namespace {
TFT_eSPI tft;
SemaphoreHandle_t mutexLcd = nullptr;
bool toqueBoot = false;
bool tocando = false;
int ultimoX = 0, ultimoY = 0;

}  // namespace

TravaLcd::TravaLcd() { if (mutexLcd) xSemaphoreTakeRecursive(mutexLcd, portMAX_DELAY); }
TravaLcd::~TravaLcd() { if (mutexLcd) xSemaphoreGiveRecursive(mutexLcd); }

TFT_eSPI& lcdTft() { return tft; }
SPIClass& spiLcd() { return TFT_eSPI::getSPIinstance(); }

void lcdCalibrarToque() {
  TravaLcd trava;
  uint16_t cal[5];
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Calibracao do touch", LCD_LARGURA / 2, 120, 4);
  tft.drawString("Toque nos cantos indicados pelas setas", LCD_LARGURA / 2, 160, 2);
  tft.setTextDatum(TL_DATUM);
  tft.calibrateTouch(cal, TFT_MAGENTA, TFT_BLACK, 15);
  tft.setTouch(cal);
  const bool salvo = cartao::gravarCalibracao(cal);
  DBG(DBG_UI, "Touch calibrado: %u %u %u %u %u (%s)", cal[0], cal[1], cal[2], cal[3], cal[4],
      salvo ? "salvo em /openmsx/toque.cal" : "sem cartao: vale so ate desligar");
  while (tft.getTouchRawZ() > TOQUE_LIMIAR_Z / 2) delay(10);
  delay(200);
  tft.fillScreen(TFT_BLACK);
}

void lcdIniciar() {
  mutexLcd = xSemaphoreCreateRecursiveMutex();
  // CS do cartão SD em nível alto antes de usar o SPI: o cartão não pode responder ao LCD
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);

  tft.init();
  tft.setRotation(3);          // paisagem 480x320 (igual ao Writerdeck)
  tft.setSwapBytes(false);     // os pixels já chegam com os bytes trocados
  tft.fillScreen(TFT_BLACK);
  DBG(DBG_UI, "LCD %dx%d (ILI9486), touch XPT2046", tft.width(), tft.height());
  toqueBoot = tft.getTouchRawZ() > TOQUE_LIMIAR_Z;   // tocada ao ligar: recalibrar
}

void lcdPrepararToque() {
  TravaLcd trava;
  uint16_t cal[5];
  const bool temCal = cartao::lerCalibracao(cal);
  if (temCal) tft.setTouch(cal);
  if (!temCal || toqueBoot) {
    if (toqueBoot) {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_WHITE, TFT_BLACK);
      tft.drawString("Solte a tela para calibrar o touch", LCD_LARGURA / 2, LCD_ALTURA / 2, 4);
      tft.setTextDatum(TL_DATUM);
      const unsigned long t0 = millis();
      while (tft.getTouchRawZ() > TOQUE_LIMIAR_Z / 2 && millis() - t0 < 15000) delay(10);
      delay(300);
    }
    lcdCalibrarToque();
  }
}

void lcdEnviar(int x, int y, int w, int h, const uint16_t* pixels, int stride) {
  if (w <= 0 || h <= 0) return;
  TravaLcd trava;
  if (stride == w) {
    tft.pushImage(x, y, w, h, const_cast<uint16_t*>(pixels));
    return;
  }
  for (int r = 0; r < h; r++) tft.pushImage(x, y + r, w, 1, const_cast<uint16_t*>(pixels + (size_t)r * stride));
}

void lcdPreencher(int x, int y, int w, int h, uint16_t cor565) {
  TravaLcd trava;
  tft.fillRect(x, y, w, h, cor565);
}

bool lcdToque(int& x, int& y) {
  TravaLcd trava;
  const uint16_t limiar = tocando ? TOQUE_LIMIAR_Z / 2 : TOQUE_LIMIAR_Z;
  if (tft.getTouchRawZ() <= limiar) {
    tocando = false;
    return false;
  }
  uint16_t tx, ty;
  if (tft.getTouch(&tx, &ty, limiar)) {
    ultimoX = tx;
    ultimoY = ty;
    tocando = true;
  }   // leitura instável (ruído): mantém a anterior
  x = ultimoX;
  y = ultimoY;
  return tocando;
}
