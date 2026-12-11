#pragma once
/*
  audio.h - Optional sound output over I2S (MAX98357A, PCM5102...). Pins in config.h;
  with PIN_I2S_DOUT = -1 there is no sound and the emulator keeps time by the clock.
*/
#include <stdint.h>

namespace audio {

bool begin();
bool active();
// Sends n mono 16-bit samples. Blocks while the I2S buffer is full, which keeps the emulator
// running in real time.
void write(const int16_t* samples, int n);

}  // namespace audio
