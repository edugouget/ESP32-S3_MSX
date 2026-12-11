// Sound.cpp - PSG (AY-3-8910) and Konami SCC
#include "Sound.h"

#include <string.h>

namespace msx {

namespace {
constexpr uint32_t PSG_CLOCK = 1789773;     // 3.579545 MHz / 2
constexpr uint32_t SCC_CLOCK = 3579545;
// Logarithmic volume of the AY-3-8910 (amplitude per channel; 3 channels + SCC fit in 16 bits)
const int16_t AY_VOLUME[16] = {0, 53, 75, 111, 160, 233, 333, 520, 619, 993, 1402, 1774, 2351, 3015, 3765, 5000};
}  // namespace

// ---------------------------------------------------------------- AY-3-8910
void AY8910::reset() {
  memset(r_, 0, sizeof(r_));
  r_[7] = 0xBF;
  r_[14] = r_[15] = 0xFF;
  memset(toneCount_, 0, sizeof(toneCount_));
  memset(output_, 0, sizeof(output_));
  noiseCount_ = envCount_ = 0;
  lfsr_ = 1;
  restartEnvelope();
}

void AY8910::write(uint8_t v) {
  static const uint8_t MASK[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                   0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
  if (reg_ == 14) return;   // port A is an input (joystick)
  r_[reg_] = v & MASK[reg_];
  if (reg_ == 13) restartEnvelope();
}

void AY8910::restartEnvelope() {
  envPos_ = 0;
  envAttack_ = r_[13] & 0x04;
  envStopped_ = false;
  envLevel_ = envAttack_ ? 0 : 15;
  envCount_ = 0;
}

void AY8910::stepEnvelope() {
  if (envStopped_) return;
  if (++envPos_ > 15) {
    const uint8_t f = r_[13];
    if (!(f & 0x08)) {                 // CONT = 0: ends at 0
      envStopped_ = true;
      envLevel_ = 0;
      return;
    }
    if (f & 0x01) {                    // HOLD
      envStopped_ = true;
      const bool end = (f & 0x02) ? !envAttack_ : envAttack_;
      envLevel_ = end ? 15 : 0;
      return;
    }
    if (f & 0x02) envAttack_ = !envAttack_;   // ALT
    envPos_ = 0;
  }
  envLevel_ = envAttack_ ? envPos_ : 15 - envPos_;
}

void AY8910::generate(int32_t* mix, int n, uint32_t rate) {
  const uint32_t inc = (uint32_t)(((uint64_t)(PSG_CLOCK / 16) << 16) / rate);
  uint32_t per[3];
  for (int c = 0; c < 3; c++) {
    per[c] = r_[c * 2] | (r_[c * 2 + 1] << 8);
    if (!per[c]) per[c] = 1;
    per[c] <<= 16;
  }
  uint32_t perN = (r_[6] ? r_[6] : 1) * 2;
  perN <<= 16;
  uint32_t perE = r_[11] | (r_[12] << 8);
  if (!perE) perE = 1;
  perE <<= 16;
  const uint8_t mixer = r_[7];

  for (int i = 0; i < n; i++) {
    for (int c = 0; c < 3; c++) {
      toneCount_[c] += inc;
      while (toneCount_[c] >= per[c]) {
        toneCount_[c] -= per[c];
        output_[c] ^= 1;
      }
    }
    noiseCount_ += inc;
    while (noiseCount_ >= perN) {
      noiseCount_ -= perN;
      const uint32_t bit = (lfsr_ ^ (lfsr_ >> 3)) & 1;
      lfsr_ = (lfsr_ >> 1) | (bit << 16);
      noise_ = lfsr_ & 1;
    }
    envCount_ += inc;
    while (envCount_ >= perE) {
      envCount_ -= perE;
      stepEnvelope();
    }
    int32_t s = 0;
    for (int c = 0; c < 3; c++) {
      const bool tone = output_[c] || (mixer & (1 << c));
      const bool nz = noise_ || (mixer & (8 << c));
      if (tone && nz) {
        const uint8_t v = r_[8 + c];
        s += AY_VOLUME[(v & 0x10) ? envLevel_ : (v & 0x0F)];
      }
    }
    mix[i] += s;
  }
}

// ---------------------------------------------------------------- SCC
void SCC::reset() {
  memset(wave_, 0, sizeof(wave_));
  memset(freq_, 0, sizeof(freq_));
  memset(vol_, 0, sizeof(vol_));
  memset(phase_, 0, sizeof(phase_));
  enable_ = 0;
}

uint8_t SCC::read(uint8_t a) const {
  if (a < 0x80) return (uint8_t)wave_[a >> 5][a & 31];
  if (a >= 0xA0 && a < 0xC0) return (uint8_t)wave_[4][a & 31];
  return 0xFF;
}

void SCC::write(uint8_t a, uint8_t v) {
  if (a < 0x80) {
    wave_[a >> 5][a & 31] = (int8_t)v;
    if (a >= 0x60) wave_[4][a & 31] = (int8_t)v;   // channel 5 uses the wave of channel 4
    return;
  }
  if (a >= 0xA0) return;
  a &= 0x8F;   // 0x90..0x9F mirror 0x80..0x8F
  if (a < 0x8A) {
    const int c = (a - 0x80) >> 1;
    if (a & 1) freq_[c] = (freq_[c] & 0xFF) | ((v & 0x0F) << 8);
    else freq_[c] = (freq_[c] & 0xF00) | v;
  } else if (a < 0x8F) {
    vol_[a - 0x8A] = v & 0x0F;
  } else {
    enable_ = v & 0x1F;
  }
}

void SCC::generate(int32_t* mix, int n, uint32_t rate) {
  if (!enable_) return;
  for (int c = 0; c < 5; c++) {
    if (!(enable_ & (1 << c)) || !vol_[c] || freq_[c] < 9) continue;
    // 32 samples per cycle: step (in 1/65536 of a wave sample) per output sample
    const uint32_t step = (uint32_t)(((uint64_t)SCC_CLOCK << 16) / ((uint64_t)(freq_[c] + 1) * rate));
    const int8_t* wave = wave_[c];
    const int vol = vol_[c];
    uint32_t f = phase_[c];
    for (int i = 0; i < n; i++) {
      mix[i] += wave[(f >> 16) & 31] * vol * 2;
      f += step;
    }
    phase_[c] = f & 0x1FFFFF;
  }
}

}  // namespace msx
