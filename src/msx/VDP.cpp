// VDP.cpp - registradores, portas e desenho das linhas (ver VDP.h)
#include "VDP.h"

#include <esp_heap_caps.h>
#include <string.h>

#include "MSXMotherBoard.h"

namespace msx {

namespace {

enum Modo { T1, T2, MC, G1, G2, G3, G4, G5, G6, G7 };

inline uint16_t troca(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
inline uint16_t rgb565(int r, int g, int b) {   // 0..255
  return troca((uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)));
}
inline uint16_t rgb333(int r, int g, int b) {   // 0..7
  return rgb565(r * 255 / 7, g * 255 / 7, b * 255 / 7);
}

// Paleta fixa do TMS9918 (MSX1)
const uint8_t PALETA_TMS[16][3] = {
    {0, 0, 0},       {0, 0, 0},       {33, 200, 66},   {94, 220, 120},
    {84, 85, 237},   {125, 118, 252}, {212, 82, 77},   {66, 235, 245},
    {252, 85, 84},   {255, 121, 120}, {212, 193, 84},  {230, 206, 128},
    {33, 176, 59},   {201, 91, 186},  {204, 204, 204}, {255, 255, 255}};

// Paleta inicial do V9938 (0x0GRB, igual à do openMSX)
const uint16_t PALETA_V9938[16] = {0x000, 0x000, 0x611, 0x733, 0x117, 0x327, 0x151, 0x627,
                                   0x171, 0x373, 0x661, 0x664, 0x411, 0x265, 0x555, 0x777};

// Cores fixas dos sprites na GRAPHIC7 (G, R, B em 3 bits)
const uint8_t SPRITE_G7[16][3] = {{0, 0, 0}, {0, 0, 2}, {3, 0, 0}, {3, 0, 2}, {0, 3, 0}, {0, 3, 2},
                                  {3, 3, 0}, {3, 3, 2}, {7, 4, 2}, {0, 0, 7}, {7, 0, 0}, {7, 0, 7},
                                  {0, 7, 0}, {0, 7, 7}, {7, 7, 0}, {7, 7, 7}};

// Tabelas de cor fixas (iguais para todos os VDPs)
struct TabelasCor {
  uint16_t g7[256];
  uint16_t spriteG7[16];
  TabelasCor() {
    for (int i = 0; i < 256; i++) {
      const int g = i >> 5, r = (i >> 2) & 7, b = i & 3;
      g7[i] = rgb565(r * 255 / 7, g * 255 / 7, b * 255 / 3);
    }
    for (int i = 0; i < 16; i++) spriteG7[i] = rgb333(SPRITE_G7[i][1], SPRITE_G7[i][0], SPRITE_G7[i][2]);
  }
};
TabelasCor* tabelas = nullptr;

constexpr uint8_t MASCARA_V9938[48] = {
    0x7E, 0x7F, 0x7F, 0xFF, 0x3F, 0xFF, 0x3F, 0xFF, 0xFB, 0xBF, 0x07, 0x03, 0xFF, 0xFF, 0x07, 0x0F,
    0x0F, 0xBF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x7F, 0x3F, 0x07, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x7F, 0xFF, 0x00};
constexpr uint8_t MASCARA_TMS[8] = {0x03, 0xFB, 0x0F, 0xFF, 0x07, 0x7F, 0x07, 0xFF};

}  // namespace

VDP::VDP(MSXMotherBoard& mb, VersaoVDP versao) : mb_(mb), versao_(versao) {
  if (!tabelas) tabelas = new TabelasCor();
  const uint32_t tam = versao == VersaoVDP::TMS9918 ? 0x4000 : 0x20000;
  vramMask_ = tam - 1;
  // VRAM na RAM interna (mais rápida); sem espaço, na PSRAM
  vram_ = (uint8_t*)heap_caps_malloc(tam, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!vram_) vram_ = (uint8_t*)heap_caps_malloc(tam, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  reset();
}

VDP::~VDP() { heap_caps_free(vram_); }

void VDP::reset() {
  if (vram_) memset(vram_, 0, vramMask_ + 1);
  memset(regs_, 0, sizeof(regs_));
  memset(status_, 0, sizeof(status_));
  status_[1] = versao_ == VersaoVDP::V9958 ? 0x04 : 0x00;   // ID do VDP
  status_[2] = 0x0C;
  for (int i = 0; i < 16; i++) {
    paleta_[i] = PALETA_V9938[i];
    calcularPaleta(i);
  }
  endereco_ = 0;
  segundoByte_ = false;
  latchPaleta_ = false;
  cmd_.ativo = false;
  atualizarIRQ();
}

void VDP::calcularPaleta(int i) {
  if (versao_ == VersaoVDP::TMS9918) {
    rgbPaleta_[i] = rgb565(PALETA_TMS[i][0], PALETA_TMS[i][1], PALETA_TMS[i][2]);
  } else {
    const uint16_t p = paleta_[i];
    rgbPaleta_[i] = rgb333((p >> 4) & 7, (p >> 8) & 7, p & 7);
  }
}

int VDP::modo() const {
  const bool m1 = regs_[1] & 0x10, m2 = regs_[1] & 0x08;
  if (versao_ == VersaoVDP::TMS9918) {
    if (m1) return T1;
    if (m2) return MC;
    return (regs_[0] & 0x02) ? G2 : G1;
  }
  if (m1) return (regs_[0] & 0x04) ? T2 : T1;
  if (m2) return MC;
  switch ((regs_[0] >> 1) & 7) {
    case 0: return G1;
    case 1: return G2;
    case 2: return G3;
    case 3: return G4;
    case 4: return G5;
    case 5: return G6;
    default: return G7;
  }
}

bool VDP::modoBitmap() const { const int m = modo(); return m >= G4; }

void VDP::atualizarIRQ() {
  const bool irq = ((status_[0] & 0x80) && (regs_[1] & 0x20)) || ((status_[1] & 0x01) && (regs_[0] & 0x10));
  mb_.cpuIRQ(irq);
}

// ---------------------------------------------------------------- VRAM pela CPU
uint32_t VDP::enderecoCpu(uint32_t a) const {
  const int m = modo();
  if (m == G6 || m == G7) return ((a & 1) << 16) | ((a >> 1) & 0xFFFF);
  return a;
}

uint8_t VDP::lerVram() {
  const uint8_t v = bufLeitura_;
  bufLeitura_ = vram_[enderecoCpu(endereco_) & vramMask_];
  endereco_ = (endereco_ + 1) & (versao_ == VersaoVDP::TMS9918 ? 0x3FFF : 0x1FFFF);
  return v;
}

void VDP::escreverVram(uint8_t v) {
  vram_[enderecoCpu(endereco_) & vramMask_] = v;
  bufLeitura_ = v;
  endereco_ = (endereco_ + 1) & (versao_ == VersaoVDP::TMS9918 ? 0x3FFF : 0x1FFFF);
}

// ---------------------------------------------------------------- portas
uint8_t VDP::lerPorta(uint8_t porta) {
  switch (porta & 3) {
    case 0:
      segundoByte_ = false;
      return lerVram();
    case 1: {
      segundoByte_ = false;
      if (versao_ == VersaoVDP::TMS9918) {
        const uint8_t v = status_[0];
        status_[0] &= 0x1F;
        atualizarIRQ();
        return v;
      }
      const int s = regs_[15] & 0x0F;
      switch (s) {
        case 0: {
          const uint8_t v = status_[0];
          status_[0] &= 0x1F;   // limpa F, 5S e C
          atualizarIRQ();
          return v;
        }
        case 1: {
          const uint8_t v = status_[1];
          status_[1] &= ~0x01;  // limpa FH
          atualizarIRQ();
          return v;
        }
        case 2: {
          uint8_t v = status_[2] & ~0x60;
          const int c = mb_.cicloNaLinha();
          if (c >= 172) v |= 0x20;                                 // HR (borda/retraço horizontal)
          if (mb_.linhaAtual() >= linhasAtivas()) v |= 0x40;       // VR
          return v | 0x0C;
        }
        case 7: {
          const uint8_t v = status_[7];
          cmdLerCor();
          return v;
        }
        case 9: return status_[9] | 0xFE;
        default: return s < 10 ? status_[s] : 0xFF;
      }
    }
    default: return 0xFF;
  }
}

void VDP::escreverPorta(uint8_t porta, uint8_t v) {
  switch (porta & 3) {
    case 0:
      segundoByte_ = false;
      escreverVram(v);
      break;
    case 1:
      if (!segundoByte_) {
        latch_ = v;
        segundoByte_ = true;
        // TMS: o primeiro byte já altera a parte baixa do endereço
        endereco_ = (endereco_ & ~0xFF) | v;
      } else {
        segundoByte_ = false;
        if (v & 0x80) {
          escreverRegistrador(versao_ == VersaoVDP::TMS9918 ? (v & 7) : (v & 0x3F), latch_);
        } else {
          endereco_ = (endereco_ & 0x1C000) | latch_ | ((v & 0x3F) << 8);
          if (!(v & 0x40)) {   // leitura: já busca o primeiro byte
            bufLeitura_ = vram_[enderecoCpu(endereco_) & vramMask_];
            endereco_ = (endereco_ + 1) & (versao_ == VersaoVDP::TMS9918 ? 0x3FFF : 0x1FFFF);
          }
        }
      }
      break;
    case 2:   // paleta
      if (versao_ == VersaoVDP::TMS9918) break;
      if (!latchPaleta_) {
        bytePaleta_ = v;
        latchPaleta_ = true;
      } else {
        latchPaleta_ = false;
        const int i = regs_[16] & 0x0F;
        paleta_[i] = ((v & 7) << 8) | (bytePaleta_ & 0x77);
        calcularPaleta(i);
        regs_[16] = (i + 1) & 0x0F;
      }
      break;
    case 3: {   // registrador indireto (R17)
      if (versao_ == VersaoVDP::TMS9918) break;
      const int r = regs_[17] & 0x3F;
      if (r != 17) escreverRegistrador(r, v);
      if (!(regs_[17] & 0x80)) regs_[17] = (regs_[17] & 0x80) | ((r + 1) & 0x3F);
      break;
    }
  }
}

void VDP::escreverRegistrador(int r, uint8_t v) {
  if (versao_ == VersaoVDP::TMS9918) {
    regs_[r & 7] = v & MASCARA_TMS[r & 7];
    if (r == 0 || r == 1) atualizarIRQ();
    return;
  }
  if (r >= 47) return;
  if (versao_ == VersaoVDP::V9938 && r >= 25 && r <= 27) return;
  v &= MASCARA_V9938[r];
  regs_[r] = v;
  switch (r) {
    case 0:
    case 1: atualizarIRQ(); break;
    case 14: endereco_ = (endereco_ & 0x3FFF) | ((uint32_t)(v & 7) << 14); break;
    case 16: latchPaleta_ = false; break;
    case 44: if (cmd_.ativo) cmdEscreverCor(); break;
    case 46: iniciarComando(v); break;
    default: break;
  }
}

// ---------------------------------------------------------------- quadro / linhas
void VDP::iniciarQuadro(Quadro* q, bool desenhar) {
  quadro_ = q;
  desenhar_ = desenhar && q;
  if (q) {
    q->linhas = linhasAtivas();
    q->texto80 = modo() == T2;
  }
  // Piscar do TEXT2 (R13: tempo aceso / apagado em unidades de 10 quadros)
  if (++contPiscar_ >= ((piscarAceso_ ? (regs_[13] >> 4) : (regs_[13] & 0x0F)) * 10)) {
    contPiscar_ = 0;
    if ((regs_[13] >> 4) && (regs_[13] & 0x0F)) piscarAceso_ = !piscarAceso_;
    else piscarAceso_ = (regs_[13] >> 4) != 0;
  }
}

void VDP::inicioVblank() {
  status_[0] |= 0x80;
  status_[2] |= 0x40;
  atualizarIRQ();
  if (quadro_) quadro_->borda = corFundo();
}

void VDP::fimQuadro() { status_[2] &= ~0x40; }

uint16_t VDP::corFundo() const {
  const int m = modo();
  if (m == G7) return tabelas->g7[regs_[7]];
  if (m == G5) return rgbPaleta_[regs_[7] & 3];
  return rgbPaleta_[regs_[7] & 0x0F];
}

void VDP::linha(int l) {
  // Interrupção de linha (V9938): linha (R19 - R23)
  if (versao_ != VersaoVDP::TMS9918 && ((regs_[19] - regs_[23]) & 0xFF) == l) {
    status_[1] |= 0x01;
    atualizarIRQ();
  }
  if (!desenhar_ || l >= Quadro::MAX_LINHAS) {
    // Sem desenho (pulo de quadro): avalia os sprites só pela colisão
    if (regs_[1] & 0x40) sprites(l);
    return;
  }
  bool largo = false;
  uint16_t* out = quadro_->pix[l];
  desenharLinha(l, out, largo);
  quadro_->largo[l] = largo;
}

uint16_t VDP::yjk(int y, int j, int k) const {
  int r = y + j, g = y + k, b = (5 * y - 2 * j - k) / 4;
  if (r < 0) r = 0; else if (r > 31) r = 31;
  if (g < 0) g = 0; else if (g > 31) g = 31;
  if (b < 0) b = 0; else if (b > 31) b = 31;
  return troca((uint16_t)((r << 11) | (g << 6) | (g >> 4 << 5) | b));
}

void VDP::desenharLinha(int l, uint16_t* out, bool& largo) {
  const int m = modo();
  largo = (m == T2 || m == G5 || m == G6);
  const uint16_t fundo = corFundo();
  const int largura = largo ? 512 : 256;

  if (!(regs_[1] & 0x40)) {   // tela desligada (BL = 0)
    for (int i = 0; i < largura; i++) out[i] = fundo;
    return;
  }

  sprites(l);

  const uint8_t* vr = vram_;
  const uint32_t vm = vramMask_;
  const uint16_t* pal = rgbPaleta_;
  auto cor = [&](int c) -> uint16_t { return c ? pal[c] : fundo; };
  const bool tp = regs_[8] & 0x20;   // TP: cor 0 é da paleta (não transparente)
  auto corB = [&](int c) -> uint16_t { return (c || tp) ? pal[c] : fundo; };
  const int row = (l + regs_[23]) & 0xFF;

  switch (m) {
    case T1: {
      const uint32_t nome = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 40;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint16_t fg = cor(regs_[7] >> 4), bg = cor(regs_[7] & 0x0F);
      int x = 0;
      for (; x < 8; x++) out[x] = fundo;
      for (int c = 0; c < 40; c++) {
        const uint8_t p = vr[(pg + vr[(nome + c) & vm] * 8 + (row & 7)) & vm];
        for (int b = 0; b < 6; b++) out[x++] = (p & (0x80 >> b)) ? fg : bg;
      }
      for (; x < 256; x++) out[x] = fundo;
      return;   // TEXT não tem sprites
    }
    case T2: {
      const uint32_t nome = ((regs_[2] & 0x7C) << 10) + (row >> 3) * 80;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint32_t corBase = ((regs_[10] & 7) << 14) | ((regs_[3] & 0xF8) << 6);
      const uint16_t fg = cor(regs_[7] >> 4), bg = cor(regs_[7] & 0x0F);
      const uint16_t fgP = cor(regs_[12] >> 4), bgP = cor(regs_[12] & 0x0F);
      int x = 0;
      for (; x < 16; x++) out[x] = fundo;
      for (int c = 0; c < 80; c++) {
        const uint32_t ia = (nome + c) & vm;
        const uint8_t p = vr[(pg + vr[ia] * 8 + (row & 7)) & vm];
        bool pisca = false;
        if (piscarAceso_) {
          const uint32_t idx = (row >> 3) * 80 + c;
          pisca = vr[(corBase + (idx >> 3)) & vm] & (0x80 >> (idx & 7));
        }
        const uint16_t f = pisca ? fgP : fg, g = pisca ? bgP : bg;
        for (int b = 0; b < 6; b++) out[x++] = (p & (0x80 >> b)) ? f : g;
      }
      for (; x < 512; x++) out[x] = fundo;
      return;
    }
    case MC: {
      const uint32_t nome = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nome + c) & vm];
        const uint8_t p = vr[(pg + ch * 8 + ((row >> 3) & 3) * 2 + ((row >> 2) & 1)) & vm];
        const uint16_t a = cor(p >> 4), b = cor(p & 0x0F);
        uint16_t* o = out + c * 8;
        o[0] = o[1] = o[2] = o[3] = a;
        o[4] = o[5] = o[6] = o[7] = b;
      }
      break;
    }
    case G1: {
      const uint32_t nome = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint32_t ct = ((regs_[10] & 7) << 14) | (regs_[3] << 6);
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nome + c) & vm];
        const uint8_t p = vr[(pg + ch * 8 + (row & 7)) & vm];
        const uint8_t k = vr[(ct + (ch >> 3)) & vm];
        const uint16_t f = cor(k >> 4), g = cor(k & 0x0F);
        uint16_t* o = out + c * 8;
        for (int b = 0; b < 8; b++) o[b] = (p & (0x80 >> b)) ? f : g;
      }
      break;
    }
    case G2:
    case G3: {
      const uint32_t nome = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pgBase = (regs_[4] & 0x3C) << 11;
      const uint32_t pgMask = ((regs_[4] & 3) << 11) | 0x7FF;
      const uint32_t ctBase = ((regs_[10] & 7) << 14) | ((regs_[3] & 0x80) << 6);
      const uint32_t ctMask = ((regs_[3] & 0x7F) << 6) | 0x3F;
      const uint32_t terco = (row >> 6) << 11;
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nome + c) & vm];
        const uint32_t idx = terco | (ch << 3) | (row & 7);
        const uint8_t p = vr[(pgBase | (idx & pgMask)) & vm];
        const uint8_t k = vr[(ctBase | (idx & ctMask)) & vm];
        const uint16_t f = cor(k >> 4), g = cor(k & 0x0F);
        uint16_t* o = out + c * 8;
        for (int b = 0; b < 8; b++) o[b] = (p & (0x80 >> b)) ? f : g;
      }
      break;
    }
    case G4: {
      const uint8_t* s = vr + ((((regs_[2] & 0x60) << 10) + row * 128) & vm);
      for (int i = 0; i < 128; i++) {
        const uint8_t b = s[i];
        out[i * 2] = corB(b >> 4);
        out[i * 2 + 1] = corB(b & 0x0F);
      }
      break;
    }
    case G5: {
      const uint8_t* s = vr + ((((regs_[2] & 0x60) << 10) + row * 128) & vm);
      const uint16_t f5 = rgbPaleta_[regs_[7] & 3];
      for (int i = 0; i < 128; i++) {
        const uint8_t b = s[i];
        for (int k = 0; k < 4; k++) {
          const int c = (b >> (6 - 2 * k)) & 3;
          out[i * 4 + k] = (c || tp) ? pal[c] : f5;
        }
      }
      break;
    }
    case G6: {
      const uint32_t base = (((regs_[2] & 0x20) << 10) + row * 128) & 0xFFFF;
      const uint8_t* b0 = vr + base;
      const uint8_t* b1 = vr + 0x10000 + base;
      for (int i = 0; i < 128; i++) {
        const uint8_t a = b0[i], b = b1[i];
        out[i * 4] = corB(a >> 4);
        out[i * 4 + 1] = corB(a & 0x0F);
        out[i * 4 + 2] = corB(b >> 4);
        out[i * 4 + 3] = corB(b & 0x0F);
      }
      break;
    }
    case G7: {
      const uint32_t base = (((regs_[2] & 0x20) << 10) + row * 128) & 0xFFFF;
      const uint8_t* b0 = vr + base;
      const uint8_t* b1 = vr + 0x10000 + base;
      const bool yjkOn = versao_ == VersaoVDP::V9958 && (regs_[25] & 0x08);
      if (!yjkOn) {
        const uint16_t* g7 = tabelas->g7;
        for (int i = 0; i < 128; i++) {
          out[i * 2] = g7[b0[i]];
          out[i * 2 + 1] = g7[b1[i]];
        }
      } else {
        const bool yae = regs_[25] & 0x10;
        for (int i = 0; i < 64; i++) {
          const uint8_t p[4] = {b0[i * 2], b1[i * 2], b0[i * 2 + 1], b1[i * 2 + 1]};
          int k = (p[0] & 7) | ((p[1] & 7) << 3);
          int j = (p[2] & 7) | ((p[3] & 7) << 3);
          if (k & 0x20) k -= 64;
          if (j & 0x20) j -= 64;
          for (int n = 0; n < 4; n++) {
            if (yae && (p[n] & 0x08)) out[i * 4 + n] = corB(p[n] >> 4);
            else out[i * 4 + n] = yjk(p[n] >> 3, j, k);
          }
        }
      }
      break;
    }
  }

  // Sprites por cima do fundo
  if (!sprLinha_) return;
  if (m == G7) {
    for (int x = 0; x < 256; x++)
      if (sprCor_[x]) out[x] = tabelas->spriteG7[(sprCor_[x] - 1) & 0x0F];
  } else if (m == G5) {
    for (int x = 0; x < 256; x++) {
      if (!sprCor_[x]) continue;
      const int c = sprCor_[x] - 1;
      out[x * 2] = pal[(c >> 2) & 3];
      out[x * 2 + 1] = pal[c & 3];
    }
  } else if (m == G6) {
    for (int x = 0; x < 256; x++)
      if (sprCor_[x]) out[x * 2] = out[x * 2 + 1] = pal[(sprCor_[x] - 1) & 0x0F];
  } else {
    for (int x = 0; x < 256; x++)
      if (sprCor_[x]) out[x] = pal[(sprCor_[x] - 1) & 0x0F];
  }
}

