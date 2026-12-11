// VDP.cpp - registers, ports and line drawing (see VDP.h)
#include "VDP.h"

#include <esp_heap_caps.h>
#include <string.h>

#include "MSXMotherBoard.h"

namespace msx {

namespace {

enum Mode { T1, T2, MC, G1, G2, G3, G4, G5, G6, G7 };

inline uint16_t swap16(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
inline uint16_t rgb565(int r, int g, int b) {   // 0..255
  return swap16((uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)));
}
inline uint16_t rgb333(int r, int g, int b) {   // 0..7
  return rgb565(r * 255 / 7, g * 255 / 7, b * 255 / 7);
}

// Fixed palette of the TMS9918 (MSX1)
const uint8_t TMS_PALETTE[16][3] = {
    {0, 0, 0},       {0, 0, 0},       {33, 200, 66},   {94, 220, 120},
    {84, 85, 237},   {125, 118, 252}, {212, 82, 77},   {66, 235, 245},
    {252, 85, 84},   {255, 121, 120}, {212, 193, 84},  {230, 206, 128},
    {33, 176, 59},   {201, 91, 186},  {204, 204, 204}, {255, 255, 255}};

// Initial palette of the V9938 (0x0GRB, same as openMSX)
const uint16_t V9938_PALETTE[16] = {0x000, 0x000, 0x611, 0x733, 0x117, 0x327, 0x151, 0x627,
                                   0x171, 0x373, 0x661, 0x664, 0x411, 0x265, 0x555, 0x777};

// Fixed sprite colors in GRAPHIC7 (G, R, B in 3 bits)
const uint8_t SPRITE_G7[16][3] = {{0, 0, 0}, {0, 0, 2}, {3, 0, 0}, {3, 0, 2}, {0, 3, 0}, {0, 3, 2},
                                  {3, 3, 0}, {3, 3, 2}, {7, 4, 2}, {0, 0, 7}, {7, 0, 0}, {7, 0, 7},
                                  {0, 7, 0}, {0, 7, 7}, {7, 7, 0}, {7, 7, 7}};

// Fixed color tables (the same for all VDPs)
struct ColorTables {
  uint16_t g7[256];
  uint16_t spriteG7[16];
  ColorTables() {
    for (int i = 0; i < 256; i++) {
      const int g = i >> 5, r = (i >> 2) & 7, b = i & 3;
      g7[i] = rgb565(r * 255 / 7, g * 255 / 7, b * 255 / 3);
    }
    for (int i = 0; i < 16; i++) spriteG7[i] = rgb333(SPRITE_G7[i][1], SPRITE_G7[i][0], SPRITE_G7[i][2]);
  }
};
ColorTables* tables = nullptr;

constexpr uint8_t V9938_MASK[48] = {
    0x7E, 0x7F, 0x7F, 0xFF, 0x3F, 0xFF, 0x3F, 0xFF, 0xFB, 0xBF, 0x07, 0x03, 0xFF, 0xFF, 0x07, 0x0F,
    0x0F, 0xBF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x7F, 0x3F, 0x07, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x01, 0xFF, 0x03, 0xFF, 0x7F, 0xFF, 0x00};
constexpr uint8_t TMS_MASK[8] = {0x03, 0xFB, 0x0F, 0xFF, 0x07, 0x7F, 0x07, 0xFF};

}  // namespace

VDP::VDP(MSXMotherBoard& mb, VdpVersion version) : mb_(mb), version_(version) {
  if (!tables) tables = new ColorTables();
  const uint32_t size = version == VdpVersion::TMS9918 ? 0x4000 : 0x20000;
  vramMask_ = size - 1;
  // VRAM in internal RAM (faster); without room, in PSRAM
  vram_ = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!vram_) vram_ = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  reset();
}

VDP::~VDP() { heap_caps_free(vram_); }

void VDP::reset() {
  if (vram_) memset(vram_, 0, vramMask_ + 1);
  memset(regs_, 0, sizeof(regs_));
  memset(status_, 0, sizeof(status_));
  status_[1] = version_ == VdpVersion::V9958 ? 0x04 : 0x00;   // VDP ID
  status_[2] = 0x0C;
  for (int i = 0; i < 16; i++) {
    palette_[i] = V9938_PALETTE[i];
    computePalette(i);
  }
  address_ = 0;
  secondByte_ = false;
  paletteLatch_ = false;
  cmd_.active = false;
  updateIRQ();
}

