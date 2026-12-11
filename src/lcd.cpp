#include "lcd.h"

#include <TFT_eSPI.h>

#include "config.h"
#include "debug.h"
#include "lang.h"
#include "storage.h"

namespace {
TFT_eSPI tft;
SemaphoreHandle_t lcdMutex = nullptr;
bool touchedAtBoot = false;
bool touching = false;
int lastX = 0, lastY = 0;

}  // namespace

LcdLock::LcdLock() { if (lcdMutex) xSemaphoreTakeRecursive(lcdMutex, portMAX_DELAY); }
LcdLock::~LcdLock() { if (lcdMutex) xSemaphoreGiveRecursive(lcdMutex); }

TFT_eSPI& lcdTft() { return tft; }
SPIClass& lcdSpi() { return TFT_eSPI::getSPIinstance(); }

void lcdCalibrateTouch() {
  LcdLock lock;
  uint16_t cal[5];
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(TR("Touch calibration", "Calibracao do touch"), LCD_WIDTH / 2, 120, 4);
  tft.drawString(TR("Touch the corners shown by the arrows", "Toque nos cantos indicados pelas setas"), LCD_WIDTH / 2,
                 160, 2);
  tft.setTextDatum(TL_DATUM);
  tft.calibrateTouch(cal, TFT_MAGENTA, TFT_BLACK, 15);
  tft.setTouch(cal);
  const bool saved = storage::writeCalibration(cal);
  DBG(DBG_UI, "Touch calibrated: %u %u %u %u %u (%s)", cal[0], cal[1], cal[2], cal[3], cal[4],
      saved ? "saved in /openmsx/touch.cal" : "no SD card: kept only until power-off");
  while (tft.getTouchRawZ() > TOUCH_Z_THRESHOLD / 2) delay(10);
  delay(200);
  tft.fillScreen(TFT_BLACK);
}

void lcdBegin() {
  lcdMutex = xSemaphoreCreateRecursiveMutex();
  // SD card CS high before using the SPI: the card must not answer to the LCD
  pinMode(PIN_SD_CS, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);

  tft.init();
  tft.setRotation(3);          // landscape 480x320 (same as the Writerdeck)
  tft.setSwapBytes(false);     // pixels already arrive with swapped bytes
  tft.fillScreen(TFT_BLACK);
  DBG(DBG_UI, "LCD %dx%d (ILI9486), XPT2046 touch", tft.width(), tft.height());
  touchedAtBoot = tft.getTouchRawZ() > TOUCH_Z_THRESHOLD;   // touched at power-on: calibrate again
}

void lcdSetupTouch() {
  LcdLock lock;
  uint16_t cal[5];
  const bool hasCal = storage::readCalibration(cal);
  if (hasCal) tft.setTouch(cal);
  if (!hasCal || touchedAtBoot) {
    if (touchedAtBoot) {
      tft.setTextDatum(MC_DATUM);
      tft.setTextColor(TFT_WHITE, TFT_BLACK);
      tft.drawString(TR("Release the screen to calibrate the touch", "Solte a tela para calibrar o touch"),
                     LCD_WIDTH / 2, LCD_HEIGHT / 2, 4);
      tft.setTextDatum(TL_DATUM);
      const unsigned long t0 = millis();
      while (tft.getTouchRawZ() > TOUCH_Z_THRESHOLD / 2 && millis() - t0 < 15000) delay(10);
      delay(300);
    }
    lcdCalibrateTouch();
  }
}

void lcdPush(int x, int y, int w, int h, const uint16_t* pixels, int stride) {
  if (w <= 0 || h <= 0) return;
  LcdLock lock;
  if (stride == w) {
    tft.pushImage(x, y, w, h, const_cast<uint16_t*>(pixels));
    return;
  }
  for (int r = 0; r < h; r++) tft.pushImage(x, y + r, w, 1, const_cast<uint16_t*>(pixels + (size_t)r * stride));
}

void lcdFill(int x, int y, int w, int h, uint16_t color565) {
  LcdLock lock;
  tft.fillRect(x, y, w, h, color565);
}

bool lcdTouch(int& x, int& y) {
  LcdLock lock;
  const uint16_t threshold = touching ? TOUCH_Z_THRESHOLD / 2 : TOUCH_Z_THRESHOLD;
  if (tft.getTouchRawZ() <= threshold) {
    touching = false;
    return false;
  }
  uint16_t tx, ty;
  if (tft.getTouch(&tx, &ty, threshold)) {
    lastX = tx;
    lastY = ty;
    touching = true;
  }   // unstable reading (noise): keep the previous one
  x = lastX;
  y = lastY;
  return touching;
}