// ---------------------------------------------------------------- sprites
void VDP::sprites(int l) {
  sprLinha_ = false;
  const int m = modo();
  if (m == T1 || m == T2) return;
  if (versao_ != VersaoVDP::TMS9918 && (regs_[8] & 0x02)) return;   // SPD: sprites desligados
  if (m <= G2) spritesModo1(l);
  else spritesModo2(l);
}

void VDP::spritesModo1(int l) {
  const uint32_t sat = versao_ == VersaoVDP::TMS9918 ? ((regs_[5] & 0x7F) << 7)
                                                     : ((((uint32_t)regs_[11] & 3) << 15) | ((regs_[5] & 0x7F) << 7));
  const uint32_t spg = (regs_[6] & 0x3F) << 11;
  const int tam = (regs_[1] & 0x02) ? 16 : 8;
  const int mag = (regs_[1] & 0x01) ? 1 : 0;
  const int alt = tam << mag;
  const int linhaS = (l + (versao_ == VersaoVDP::TMS9918 ? 0 : regs_[23])) & 0xFF;
  int visiveis = 0;
  bool usado[256];
  bool limpo = false;

  for (int n = 0; n < 32; n++) {
    const uint8_t* a = vram_ + ((sat + n * 4) & vramMask_);
    const int y = a[0];
    if (y == 208) break;
    const int dy = (linhaS - y - 1) & 0xFF;
    if (dy >= alt) continue;
    if (++visiveis > 4) {
      if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | 0x40 | n;
      break;
    }
    if (!limpo) {
      memset(sprCor_, 0, sizeof(sprCor_));
      memset(usado, 0, sizeof(usado));
      limpo = true;
    }
    int x = a[1];
    const uint8_t cor = a[3];
    if (cor & 0x80) x -= 32;
    const int pat = tam == 16 ? (a[2] & 0xFC) : a[2];
    const int r = dy >> mag;
    uint16_t bits = vram_[(spg + pat * 8 + r) & vramMask_] << 8;
    if (tam == 16) bits |= vram_[(spg + pat * 8 + r + 16) & vramMask_];
    const int largura = tam << mag;
    for (int i = 0; i < largura; i++) {
      const int px = x + i;
      if (px < 0 || px > 255) continue;
      if (!(bits & (0x8000 >> (i >> mag)))) continue;
      if (usado[px]) {
        status_[0] |= 0x20;   // colisão
        continue;
      }
      usado[px] = true;
      if (cor & 0x0F) {
        sprCor_[px] = (cor & 0x0F) + 1;
        sprLinha_ = true;
      }
    }
  }
  if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | (visiveis > 4 ? 4 : 31);
}

