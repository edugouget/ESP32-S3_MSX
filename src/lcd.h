#pragma once
/*
  lcd.h - 3.5" ILI9486 LCD (480x320) + XPT2046 touch, through TFT_eSPI.
  Adapted from hardware.cpp of the ESP32-S3_Writerdeck_LCD.

  The LCD, the touch and the SD card share the same SPI bus: EVERY access to them goes through
  LcdLock (a recursive mutex), in any task.
*/
#include <Arduino.h>

class TFT_eSPI;
class SPIClass;

struct LcdLock {
  LcdLock();
  ~LcdLock();
};

void lcdBegin();                   // LCD in landscape (without the touch)
// Touch calibration (file /openmsx/touch.cal on the SD card). Call after preparing the card.
// Screen touched at power-on = calibrate again.
void lcdSetupTouch();
TFT_eSPI& lcdTft();
SPIClass& lcdSpi();                // the LCD SPI (already started), shared with the touch and the SD

// Sends a rectangle of pixels (RGB565 with swapped bytes). stride = pixels per line.
void lcdPush(int x, int y, int w, int h, const uint16_t* pixels, int stride);
void lcdFill(int x, int y, int w, int h, uint16_t color565);

// Reads the touch: true while the screen is touched (x, y in LCD coordinates)
bool lcdTouch(int& x, int& y);
void lcdCalibrateTouch();
