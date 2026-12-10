// Som.cpp - PSG (AY-3-8910) e SCC da Konami
#include "Som.h"

#include <string.h>

namespace msx {

namespace {
constexpr uint32_t CLOCK_PSG = 1789773;     // 3.579545 MHz / 2
constexpr uint32_t CLOCK_SCC = 3579545;
// Volume logarítmico do AY-3-8910 (amplitude por canal; 3 canais + SCC cabem em 16 bits)
const int16_t VOL_AY[16] = {0, 53, 75, 111, 160, 233, 333, 520, 619, 993, 1402, 1774, 2351, 3015, 3765, 5000};
}  // namespace

// ---------------------------------------------------------------- AY-3-8910
void AY8910::reset() {
  memset(r_, 0, sizeof(r_));
  r_[7] = 0xBF;
  r_[14] = r_[15] = 0xFF;
  memset(contTom_, 0, sizeof(contTom_));
  memset(saida_, 0, sizeof(saida_));
  contRuido_ = contEnv_ = 0;
  lfsr_ = 1;
  reiniciarEnvelope();
}

void AY8910::escrever(uint8_t v) {
  static const uint8_t MASCARA[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                      0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
  if (reg_ == 14) return;   // porta A é entrada (joystick)
  r_[reg_] = v & MASCARA[reg_];
  if (reg_ == 13) reiniciarEnvelope();
}

void AY8910::reiniciarEnvelope() {
  envPos_ = 0;
  envAtaque_ = r_[13] & 0x04;
  envParado_ = false;
  envNivel_ = envAtaque_ ? 0 : 15;
  contEnv_ = 0;
}

void AY8910::passoEnvelope() {
  if (envParado_) return;
  if (++envPos_ > 15) {
    const uint8_t f = r_[13];
    if (!(f & 0x08)) {                 // CONT = 0: termina em 0
      envParado_ = true;
      envNivel_ = 0;
      return;
    }
    if (f & 0x01) {                    // HOLD
      envParado_ = true;
      const bool fim = (f & 0x02) ? !envAtaque_ : envAtaque_;
      envNivel_ = fim ? 15 : 0;
      return;
    }
    if (f & 0x02) envAtaque_ = !envAtaque_;   // ALT
    envPos_ = 0;
  }
  envNivel_ = envAtaque_ ? envPos_ : 15 - envPos_;
}

void AY8910::gerar(int32_t* mix, int n, uint32_t taxa) {
  const uint32_t inc = (uint32_t)(((uint64_t)(CLOCK_PSG / 16) << 16) / taxa);
  uint32_t per[3];
  for (int c = 0; c < 3; c++) {
    per[c] = r_[c * 2] | (r_[c * 2 + 1] << 8);
    if (!per[c]) per[c] = 1;
    per[c] <<= 16;
  }
  uint32_t perR = (r_[6] ? r_[6] : 1) * 2;
  perR <<= 16;
  uint32_t perE = r_[11] | (r_[12] << 8);
  if (!perE) perE = 1;
  perE <<= 16;
  const uint8_t mixer = r_[7];

  for (int i = 0; i < n; i++) {
    for (int c = 0; c < 3; c++) {
      contTom_[c] += inc;
      while (contTom_[c] >= per[c]) {
        contTom_[c] -= per[c];
        saida_[c] ^= 1;
      }
    }
    contRuido_ += inc;
    while (contRuido_ >= perR) {
      contRuido_ -= perR;
      const uint32_t bit = (lfsr_ ^ (lfsr_ >> 3)) & 1;
      lfsr_ = (lfsr_ >> 1) | (bit << 16);
      ruido_ = lfsr_ & 1;
    }
    contEnv_ += inc;
    while (contEnv_ >= perE) {
      contEnv_ -= perE;
      passoEnvelope();
    }
    int32_t s = 0;
    for (int c = 0; c < 3; c++) {
      const bool tom = saida_[c] || (mixer & (1 << c));
      const bool ru = ruido_ || (mixer & (8 << c));
      if (tom && ru) {
        const uint8_t v = r_[8 + c];
        s += VOL_AY[(v & 0x10) ? envNivel_ : (v & 0x0F)];
      }
    }
    mix[i] += s;
  }
}

// ---------------------------------------------------------------- SCC
void SCC::reset() {
  memset(onda_, 0, sizeof(onda_));
  memset(freq_, 0, sizeof(freq_));
  memset(vol_, 0, sizeof(vol_));
  memset(fase_, 0, sizeof(fase_));
  liga_ = 0;
}

uint8_t SCC::ler(uint8_t a) const {
  if (a < 0x80) return (uint8_t)onda_[a >> 5][a & 31];
  if (a >= 0xA0 && a < 0xC0) return (uint8_t)onda_[4][a & 31];
  return 0xFF;
}

void SCC::escrever(uint8_t a, uint8_t v) {
  if (a < 0x80) {
    onda_[a >> 5][a & 31] = (int8_t)v;
    if (a >= 0x60) onda_[4][a & 31] = (int8_t)v;   // canal 5 usa a onda do canal 4
    return;
  }
  if (a >= 0xA0) return;
  a &= 0x8F;   // 0x90..0x9F espelham 0x80..0x8F
  if (a < 0x8A) {
    const int c = (a - 0x80) >> 1;
    if (a & 1) freq_[c] = (freq_[c] & 0xFF) | ((v & 0x0F) << 8);
    else freq_[c] = (freq_[c] & 0xF00) | v;
  } else if (a < 0x8F) {
    vol_[a - 0x8A] = v & 0x0F;
  } else {
    liga_ = v & 0x1F;
  }
}

void SCC::gerar(int32_t* mix, int n, uint32_t taxa) {
  if (!liga_) return;
  for (int c = 0; c < 5; c++) {
    if (!(liga_ & (1 << c)) || !vol_[c] || freq_[c] < 9) continue;
    // 32 amostras por ciclo: passo (em 1/65536 de amostra da onda) por amostra de saída
    const uint32_t passo = (uint32_t)(((uint64_t)CLOCK_SCC << 16) / ((uint64_t)(freq_[c] + 1) * taxa));
    const int8_t* onda = onda_[c];
    const int vol = vol_[c];
    uint32_t f = fase_[c];
    for (int i = 0; i < n; i++) {
      mix[i] += onda[(f >> 16) & 31] * vol * 2;
      f += passo;
    }
    fase_[c] = f & 0x1FFFFF;
  }
}

}  // namespace msx