void VDP::spritesModo2(int l) {
  const uint32_t sat = (((uint32_t)regs_[11] & 3) << 15) | ((regs_[5] & 0xFC) << 7);
  const uint32_t sct = sat - 512;
  const uint32_t spg = (regs_[6] & 0x3F) << 11;
  const int tam = (regs_[1] & 0x02) ? 16 : 8;
  const int mag = (regs_[1] & 0x01) ? 1 : 0;
  const int alt = tam << mag;
  const int linhaS = (l + regs_[23]) & 0xFF;
  const bool tp = regs_[8] & 0x20;
  int visiveis = 0;
  uint8_t dono[256];   // 0 = livre, 1 = sprite comum, 2 = CC
  bool limpo = false;

  for (int n = 0; n < 32; n++) {
    const uint8_t* a = vram_ + ((sat + n * 4) & vramMask_);
    const int y = a[0];
    if (y == 216) break;
    const int dy = (linhaS - y - 1) & 0xFF;
    if (dy >= alt) continue;
    if (++visiveis > 8) {
      if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | 0x40 | n;
      break;
    }
    if (!limpo) {
      memset(sprCor_, 0, sizeof(sprCor_));
      memset(dono, 0, sizeof(dono));
      limpo = true;
    }
    const int r = dy >> mag;
    const uint8_t cor = vram_[(sct + n * 16 + r) & vramMask_];
    const bool cc = cor & 0x40, ic = cor & 0x20;
    int x = a[1];
    if (cor & 0x80) x -= 32;
    const int pat = tam == 16 ? (a[2] & 0xFC) : a[2];
    uint16_t bits = vram_[(spg + pat * 8 + r) & vramMask_] << 8;
    if (tam == 16) bits |= vram_[(spg + pat * 8 + r + 16) & vramMask_];
    const int c = cor & 0x0F;
    const int largura = tam << mag;
    for (int i = 0; i < largura; i++) {
      const int px = x + i;
      if (px < 0 || px > 255) continue;
      if (!(bits & (0x8000 >> (i >> mag)))) continue;
      if (cc) {
        // CC: junta (OR) a cor com a do sprite de número menor na mesma linha
        if (dono[px]) {
          const int atual = sprCor_[px] ? sprCor_[px] - 1 : 0;
          sprCor_[px] = (atual | c) + 1;
          sprLinha_ = true;
        }
        continue;
      }
      if (dono[px]) {
        if (!ic) status_[0] |= 0x20;
        continue;
      }
      dono[px] = 1;
      if (c || tp) {
        sprCor_[px] = c + 1;
        sprLinha_ = true;
      }
    }
  }
  if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | (visiveis > 8 ? 8 : 31);
}

}  // namespace msx