void VDP::computePalette(int i) {
  if (version_ == VdpVersion::TMS9918) {
    rgbPalette_[i] = rgb565(TMS_PALETTE[i][0], TMS_PALETTE[i][1], TMS_PALETTE[i][2]);
  } else {
    const uint16_t p = palette_[i];
    rgbPalette_[i] = rgb333((p >> 4) & 7, (p >> 8) & 7, p & 7);
  }
}

int VDP::mode() const {
  const bool m1 = regs_[1] & 0x10, m2 = regs_[1] & 0x08;
  if (version_ == VdpVersion::TMS9918) {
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

bool VDP::isBitmapMode() const { const int m = mode(); return m >= G4; }

void VDP::updateIRQ() {
  const bool irq = ((status_[0] & 0x80) && (regs_[1] & 0x20)) || ((status_[1] & 0x01) && (regs_[0] & 0x10));
  mb_.cpuIRQ(irq);
}

// ---------------------------------------------------------------- VRAM access by the CPU
uint32_t VDP::cpuAddress(uint32_t a) const {
  const int m = mode();
  if (m == G6 || m == G7) return ((a & 1) << 16) | ((a >> 1) & 0xFFFF);
  return a;
}

uint8_t VDP::readVram() {
  const uint8_t v = readBuffer_;
  readBuffer_ = vram_[cpuAddress(address_) & vramMask_];
  address_ = (address_ + 1) & (version_ == VdpVersion::TMS9918 ? 0x3FFF : 0x1FFFF);
  return v;
}

void VDP::writeVram(uint8_t v) {
  vram_[cpuAddress(address_) & vramMask_] = v;
  readBuffer_ = v;
  address_ = (address_ + 1) & (version_ == VdpVersion::TMS9918 ? 0x3FFF : 0x1FFFF);
}

// ---------------------------------------------------------------- ports
uint8_t VDP::readPort(uint8_t port) {
  switch (port & 3) {
    case 0:
      secondByte_ = false;
      return readVram();
    case 1: {
      secondByte_ = false;
      if (version_ == VdpVersion::TMS9918) {
        const uint8_t v = status_[0];
        status_[0] &= 0x1F;
        updateIRQ();
        return v;
      }
      const int s = regs_[15] & 0x0F;
      switch (s) {
        case 0: {
          const uint8_t v = status_[0];
          status_[0] &= 0x1F;   // clears F, 5S and C
          updateIRQ();
          return v;
        }
        case 1: {
          const uint8_t v = status_[1];
          status_[1] &= ~0x01;  // clears FH
          updateIRQ();
          return v;
        }
        case 2: {
          uint8_t v = status_[2] & ~0x60;
          const int c = mb_.cycleInLine();
          if (c >= 172) v |= 0x20;                                 // HR (horizontal border/retrace)
          if (mb_.currentLine() >= activeLines()) v |= 0x40;       // VR
          return v | 0x0C;
        }
        case 7: {
          const uint8_t v = status_[7];
          cmdReadColor();
          return v;
        }
        case 9: return status_[9] | 0xFE;
        default: return s < 10 ? status_[s] : 0xFF;
      }
    }
    default: return 0xFF;
  }
}

void VDP::writePort(uint8_t port, uint8_t v) {
  switch (port & 3) {
    case 0:
      secondByte_ = false;
      writeVram(v);
      break;
    case 1:
      if (!secondByte_) {
        latch_ = v;
        secondByte_ = true;
        // TMS: the first byte already changes the low part of the address
        address_ = (address_ & ~0xFF) | v;
      } else {
        secondByte_ = false;
        if (v & 0x80) {
          writeRegister(version_ == VdpVersion::TMS9918 ? (v & 7) : (v & 0x3F), latch_);
        } else {
          address_ = (address_ & 0x1C000) | latch_ | ((v & 0x3F) << 8);
          if (!(v & 0x40)) {   // read: prefetches the first byte
            readBuffer_ = vram_[cpuAddress(address_) & vramMask_];
            address_ = (address_ + 1) & (version_ == VdpVersion::TMS9918 ? 0x3FFF : 0x1FFFF);
          }
        }
      }
      break;
    case 2:   // palette
      if (version_ == VdpVersion::TMS9918) break;
      if (!paletteLatch_) {
        paletteByte_ = v;
        paletteLatch_ = true;
      } else {
        paletteLatch_ = false;
        const int i = regs_[16] & 0x0F;
        palette_[i] = ((v & 7) << 8) | (paletteByte_ & 0x77);
        computePalette(i);
        regs_[16] = (i + 1) & 0x0F;
      }
      break;
    case 3: {   // indirect register (R17)
      if (version_ == VdpVersion::TMS9918) break;
      const int r = regs_[17] & 0x3F;
      if (r != 17) writeRegister(r, v);
      if (!(regs_[17] & 0x80)) regs_[17] = (regs_[17] & 0x80) | ((r + 1) & 0x3F);
      break;
    }
  }
}

void VDP::writeRegister(int r, uint8_t v) {
  if (version_ == VdpVersion::TMS9918) {
    regs_[r & 7] = v & TMS_MASK[r & 7];
    if (r == 0 || r == 1) updateIRQ();
    return;
  }
  if (r >= 47) return;
  if (version_ == VdpVersion::V9938 && r >= 25 && r <= 27) return;
  v &= V9938_MASK[r];
  regs_[r] = v;
  switch (r) {
    case 0:
    case 1: updateIRQ(); break;
    case 14: address_ = (address_ & 0x3FFF) | ((uint32_t)(v & 7) << 14); break;
    case 16: paletteLatch_ = false; break;
    case 44: if (cmd_.active) cmdWriteColor(); break;
    case 46: startCommand(v); break;
    default: break;
  }
}

// ---------------------------------------------------------------- frame / lines
void VDP::beginFrame(Frame* q, bool draw) {
  frame_ = q;
  draw_ = draw && q;
  if (q) {
    q->lines = activeLines();
    q->text80 = mode() == T2;
  }
  // TEXT2 blinking (R13: on / off time in units of 10 frames)
  if (++blinkCount_ >= ((blinkOn_ ? (regs_[13] >> 4) : (regs_[13] & 0x0F)) * 10)) {
    blinkCount_ = 0;
    if ((regs_[13] >> 4) && (regs_[13] & 0x0F)) blinkOn_ = !blinkOn_;
    else blinkOn_ = (regs_[13] >> 4) != 0;
  }
}

void VDP::startVblank() {
  status_[0] |= 0x80;
  status_[2] |= 0x40;
  updateIRQ();
  if (frame_) frame_->border = backdropColor();
}

void VDP::endFrame() { status_[2] &= ~0x40; }

uint16_t VDP::backdropColor() const {
  const int m = mode();
  if (m == G7) return tables->g7[regs_[7]];
  if (m == G5) return rgbPalette_[regs_[7] & 3];
  return rgbPalette_[regs_[7] & 0x0F];
}

void VDP::line(int l) {
  // Line interrupt (V9938): line (R19 - R23)
  if (version_ != VdpVersion::TMS9918 && ((regs_[19] - regs_[23]) & 0xFF) == l) {
    status_[1] |= 0x01;
    updateIRQ();
  }
  if (!draw_ || l >= Frame::MAX_LINES) {
    // Not drawing (skipped frame): evaluates the sprites only for collisions
    if (regs_[1] & 0x40) sprites(l);
    return;
  }
  bool wide = false;
  uint16_t* out = frame_->pix[l];
  drawLine(l, out, wide);
  frame_->wide[l] = wide;
}

uint16_t VDP::yjk(int y, int j, int k) const {
  int r = y + j, g = y + k, b = (5 * y - 2 * j - k) / 4;
  if (r < 0) r = 0; else if (r > 31) r = 31;
  if (g < 0) g = 0; else if (g > 31) g = 31;
  if (b < 0) b = 0; else if (b > 31) b = 31;
  return swap16((uint16_t)((r << 11) | (g << 6) | (g >> 4 << 5) | b));
}

void VDP::drawLine(int l, uint16_t* out, bool& wide) {
  const int m = mode();
  wide = (m == T2 || m == G5 || m == G6);
  const uint16_t bg0 = backdropColor();
  const int width = wide ? 512 : 256;

  if (!(regs_[1] & 0x40)) {   // screen off (BL = 0)
    for (int i = 0; i < width; i++) out[i] = bg0;
    return;
  }

  sprites(l);

  const uint8_t* vr = vram_;
  const uint32_t vm = vramMask_;
  const uint16_t* pal = rgbPalette_;
  auto color = [&](int c) -> uint16_t { return c ? pal[c] : bg0; };
  const bool tp = regs_[8] & 0x20;   // TP: color 0 comes from the palette (not transparent)
  auto colorB = [&](int c) -> uint16_t { return (c || tp) ? pal[c] : bg0; };
  const int row = (l + regs_[23]) & 0xFF;

  switch (m) {
    case T1: {
      const uint32_t nameAddr = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 40;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint16_t fg = color(regs_[7] >> 4), bg = color(regs_[7] & 0x0F);
      int x = 0;
      for (; x < 8; x++) out[x] = bg0;
      for (int c = 0; c < 40; c++) {
        const uint8_t p = vr[(pg + vr[(nameAddr + c) & vm] * 8 + (row & 7)) & vm];
        for (int b = 0; b < 6; b++) out[x++] = (p & (0x80 >> b)) ? fg : bg;
      }
      for (; x < 256; x++) out[x] = bg0;
      return;   // TEXT has no sprites
    }
    case T2: {
      const uint32_t nameAddr = ((regs_[2] & 0x7C) << 10) + (row >> 3) * 80;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint32_t colorBase = ((regs_[10] & 7) << 14) | ((regs_[3] & 0xF8) << 6);
      const uint16_t fg = color(regs_[7] >> 4), bg = color(regs_[7] & 0x0F);
      const uint16_t fgP = color(regs_[12] >> 4), bgP = color(regs_[12] & 0x0F);
      int x = 0;
      for (; x < 16; x++) out[x] = bg0;
      for (int c = 0; c < 80; c++) {
        const uint32_t ia = (nameAddr + c) & vm;
        const uint8_t p = vr[(pg + vr[ia] * 8 + (row & 7)) & vm];
        bool blink = false;
        if (blinkOn_) {
          const uint32_t idx = (row >> 3) * 80 + c;
          blink = vr[(colorBase + (idx >> 3)) & vm] & (0x80 >> (idx & 7));
        }
        const uint16_t f = blink ? fgP : fg, g = blink ? bgP : bg;
        for (int b = 0; b < 6; b++) out[x++] = (p & (0x80 >> b)) ? f : g;
      }
      for (; x < 512; x++) out[x] = bg0;
      return;
    }
    case MC: {
      const uint32_t nameAddr = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nameAddr + c) & vm];
        const uint8_t p = vr[(pg + ch * 8 + ((row >> 3) & 3) * 2 + ((row >> 2) & 1)) & vm];
        const uint16_t a = color(p >> 4), b = color(p & 0x0F);
        uint16_t* o = out + c * 8;
        o[0] = o[1] = o[2] = o[3] = a;
        o[4] = o[5] = o[6] = o[7] = b;
      }
      break;
    }
    case G1: {
      const uint32_t nameAddr = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pg = (regs_[4] & 0x3F) << 11;
      const uint32_t ct = ((regs_[10] & 7) << 14) | (regs_[3] << 6);
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nameAddr + c) & vm];
        const uint8_t p = vr[(pg + ch * 8 + (row & 7)) & vm];
        const uint8_t k = vr[(ct + (ch >> 3)) & vm];
        const uint16_t f = color(k >> 4), g = color(k & 0x0F);
        uint16_t* o = out + c * 8;
        for (int b = 0; b < 8; b++) o[b] = (p & (0x80 >> b)) ? f : g;
      }
      break;
    }
    case G2:
    case G3: {
      const uint32_t nameAddr = ((regs_[2] & 0x7F) << 10) + (row >> 3) * 32;
      const uint32_t pgBase = (regs_[4] & 0x3C) << 11;
      const uint32_t pgMask = ((regs_[4] & 3) << 11) | 0x7FF;
      const uint32_t ctBase = ((regs_[10] & 7) << 14) | ((regs_[3] & 0x80) << 6);
      const uint32_t ctMask = ((regs_[3] & 0x7F) << 6) | 0x3F;
      const uint32_t terco = (row >> 6) << 11;
      for (int c = 0; c < 32; c++) {
        const uint8_t ch = vr[(nameAddr + c) & vm];
        const uint32_t idx = terco | (ch << 3) | (row & 7);
        const uint8_t p = vr[(pgBase | (idx & pgMask)) & vm];
        const uint8_t k = vr[(ctBase | (idx & ctMask)) & vm];
        const uint16_t f = color(k >> 4), g = color(k & 0x0F);
        uint16_t* o = out + c * 8;
        for (int b = 0; b < 8; b++) o[b] = (p & (0x80 >> b)) ? f : g;
      }
      break;
    }
    case G4: {
      const uint8_t* s = vr + ((((regs_[2] & 0x60) << 10) + row * 128) & vm);
      for (int i = 0; i < 128; i++) {
        const uint8_t b = s[i];
        out[i * 2] = colorB(b >> 4);
        out[i * 2 + 1] = colorB(b & 0x0F);
      }
      break;
    }
    case G5: {
      const uint8_t* s = vr + ((((regs_[2] & 0x60) << 10) + row * 128) & vm);
      const uint16_t f5 = rgbPalette_[regs_[7] & 3];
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
        out[i * 4] = colorB(a >> 4);
        out[i * 4 + 1] = colorB(a & 0x0F);
        out[i * 4 + 2] = colorB(b >> 4);
        out[i * 4 + 3] = colorB(b & 0x0F);
      }
      break;
    }
    case G7: {
      const uint32_t base = (((regs_[2] & 0x20) << 10) + row * 128) & 0xFFFF;
      const uint8_t* b0 = vr + base;
      const uint8_t* b1 = vr + 0x10000 + base;
      const bool yjkOn = version_ == VdpVersion::V9958 && (regs_[25] & 0x08);
      if (!yjkOn) {
        const uint16_t* g7 = tables->g7;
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
            if (yae && (p[n] & 0x08)) out[i * 4 + n] = colorB(p[n] >> 4);
            else out[i * 4 + n] = yjk(p[n] >> 3, j, k);
          }
        }
      }
      break;
    }
  }

  // Sprites over the background
  if (!sprLine_) return;
  if (m == G7) {
    for (int x = 0; x < 256; x++)
      if (sprColor_[x]) out[x] = tables->spriteG7[(sprColor_[x] - 1) & 0x0F];
  } else if (m == G5) {
    for (int x = 0; x < 256; x++) {
      if (!sprColor_[x]) continue;
      const int c = sprColor_[x] - 1;
      out[x * 2] = pal[(c >> 2) & 3];
      out[x * 2 + 1] = pal[c & 3];
    }
  } else if (m == G6) {
    for (int x = 0; x < 256; x++)
      if (sprColor_[x]) out[x * 2] = out[x * 2 + 1] = pal[(sprColor_[x] - 1) & 0x0F];
  } else {
    for (int x = 0; x < 256; x++)
      if (sprColor_[x]) out[x] = pal[(sprColor_[x] - 1) & 0x0F];
  }
}

