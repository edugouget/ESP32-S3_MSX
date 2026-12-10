#pragma once
/*
  audio.h - Saída de som opcional por I2S (MAX98357A, PCM5102...). Pinos em config.h;
  com PIN_I2S_DOUT = -1 não há som e o emulador se sincroniza pelo relógio.
*/
#include <stdint.h>

namespace audio {

bool iniciar();
bool ativo();
// Envia n amostras mono de 16 bits. Bloqueia enquanto o buffer do I2S está cheio, o que
// mantém o emulador em tempo real.
void enviar(const int16_t* amostras, int n);

}  // namespace audio
