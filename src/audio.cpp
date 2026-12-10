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

bool iniciar() {
  if (PIN_I2S_DOUT < 0 || PIN_I2S_BCLK < 0 || PIN_I2S_LRCK < 0) {
    DBG(DBG_SYS, "Audio: sem saida I2S (config.h)");
    return false;
  }
  i2s.setPins(PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_I2S_DOUT);
  ok = i2s.begin(I2S_MODE_STD, AUDIO_TAXA, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  DBG(DBG_SYS, "Audio I2S %s (%lu Hz)", ok ? "ligado" : "FALHOU", (unsigned long)AUDIO_TAXA);
  return ok;
}

bool ativo() { return ok; }

void enviar(const int16_t* amostras, int n) {
  if (!ok || n <= 0) return;
  i2s.write((uint8_t*)amostras, (size_t)n * sizeof(int16_t));
}

}  // namespace audio