// ---------------------------------------------------------------- sprites
void VDP::sprites(int l) {
  sprLine_ = false;
  const int m = mode();
  if (m == T1 || m == T2) return;
  if (version_ != VdpVersion::TMS9918 && (regs_[8] & 0x02)) return;   // SPD: sprites disabled
  if (m <= G2) spritesMode1(l);
  else spritesMode2(l);
}

void VDP::spritesMode1(int l) {
  const uint32_t sat = version_ == VdpVersion::TMS9918 ? ((regs_[5] & 0x7F) << 7)
                                                     : ((((uint32_t)regs_[11] & 3) << 15) | ((regs_[5] & 0x7F) << 7));
  const uint32_t spg = (regs_[6] & 0x3F) << 11;
  const int size = (regs_[1] & 0x02) ? 16 : 8;
  const int mag = (regs_[1] & 0x01) ? 1 : 0;
  const int alt = size << mag;
  const int spriteLine = (l + (version_ == VdpVersion::TMS9918 ? 0 : regs_[23])) & 0xFF;
  int visible = 0;
  bool usado[256];
  bool limpo = false;

  for (int n = 0; n < 32; n++) {
    const uint8_t* a = vram_ + ((sat + n * 4) & vramMask_);
    const int y = a[0];
    if (y == 208) break;
    const int dy = (spriteLine - y - 1) & 0xFF;
    if (dy >= alt) continue;
    if (++visible > 4) {
      if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | 0x40 | n;
      break;
    }
    if (!limpo) {
      memset(sprColor_, 0, sizeof(sprColor_));
      memset(usado, 0, sizeof(usado));
      limpo = true;
    }
    int x = a[1];
    const uint8_t color = a[3];
    if (color & 0x80) x -= 32;
    const int pat = size == 16 ? (a[2] & 0xFC) : a[2];
    const int r = dy >> mag;
    uint16_t bits = vram_[(spg + pat * 8 + r) & vramMask_] << 8;
    if (size == 16) bits |= vram_[(spg + pat * 8 + r + 16) & vramMask_];
    const int width = size << mag;
    for (int i = 0; i < width; i++) {
      const int px = x + i;
      if (px < 0 || px > 255) continue;
      if (!(bits & (0x8000 >> (i >> mag)))) continue;
      if (usado[px]) {
        status_[0] |= 0x20;   // collision
        continue;
      }
      usado[px] = true;
      if (color & 0x0F) {
        sprColor_[px] = (color & 0x0F) + 1;
        sprLine_ = true;
      }
    }
  }
  if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | (visible > 4 ? 4 : 31);
}

