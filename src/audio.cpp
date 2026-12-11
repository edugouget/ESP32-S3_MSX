#include "audio.h"

#include <Arduino.h>
#include <ESP_I2S.h>

#include "config.h"
#include "debug.h"

namespace audio {

namespace {
I2SClass i2s;
bool ok = false;
}  // namespace

bool begin() {
  if (PIN_I2S_DOUT < 0 || PIN_I2S_BCLK < 0 || PIN_I2S_LRCK < 0) {
    DBG(DBG_SYS, "Audio: no I2S output (config.h)");
    return false;
  }
  i2s.setPins(PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
  ok = i2s.begin(I2S_MODE_STD, AUDIO_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  DBG(DBG_SYS, "Audio I2S %s (%lu Hz)", ok ? "on" : "FAILED", (unsigned long)AUDIO_RATE);
  return ok;
}

bool active() { return ok; }

void write(const int16_t* samples, int n) {
  if (!ok || n <= 0) return;
  i2s.write((uint8_t*)samples, (size_t)n * sizeof(int16_t));
}

}  // namespace audio
