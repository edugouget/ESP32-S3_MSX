#pragma once
/*
  Som.h - Geradores de som do MSX (equivalentes ao AY8910 e ao SCC do openMSX).

  Os registradores são sempre emulados (os jogos leem o joystick pelo PSG). As amostras só
  são geradas se houver saída de áudio (config.h: PIN_I2S_*).
*/
#include <stdint.h>

namespace msx {

class AY8910 {
 public:
  void reset();
  void endereco(uint8_t v) { reg_ = v & 0x0F; }
  uint8_t registradorAtual() const { return reg_; }
  void escrever(uint8_t v);
  uint8_t ler() const { return r_[reg_]; }
  uint8_t r(int i) const { return r_[i]; }
  void gerar(int32_t* mix, int n, uint32_t taxa);   // soma n amostras em mix

 private:
  uint8_t r_[16] = {};
  uint8_t reg_ = 0;
  uint32_t contTom_[3] = {}, contRuido_ = 0, contEnv_ = 0;
  uint8_t saida_[3] = {};
  uint32_t lfsr_ = 1;
  uint8_t ruido_ = 0;
  int envPos_ = 0;
  bool envAtaque_ = false, envParado_ = false;
  uint8_t envNivel_ = 0;
  void reiniciarEnvelope();
  void passoEnvelope();
};

class SCC {
 public:
  void reset();
  uint8_t ler(uint8_t a) const;
  void escrever(uint8_t a, uint8_t v);
  void gerar(int32_t* mix, int n, uint32_t taxa);

 private:
  int8_t onda_[5][32] = {};
  uint16_t freq_[5] = {};
  uint8_t vol_[5] = {};
  uint8_t liga_ = 0;
  uint32_t fase_[5] = {};
};

}  // namespace msx