void VDP::spritesMode2(int l) {
  const uint32_t sat = (((uint32_t)regs_[11] & 3) << 15) | ((regs_[5] & 0xFC) << 7);
  const uint32_t sct = sat - 512;
  const uint32_t spg = (regs_[6] & 0x3F) << 11;
  const int size = (regs_[1] & 0x02) ? 16 : 8;
  const int mag = (regs_[1] & 0x01) ? 1 : 0;
  const int alt = size << mag;
  const int spriteLine = (l + regs_[23]) & 0xFF;
  const bool tp = regs_[8] & 0x20;
  int visible = 0;
  uint8_t owner[256];   // 0 = free, 1 = normal sprite, 2 = CC
  bool limpo = false;

  for (int n = 0; n < 32; n++) {
    const uint8_t* a = vram_ + ((sat + n * 4) & vramMask_);
    const int y = a[0];
    if (y == 216) break;
    const int dy = (spriteLine - y - 1) & 0xFF;
    if (dy >= alt) continue;
    if (++visible > 8) {
      if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | 0x40 | n;
      break;
    }
    if (!limpo) {
      memset(sprColor_, 0, sizeof(sprColor_));
      memset(owner, 0, sizeof(owner));
      limpo = true;
    }
    const int r = dy >> mag;
    const uint8_t color = vram_[(sct + n * 16 + r) & vramMask_];
    const bool cc = color & 0x40, ic = color & 0x20;
    int x = a[1];
    if (color & 0x80) x -= 32;
    const int pat = size == 16 ? (a[2] & 0xFC) : a[2];
    uint16_t bits = vram_[(spg + pat * 8 + r) & vramMask_] << 8;
    if (size == 16) bits |= vram_[(spg + pat * 8 + r + 16) & vramMask_];
    const int c = color & 0x0F;
    const int width = size << mag;
    for (int i = 0; i < width; i++) {
      const int px = x + i;
      if (px < 0 || px > 255) continue;
      if (!(bits & (0x8000 >> (i >> mag)))) continue;
      if (cc) {
        // CC: ORs the color with the lower numbered sprite on the same line
        if (owner[px]) {
          const int cur = sprColor_[px] ? sprColor_[px] - 1 : 0;
          sprColor_[px] = (cur | c) + 1;
          sprLine_ = true;
        }
        continue;
      }
      if (owner[px]) {
        if (!ic) status_[0] |= 0x20;
        continue;
      }
      owner[px] = 1;
      if (c || tp) {
        sprColor_[px] = c + 1;
        sprLine_ = true;
      }
    }
  }
  if (!(status_[0] & 0x40)) status_[0] = (status_[0] & 0xE0) | (visible > 8 ? 8 : 31);
}

}  // namespace msx
