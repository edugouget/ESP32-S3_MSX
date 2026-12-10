// VDPCmd.cpp - motor de comandos do V9938/V9958 (equivalente ao VDPCmdEngine do openMSX).
// Os comandos terminam na hora (sem o tempo real do VDP), menos os que trocam dados com a
// CPU (HMMC, LMMC, LMCM), que andam um pixel/byte a cada acesso da CPU, como no VDP real.
#include "VDP.h"

namespace msx {

namespace {
enum Modo { T1, T2, MC, G1, G2, G3, G4, G5, G6, G7 };
enum Op { STOP = 0, POINT = 4, PSET = 5, SRCH = 6, LINE = 7, LMMV = 8, LMMM = 9, LMCM = 10,
          LMMC = 11, HMMV = 12, HMMM = 13, YMMM = 14, HMMC = 15 };
}  // namespace

uint32_t VDP::endPixel(int x, int y) const {
  const int m = modo();
  uint32_t a;
  switch (m) {
    case G4: a = (y & 1023) * 128 + ((x & 255) >> 1); return a & 0x1FFFF;
    case G5: a = (y & 1023) * 128 + ((x & 511) >> 2); return a & 0x1FFFF;
    case G6: a = (y & 511) * 256 + ((x & 511) >> 1); break;
    default: a = (y & 511) * 256 + (x & 255); break;
  }
  if (m == G6 || m == G7) a = ((a & 1) << 16) | ((a >> 1) & 0xFFFF);
  return a & 0x1FFFF;
}

uint8_t VDP::lerPixel(int x, int y) const {
  const uint8_t b = vram_[endPixel(x, y) & vramMask_];
  switch (cmd_.ppb) {
    case 2: return (x & 1) ? (b & 0x0F) : (b >> 4);
    case 4: return (b >> (6 - 2 * (x & 3))) & 3;
    default: return b;
  }
}

void VDP::escreverPixel(int x, int y, uint8_t c, uint8_t logop) {
  uint8_t mascara, desloc;
  switch (cmd_.ppb) {
    case 2: desloc = (x & 1) ? 0 : 4; mascara = 0x0F; break;
    case 4: desloc = 6 - 2 * (x & 3); mascara = 0x03; break;
    default: desloc = 0; mascara = 0xFF; break;
  }
  c &= mascara;
  if ((logop & 0x08) && c == 0) return;   // operações "T": cor 0 não é escrita
  uint8_t& b = vram_[endPixel(x, y) & vramMask_];
  const uint8_t d = (b >> desloc) & mascara;
  uint8_t r;
  switch (logop & 0x07) {
    case 0: r = c; break;          // IMP
    case 1: r = c & d; break;      // AND
    case 2: r = c | d; break;      // OR
    case 3: r = c ^ d; break;      // EOR
    case 4: r = ~c; break;         // NOT
    default: r = d; break;
  }
  b = (b & ~(mascara << desloc)) | ((r & mascara) << desloc);
}

uint8_t VDP::lerByte(int x, int y) const { return vram_[endPixel(x, y) & vramMask_]; }
void VDP::escreverByte(int x, int y, uint8_t v) { vram_[endPixel(x, y) & vramMask_] = v; }

void VDP::terminarComando() {
  cmd_.ativo = false;
  status_[2] &= ~0x81;   // CE = 0, TR = 0
  // Registradores atualizados como no VDP real (alguns programas continuam de onde parou)
  regs_[34] = cmd_.sy & 0xFF; regs_[35] = (cmd_.sy >> 8) & 0x03;
  regs_[38] = cmd_.dy & 0xFF; regs_[39] = (cmd_.dy >> 8) & 0x03;
  regs_[42] = 0; regs_[43] = 0;
}

void VDP::iniciarComando(uint8_t v) {
  Cmd& c = cmd_;
  const int m = modo();
  switch (m) {
    case G4: c.largura = 256; c.ppb = 2; break;
    case G5: c.largura = 512; c.ppb = 4; break;
    case G6: c.largura = 512; c.ppb = 2; break;
    default: c.largura = 256; c.ppb = 1; break;   // G7 e modos não bitmap
  }
  c.op = v >> 4;
  c.logop = v & 0x0F;
  c.sx = regs_[32] | ((regs_[33] & 1) << 8);
  c.sy = regs_[34] | ((regs_[35] & 3) << 8);
  c.dx = regs_[36] | ((regs_[37] & 1) << 8);
  c.dy = regs_[38] | ((regs_[39] & 3) << 8);
  c.nx = regs_[40] | ((regs_[41] & 1) << 8);
  c.ny = regs_[42] | ((regs_[43] & 3) << 8);
  c.dix = (regs_[45] & 0x04) ? -1 : 1;
  c.diy = (regs_[45] & 0x08) ? -1 : 1;
  const uint8_t clr = regs_[44];
  c.ativo = false;
  status_[2] &= ~0x81;

  auto limitarNx = [&](int x0, int nx) {
    if (nx == 0) nx = c.largura;
    const int max = c.dix > 0 ? c.largura - x0 : x0 + 1;
    return nx > max ? max : nx;
  };
  if (c.ny == 0) c.ny = 1024;

  switch (c.op) {
    case STOP:
      return;
    case POINT:
      status_[7] = lerPixel(c.sx, c.sy);
      return;
    case PSET:
      escreverPixel(c.dx, c.dy, clr, c.logop);
      return;
    case SRCH: {
      const uint8_t alvo = clr & (c.ppb == 1 ? 0xFF : c.ppb == 2 ? 0x0F : 0x03);
      const bool eq = regs_[45] & 0x02;
      int x = c.sx;
      status_[2] &= ~0x10;
      while (x >= 0 && x < c.largura) {
        if ((lerPixel(x, c.sy) == alvo) != eq) {
          status_[2] |= 0x10;   // BD: achou
          break;
        }
        x += c.dix;
      }
      status_[8] = x & 0xFF;
      status_[9] = ((x >> 8) & 1) | 0xFE;
      return;
    }
    case LINE: {
      const int maj = regs_[40] | ((regs_[41] & 1) << 8);
      const int min = regs_[42] | ((regs_[43] & 3) << 8);
      const bool eixoY = regs_[45] & 0x01;
      int x = c.dx, y = c.dy;
      int acc = (maj - 1) >> 1;
      for (int i = 0; i <= maj; i++) {
        escreverPixel(x, y, clr, c.logop);
        if (eixoY) y += c.diy; else x += c.dix;
        acc -= min;
        if (acc < 0) {
          acc += maj;
          if (eixoY) x += c.dix; else y += c.diy;
        }
        if (x < 0 || x >= c.largura) break;
      }
      c.dy = y & 1023;
      c.sy = regs_[34] | ((regs_[35] & 3) << 8);
      terminarComando();
      return;
    }
    case LMMV: {
      const int nx = limitarNx(c.dx, c.nx);
      for (int r = 0; r < c.ny; r++) {
        for (int i = 0, x = c.dx; i < nx; i++, x += c.dix) escreverPixel(x, c.dy, clr, c.logop);
        c.dy = (c.dy + c.diy) & 1023;
      }
      terminarComando();
      return;
    }
    case LMMM: {
      int nx = limitarNx(c.dx, c.nx);
      const int nx2 = limitarNx(c.sx, c.nx);
      if (nx2 < nx) nx = nx2;
      for (int r = 0; r < c.ny; r++) {
        for (int i = 0, xs = c.sx, xd = c.dx; i < nx; i++, xs += c.dix, xd += c.dix)
          escreverPixel(xd, c.dy, lerPixel(xs, c.sy), c.logop);
        c.sy = (c.sy + c.diy) & 1023;
        c.dy = (c.dy + c.diy) & 1023;
      }
      terminarComando();
      return;
    }
    case HMMV: {
      const int nx = limitarNx(c.dx, c.nx) / c.ppb;
      for (int r = 0; r < c.ny; r++) {
        for (int i = 0, x = c.dx; i < nx; i++, x += c.dix * c.ppb) escreverByte(x, c.dy, clr);
        c.dy = (c.dy + c.diy) & 1023;
      }
      terminarComando();
      return;
    }
    case HMMM: {
      int nx = limitarNx(c.dx, c.nx);
      const int nx2 = limitarNx(c.sx, c.nx);
      if (nx2 < nx) nx = nx2;
      nx /= c.ppb;
      for (int r = 0; r < c.ny; r++) {
        for (int i = 0, xs = c.sx, xd = c.dx; i < nx; i++, xs += c.dix * c.ppb, xd += c.dix * c.ppb)
          escreverByte(xd, c.dy, lerByte(xs, c.sy));
        c.sy = (c.sy + c.diy) & 1023;
        c.dy = (c.dy + c.diy) & 1023;
      }
      terminarComando();
      return;
    }
    case YMMM: {
      const int nx = (c.dix > 0 ? c.largura - c.dx : c.dx + 1) / c.ppb;
      for (int r = 0; r < c.ny; r++) {
        for (int i = 0, x = c.dx; i < nx; i++, x += c.dix * c.ppb) escreverByte(x, c.dy, lerByte(x, c.sy));
        c.sy = (c.sy + c.diy) & 1023;
        c.dy = (c.dy + c.diy) & 1023;
      }
      terminarComando();
      return;
    }
    case LMCM:
    case LMMC:
    case HMMC: {
      // Comandos com a CPU: andam a cada leitura de S7 / escrita em R44
      const bool h = c.op == HMMC;
      const int x0 = c.op == LMCM ? c.sx : c.dx;
      int nx = limitarNx(x0, c.nx);
      if (h) nx = nx / c.ppb ? nx / c.ppb : 1;
      c.nx = nx;
      c.n = nx;
      c.cx = x0;
      c.cy = c.op == LMCM ? c.sy : c.dy;
      c.ativo = true;
      status_[2] |= 0x01;   // CE
      if (c.op == LMCM) {
        status_[7] = lerPixel(c.cx, c.cy);
        status_[2] |= 0x80;   // TR: dado pronto
      } else {
        cmdEscreverCor();     // o primeiro dado já está em R44
      }
      return;
    }
    default:
      return;
  }
}

void VDP::avancarBloco() {
  Cmd& c = cmd_;
  const int passo = c.op == HMMC ? c.ppb : 1;
  c.cx += c.dix * passo;
  if (--c.n > 0) return;
  c.n = c.nx;
  c.cx = c.op == LMCM ? c.sx : c.dx;
  c.cy = (c.cy + c.diy) & 1023;
  if (c.op == LMCM) c.sy = c.cy; else c.dy = c.cy;
  if (--c.ny <= 0) terminarComando();
}

void VDP::cmdEscreverCor() {
  Cmd& c = cmd_;
  if (!c.ativo || (c.op != HMMC && c.op != LMMC)) return;
  if (c.op == HMMC) escreverByte(c.cx, c.cy, regs_[44]);
  else escreverPixel(c.cx, c.cy, regs_[44], c.logop);
  avancarBloco();
  if (c.ativo) status_[2] |= 0x80;   // TR: pronto para o próximo
}

void VDP::cmdLerCor() {
  Cmd& c = cmd_;
  if (!c.ativo || c.op != LMCM) return;
  avancarBloco();
  if (c.ativo) {
    status_[7] = lerPixel(c.cx, c.cy);
    status_[2] |= 0x80;
  }
}

}  // namespace msx
