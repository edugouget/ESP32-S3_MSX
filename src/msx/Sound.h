#pragma once
/*
  Sound.h - MSX sound generators (equivalent to openMSX's AY8910 and SCC).

  The registers are always emulated (games read the joystick through the PSG). Samples are
  only generated if there is an audio output (config.h: PIN_I2S_*).
*/
#include <stdint.h>

namespace msx {

class AY8910 {
 public:
  void reset();
  void address(uint8_t v) { reg_ = v & 0x0F; }
  uint8_t currentRegister() const { return reg_; }
  void write(uint8_t v);
  uint8_t read() const { return r_[reg_]; }
  uint8_t r(int i) const { return r_[i]; }
  void generate(int32_t* mix, int n, uint32_t rate);   // adds n samples to mix

 private:
  uint8_t r_[16] = {};
  uint8_t reg_ = 0;
  uint32_t toneCount_[3] = {}, noiseCount_ = 0, envCount_ = 0;
  uint8_t output_[3] = {};
  uint32_t lfsr_ = 1;
  uint8_t noise_ = 0;
  int envPos_ = 0;
  bool envAttack_ = false, envStopped_ = false;
  uint8_t envLevel_ = 0;
  void restartEnvelope();
  void stepEnvelope();
};

class SCC {
 public:
  void reset();
  uint8_t read(uint8_t a) const;
  void write(uint8_t a, uint8_t v);
  void generate(int32_t* mix, int n, uint32_t rate);

 private:
  int8_t wave_[5][32] = {};
  uint16_t freq_[5] = {};
  uint8_t vol_[5] = {};
  uint8_t enable_ = 0;
  uint32_t phase_[5] = {};
};

}  // namespace msx
