// Z80.cpp - núcleo Z80 (ver Z80.h)
#include "Z80.h"

#include "MSXMotherBoard.h"

namespace msx {

namespace {
constexpr uint8_t FC = 0x01, FN = 0x02, FP = 0x04, FX = 0x08, FH = 0x10, FY = 0x20, FZ = 0x40, FS = 0x80;
constexpr uint8_t FXY = FX | FY;

struct Tabelas {
  uint8_t sz[256];    // S, Z, X, Y do valor
  uint8_t szp[256];   // + paridade
  Tabelas() {
    for (int i = 0; i < 256; i++) {
      uint8_t f = (i & (FS | FXY)) | (i == 0 ? FZ : 0);
      sz[i] = f;
      int p = 0;
      for (int b = 0; b < 8; b++) p += (i >> b) & 1;
      szp[i] = f | ((p & 1) ? 0 : FP);
    }
  }
};
const Tabelas T;
}  // namespace

#undef A
#undef F
#undef B
#undef C
#undef D
#undef E
#undef H
#undef L
#define A  af_.b.h
#define F  af_.b.l
#define B  bc_.b.h
#define C  bc_.b.l
#define D  de_.b.h
#define E  de_.b.l
#define H  hl_.b.h
#define L  hl_.b.l

Z80::Z80(MSXMotherBoard& mb) : mb_(mb) { reset(); }

void Z80::reset() {
  af_.w = bc_.w = de_.w = hl_.w = ix_.w = iy_.w = 0xFFFF;
  af2_ = bc2_ = de2_ = hl2_ = 0xFFFF;
  sp_.w = 0xFFFF;
  pc_.w = 0;
  wz_ = 0;
  i_ = r_ = r7_ = 0;
  iff1_ = iff2_ = halt_ = eiAtraso_ = irq_ = false;
  im_ = 0;
  ciclos_ = 0;
}

inline uint8_t Z80::rd(uint16_t a) { return mb_.memRead(a); }
inline void Z80::wr(uint16_t a, uint8_t v) { mb_.memWrite(a, v); }
inline uint8_t Z80::in(uint16_t p) { return mb_.ioRead(p & 0xFF); }
inline void Z80::out(uint16_t p, uint8_t v) { mb_.ioWrite(p & 0xFF, v); }

inline uint8_t Z80::imm8() { return rd(pc_.w++); }
inline uint16_t Z80::imm16() { uint16_t v = rd(pc_.w); v |= rd(pc_.w + 1) << 8; pc_.w += 2; return v; }
inline uint16_t Z80::rd16(uint16_t a) { return rd(a) | (rd(a + 1) << 8); }
inline void Z80::wr16(uint16_t a, uint16_t v) { wr(a, v & 0xFF); wr(a + 1, v >> 8); }
inline void Z80::push(uint16_t v) { sp_.w -= 2; wr16(sp_.w, v); }
inline uint16_t Z80::pop() { uint16_t v = rd16(sp_.w); sp_.w += 2; return v; }

inline uint8_t Z80::busca() {
  r_++;
  ciclos_ -= 1;   // espera M1 do MSX
  return rd(pc_.w++);
}

uint8_t& Z80::reg(int k) {
  switch (k) {
    case 0: return B;
    case 1: return C;
    case 2: return D;
    case 3: return E;
    case 4: return H;
    case 5: return L;
    default: return A;
  }
}

bool Z80::cond(int c) const {
  const uint8_t f = af_.b.l;
  switch (c) {
    case 0: return !(f & FZ);
    case 1: return f & FZ;
    case 2: return !(f & FC);
    case 3: return f & FC;
    case 4: return !(f & FP);
    case 5: return f & FP;
    case 6: return !(f & FS);
    default: return f & FS;
  }
}

// ---------------------------------------------------------------- ALU
void Z80::add8(uint8_t v, uint8_t c) {
  const unsigned r = A + v + c;
  F = T.sz[r & 0xFF] | ((r >> 8) & FC) | ((A ^ v ^ r) & FH) | (((A ^ ~v) & (A ^ r) & 0x80) >> 5);
  A = r;
}
void Z80::sub8(uint8_t v, uint8_t c) {
  const unsigned r = A - v - c;
  F = T.sz[r & 0xFF] | FN | ((r >> 8) & FC) | ((A ^ v ^ r) & FH) | (((A ^ v) & (A ^ r) & 0x80) >> 5);
  A = r;
}
void Z80::cp8(uint8_t v) {
  const unsigned r = A - v;
  F = (T.sz[r & 0xFF] & ~FXY) | (v & FXY) | FN | ((r >> 8) & FC) | ((A ^ v ^ r) & FH) |
      (((A ^ v) & (A ^ r) & 0x80) >> 5);
}
void Z80::and8(uint8_t v) { A &= v; F = T.szp[A] | FH; }
void Z80::xor8(uint8_t v) { A ^= v; F = T.szp[A]; }
void Z80::or8(uint8_t v) { A |= v; F = T.szp[A]; }

void Z80::alu(int op, uint8_t v) {
  switch (op) {
    case 0: add8(v, 0); break;
    case 1: add8(v, F & FC); break;
    case 2: sub8(v, 0); break;
    case 3: sub8(v, F & FC); break;
    case 4: and8(v); break;
    case 5: xor8(v); break;
    case 6: or8(v); break;
    default: cp8(v); break;
  }
}

uint8_t Z80::inc8(uint8_t v) {
  const uint8_t r = v + 1;
  F = (F & FC) | T.sz[r] | ((r & 0x0F) == 0 ? FH : 0) | (r == 0x80 ? FP : 0);
  return r;
}
uint8_t Z80::dec8(uint8_t v) {
  const uint8_t r = v - 1;
  F = (F & FC) | FN | T.sz[r] | ((r & 0x0F) == 0x0F ? FH : 0) | (r == 0x7F ? FP : 0);
  return r;
}
uint16_t Z80::add16(uint16_t a, uint16_t b) {
  const uint32_t r = a + b;
  wz_ = a + 1;
  F = (F & (FS | FZ | FP)) | (((a ^ b ^ r) >> 8) & FH) | ((r >> 16) & FC) | ((r >> 8) & FXY);
  return r;
}
void Z80::adc16(uint16_t v) {
  const uint16_t h = hl_.w;
  const uint32_t r = h + v + (F & FC);
  wz_ = h + 1;
  F = ((r >> 8) & (FS | FXY)) | ((r >> 16) & FC) | (((h ^ v ^ r) >> 8) & FH) |
      ((((h ^ ~v) & (h ^ r)) & 0x8000) >> 13) | ((r & 0xFFFF) ? 0 : FZ);
  hl_.w = r;
}
void Z80::sbc16(uint16_t v) {
  const uint16_t h = hl_.w;
  const uint32_t r = h - v - (F & FC);
  wz_ = h + 1;
  F = FN | ((r >> 8) & (FS | FXY)) | ((r >> 16) & FC) | (((h ^ v ^ r) >> 8) & FH) |
      ((((h ^ v) & (h ^ r)) & 0x8000) >> 13) | ((r & 0xFFFF) ? 0 : FZ);
  hl_.w = r;
}

uint8_t Z80::rot(int op, uint8_t v) {
  uint8_t r, c;
  switch (op) {
    case 0: c = v >> 7; r = (v << 1) | c; break;                 // RLC
    case 1: c = v & 1; r = (v >> 1) | (c << 7); break;           // RRC
    case 2: c = v >> 7; r = (v << 1) | (F & FC); break;          // RL
    case 3: c = v & 1; r = (v >> 1) | ((F & FC) << 7); break;    // RR
    case 4: c = v >> 7; r = v << 1; break;                       // SLA
    case 5: c = v & 1; r = (v >> 1) | (v & 0x80); break;         // SRA
    case 6: c = v >> 7; r = (v << 1) | 1; break;                 // SLL (não documentada)
    default: c = v & 1; r = v >> 1; break;                       // SRL
  }
  F = T.szp[r] | c;
  return r;
}

// ---------------------------------------------------------------- execução
void Z80::interrupcao() {
  halt_ = false;
  iff1_ = iff2_ = false;
  r_++;
  push(pc_.w);
  if (im_ == 2) {
    pc_.w = rd16((i_ << 8) | 0xFF);   // barramento do MSX em 0xFF
    ciclos_ -= 19 + 2;
  } else {                            // IM 0 com 0xFF no barramento = RST 38h; IM 1
    pc_.w = 0x0038;
    ciclos_ -= 13 + 2;
  }
  wz_ = pc_.w;
}

int Z80::run(int ciclos) {
  ciclos_ = ciclos;
  while (ciclos_ > 0) {
    if (irq_ && iff1_ && !eiAtraso_) {
      interrupcao();
      continue;
    }
    eiAtraso_ = false;
    if (halt_) {
      // Parado: só queima ciclos até a próxima interrupção
      const int passos = (ciclos_ + 4) / 5;
      r_ += passos;
      ciclos_ -= passos * 5;
      break;
    }
    exec(busca());
  }
  return ciclos - ciclos_;
}

void Z80::exec(uint8_t op) {
  switch (op) {
    case 0x00: ciclos_ -= 4; break;                                         // NOP
    case 0x01: bc_.w = imm16(); ciclos_ -= 10; break;
    case 0x11: de_.w = imm16(); ciclos_ -= 10; break;
    case 0x21: hl_.w = imm16(); ciclos_ -= 10; break;
    case 0x31: sp_.w = imm16(); ciclos_ -= 10; break;
    case 0x02: wr(bc_.w, A); wz_ = ((bc_.w + 1) & 0xFF) | (A << 8); ciclos_ -= 7; break;
    case 0x12: wr(de_.w, A); wz_ = ((de_.w + 1) & 0xFF) | (A << 8); ciclos_ -= 7; break;
    case 0x0A: A = rd(bc_.w); wz_ = bc_.w + 1; ciclos_ -= 7; break;
    case 0x1A: A = rd(de_.w); wz_ = de_.w + 1; ciclos_ -= 7; break;
    case 0x03: bc_.w++; ciclos_ -= 6; break;
    case 0x13: de_.w++; ciclos_ -= 6; break;
    case 0x23: hl_.w++; ciclos_ -= 6; break;
    case 0x33: sp_.w++; ciclos_ -= 6; break;
    case 0x0B: bc_.w--; ciclos_ -= 6; break;
    case 0x1B: de_.w--; ciclos_ -= 6; break;
    case 0x2B: hl_.w--; ciclos_ -= 6; break;
    case 0x3B: sp_.w--; ciclos_ -= 6; break;
    case 0x09: hl_.w = add16(hl_.w, bc_.w); ciclos_ -= 11; break;
    case 0x19: hl_.w = add16(hl_.w, de_.w); ciclos_ -= 11; break;
    case 0x29: hl_.w = add16(hl_.w, hl_.w); ciclos_ -= 11; break;
    case 0x39: hl_.w = add16(hl_.w, sp_.w); ciclos_ -= 11; break;
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x3C: {
      uint8_t& r = reg(op >> 3);
      r = inc8(r);
      ciclos_ -= 4;
      break;
    }
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x3D: {
      uint8_t& r = reg(op >> 3);
      r = dec8(r);
      ciclos_ -= 4;
      break;
    }
    case 0x34: wr(hl_.w, inc8(rd(hl_.w))); ciclos_ -= 11; break;
    case 0x35: wr(hl_.w, dec8(rd(hl_.w))); ciclos_ -= 11; break;
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x3E:
      reg(op >> 3) = imm8();
      ciclos_ -= 7;
      break;
    case 0x36: wr(hl_.w, imm8()); ciclos_ -= 10; break;
    case 0x07: A = (A << 1) | (A >> 7); F = (F & (FS | FZ | FP)) | (A & (FXY | FC)); ciclos_ -= 4; break;
    case 0x0F: F = (F & (FS | FZ | FP)) | (A & FC); A = (A >> 1) | (A << 7); F |= A & FXY; ciclos_ -= 4; break;
    case 0x17: { const uint8_t r = (A << 1) | (F & FC); F = (F & (FS | FZ | FP)) | (A >> 7) | (r & FXY); A = r; ciclos_ -= 4; break; }
    case 0x1F: { const uint8_t r = (A >> 1) | (F << 7); F = (F & (FS | FZ | FP)) | (A & FC) | (r & FXY); A = r; ciclos_ -= 4; break; }
    case 0x08: { const uint16_t t = af_.w; af_.w = af2_; af2_ = t; ciclos_ -= 4; break; }
    case 0x10: {                                                             // DJNZ
      const int8_t d = (int8_t)imm8();
      if (--B) { pc_.w += d; wz_ = pc_.w; ciclos_ -= 13; } else ciclos_ -= 8;
      break;
    }
    case 0x18: { const int8_t d = (int8_t)imm8(); pc_.w += d; wz_ = pc_.w; ciclos_ -= 12; break; }
    case 0x20: case 0x28: case 0x30: case 0x38: {
      const int8_t d = (int8_t)imm8();
      if (cond((op >> 3) & 3)) { pc_.w += d; wz_ = pc_.w; ciclos_ -= 12; } else ciclos_ -= 7;
      break;
    }
    case 0x22: { const uint16_t a = imm16(); wr16(a, hl_.w); wz_ = a + 1; ciclos_ -= 16; break; }
    case 0x2A: { const uint16_t a = imm16(); hl_.w = rd16(a); wz_ = a + 1; ciclos_ -= 16; break; }
    case 0x32: { const uint16_t a = imm16(); wr(a, A); wz_ = ((a + 1) & 0xFF) | (A << 8); ciclos_ -= 13; break; }
    case 0x3A: { const uint16_t a = imm16(); A = rd(a); wz_ = a + 1; ciclos_ -= 13; break; }
    case 0x27: {                                                             // DAA
      const uint8_t a = A;
      uint8_t d = 0, c = F & FC, h;
      if ((F & FH) || (a & 0x0F) > 9) d = 0x06;
      if (c || a > 0x99) { d |= 0x60; c = FC; }
      if (F & FN) { h = ((F & FH) && (a & 0x0F) < 6) ? FH : 0; A = a - d; }
      else { h = ((a & 0x0F) > 9) ? FH : 0; A = a + d; }
      F = T.szp[A] | (F & FN) | c | h;
      ciclos_ -= 4;
      break;
    }
    case 0x2F: A = ~A; F = (F & (FS | FZ | FP | FC)) | FH | FN | (A & FXY); ciclos_ -= 4; break;
    case 0x37: F = (F & (FS | FZ | FP)) | FC | (A & FXY); ciclos_ -= 4; break;
    case 0x3F: F = ((F & (FS | FZ | FP | FC)) | ((F & FC) << 4) | (A & FXY)) ^ FC; ciclos_ -= 4; break;
    case 0x76: halt_ = true; ciclos_ -= 4; break;                            // HALT

    // ---- C0..FF
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8:
      if (cond((op >> 3) & 7)) { pc_.w = pop(); wz_ = pc_.w; ciclos_ -= 11; } else ciclos_ -= 5;
      break;
    case 0xC9: pc_.w = pop(); wz_ = pc_.w; ciclos_ -= 10; break;
    case 0xC1: bc_.w = pop(); ciclos_ -= 10; break;
    case 0xD1: de_.w = pop(); ciclos_ -= 10; break;
    case 0xE1: hl_.w = pop(); ciclos_ -= 10; break;
    case 0xF1: af_.w = pop(); ciclos_ -= 10; break;
    case 0xC5: push(bc_.w); ciclos_ -= 11; break;
    case 0xD5: push(de_.w); ciclos_ -= 11; break;
    case 0xE5: push(hl_.w); ciclos_ -= 11; break;
    case 0xF5: push(af_.w); ciclos_ -= 11; break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
      const uint16_t a = imm16();
      wz_ = a;
      if (cond((op >> 3) & 7)) pc_.w = a;
      ciclos_ -= 10;
      break;
    }
    case 0xC3: pc_.w = imm16(); wz_ = pc_.w; ciclos_ -= 10; break;
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
      const uint16_t a = imm16();
      wz_ = a;
      if (cond((op >> 3) & 7)) { push(pc_.w); pc_.w = a; ciclos_ -= 17; } else ciclos_ -= 10;
      break;
    }
    case 0xCD: { const uint16_t a = imm16(); push(pc_.w); pc_.w = a; wz_ = a; ciclos_ -= 17; break; }
    case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
      alu((op >> 3) & 7, imm8());
      ciclos_ -= 7;
      break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
      push(pc_.w);
      pc_.w = op & 0x38;
      wz_ = pc_.w;
      ciclos_ -= 11;
      break;
    case 0xCB: execCB(); break;
    case 0xED: execED(); break;
    case 0xDD: execIndex(ix_); break;
    case 0xFD: execIndex(iy_); break;
    case 0xD3: { const uint8_t n = imm8(); out(n | (A << 8), A); wz_ = ((n + 1) & 0xFF) | (A << 8); ciclos_ -= 11; break; }
    case 0xDB: { const uint8_t n = imm8(); wz_ = ((A << 8) | n) + 1; A = in(n | (A << 8)); ciclos_ -= 11; break; }
    case 0xD9: {                                                             // EXX
      uint16_t t;
      t = bc_.w; bc_.w = bc2_; bc2_ = t;
      t = de_.w; de_.w = de2_; de2_ = t;
      t = hl_.w; hl_.w = hl2_; hl2_ = t;
      ciclos_ -= 4;
      break;
    }
    case 0xE3: { const uint16_t t = rd16(sp_.w); wr16(sp_.w, hl_.w); hl_.w = t; wz_ = t; ciclos_ -= 19; break; }
    case 0xE9: pc_.w = hl_.w; ciclos_ -= 4; break;
    case 0xEB: { const uint16_t t = de_.w; de_.w = hl_.w; hl_.w = t; ciclos_ -= 4; break; }
    case 0xF3: iff1_ = iff2_ = false; ciclos_ -= 4; break;
    case 0xFB: iff1_ = iff2_ = true; eiAtraso_ = true; ciclos_ -= 4; break;
    case 0xF9: sp_.w = hl_.w; ciclos_ -= 6; break;

    default:
      if (op >= 0x40 && op < 0x80) {                                        // LD r,r'
        const int dst = (op >> 3) & 7, src = op & 7;
        if (src == 6) { reg(dst) = rd(hl_.w); ciclos_ -= 7; }
        else if (dst == 6) { wr(hl_.w, reg(src)); ciclos_ -= 7; }
        else { reg(dst) = reg(src); ciclos_ -= 4; }
      } else if (op >= 0x80 && op < 0xC0) {                                 // ALU A,r
        const int src = op & 7;
        if (src == 6) { alu((op >> 3) & 7, rd(hl_.w)); ciclos_ -= 7; }
        else { alu((op >> 3) & 7, reg(src)); ciclos_ -= 4; }
      } else {
        ciclos_ -= 4;
      }
      break;
  }
}

void Z80::execCB() {
  const uint8_t op = busca();
  const int k = op & 7, n = (op >> 3) & 7;
  if (k == 6) {
    const uint8_t v = rd(hl_.w);
    switch (op >> 6) {
      case 0: wr(hl_.w, rot(n, v)); ciclos_ -= 15; break;
      case 1:
        F = (F & FC) | FH | (T.sz[v & (1 << n)] & ~FXY) | ((v & (1 << n)) ? 0 : FP) | ((wz_ >> 8) & FXY);
        ciclos_ -= 12;
        break;
      case 2: wr(hl_.w, v & ~(1 << n)); ciclos_ -= 15; break;
      default: wr(hl_.w, v | (1 << n)); ciclos_ -= 15; break;
    }
    return;
  }
  uint8_t& r = reg(k);
  switch (op >> 6) {
    case 0: r = rot(n, r); break;
    case 1:
      F = (F & FC) | FH | (T.sz[r & (1 << n)] & ~FXY) | ((r & (1 << n)) ? 0 : FP) | (r & FXY);
      break;
    case 2: r &= ~(1 << n); break;
    default: r |= (1 << n); break;
  }
  ciclos_ -= 8;
}

void Z80::execED() {
  const uint8_t op = busca();
  switch (op) {
    case 0x40: case 0x48: case 0x50: case 0x58: case 0x60: case 0x68: case 0x70: case 0x78: {
      const uint8_t v = in(bc_.w);
      wz_ = bc_.w + 1;
      if (op != 0x70) reg((op >> 3) & 7) = v;   // 0x70 = IN F,(C): só flags
      F = (F & FC) | T.szp[v];
      ciclos_ -= 12;
      break;
    }
    case 0x41: case 0x49: case 0x51: case 0x59: case 0x61: case 0x69: case 0x71: case 0x79:
      out(bc_.w, op == 0x71 ? 0 : reg((op >> 3) & 7));
      wz_ = bc_.w + 1;
      ciclos_ -= 12;
      break;
    case 0x42: sbc16(bc_.w); ciclos_ -= 15; break;
    case 0x52: sbc16(de_.w); ciclos_ -= 15; break;
    case 0x62: sbc16(hl_.w); ciclos_ -= 15; break;
    case 0x72: sbc16(sp_.w); ciclos_ -= 15; break;
    case 0x4A: adc16(bc_.w); ciclos_ -= 15; break;
    case 0x5A: adc16(de_.w); ciclos_ -= 15; break;
    case 0x6A: adc16(hl_.w); ciclos_ -= 15; break;
    case 0x7A: adc16(sp_.w); ciclos_ -= 15; break;
    case 0x43: { const uint16_t a = imm16(); wr16(a, bc_.w); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x53: { const uint16_t a = imm16(); wr16(a, de_.w); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x63: { const uint16_t a = imm16(); wr16(a, hl_.w); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x73: { const uint16_t a = imm16(); wr16(a, sp_.w); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x4B: { const uint16_t a = imm16(); bc_.w = rd16(a); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x5B: { const uint16_t a = imm16(); de_.w = rd16(a); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x6B: { const uint16_t a = imm16(); hl_.w = rd16(a); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x7B: { const uint16_t a = imm16(); sp_.w = rd16(a); wz_ = a + 1; ciclos_ -= 20; break; }
    case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x64: case 0x6C: case 0x74: case 0x7C: {
      const uint8_t v = A;                                                    // NEG
      A = 0;
      sub8(v, 0);
      ciclos_ -= 8;
      break;
    }
    case 0x45: case 0x4D: case 0x55: case 0x5D: case 0x65: case 0x6D: case 0x75: case 0x7D:
      iff1_ = iff2_;                                                          // RETN / RETI
      pc_.w = pop();
      wz_ = pc_.w;
      ciclos_ -= 14;
      break;
    case 0x46: case 0x4E: case 0x66: case 0x6E: im_ = 0; ciclos_ -= 8; break;
    case 0x56: case 0x76: im_ = 1; ciclos_ -= 8; break;
    case 0x5E: case 0x7E: im_ = 2; ciclos_ -= 8; break;
    case 0x47: i_ = A; ciclos_ -= 9; break;
    case 0x4F: r_ = A; r7_ = A & 0x80; ciclos_ -= 9; break;
    case 0x57: A = i_; F = (F & FC) | T.sz[A] | (iff2_ ? FP : 0); ciclos_ -= 9; break;
    case 0x5F: A = (r_ & 0x7F) | r7_; F = (F & FC) | T.sz[A] | (iff2_ ? FP : 0); ciclos_ -= 9; break;
    case 0x67: {                                                             // RRD
      const uint8_t v = rd(hl_.w);
      wr(hl_.w, (A << 4) | (v >> 4));
      A = (A & 0xF0) | (v & 0x0F);
      F = (F & FC) | T.szp[A];
      wz_ = hl_.w + 1;
      ciclos_ -= 18;
      break;
    }
    case 0x6F: {                                                             // RLD
      const uint8_t v = rd(hl_.w);
      wr(hl_.w, (v << 4) | (A & 0x0F));
      A = (A & 0xF0) | (v >> 4);
      F = (F & FC) | T.szp[A];
      wz_ = hl_.w + 1;
      ciclos_ -= 18;
      break;
    }
    // ---- blocos
    case 0xA0: case 0xA8: case 0xB0: case 0xB8: {                           // LDI LDD LDIR LDDR
      const uint8_t v = rd(hl_.w);
      wr(de_.w, v);
      if (op & 0x08) { hl_.w--; de_.w--; } else { hl_.w++; de_.w++; }
      bc_.w--;
      const uint8_t n = v + A;
      F = (F & (FS | FZ | FC)) | (bc_.w ? FP : 0) | (n & FX) | ((n << 4) & FY);
      if ((op & 0x10) && bc_.w) { pc_.w -= 2; wz_ = pc_.w + 1; ciclos_ -= 21; } else ciclos_ -= 16;
      break;
    }
    case 0xA1: case 0xA9: case 0xB1: case 0xB9: {                           // CPI CPD CPIR CPDR
      const uint8_t v = rd(hl_.w);
      const uint8_t r = A - v;
      if (op & 0x08) { hl_.w--; wz_--; } else { hl_.w++; wz_++; }
      bc_.w--;
      F = (F & FC) | FN | (T.sz[r] & ~FXY) | ((A ^ v ^ r) & FH) | (bc_.w ? FP : 0);
      const uint8_t n = r - ((F & FH) ? 1 : 0);
      F |= (n & FX) | ((n << 4) & FY);
      if ((op & 0x10) && bc_.w && r) { pc_.w -= 2; wz_ = pc_.w + 1; ciclos_ -= 21; } else ciclos_ -= 16;
      break;
    }
    case 0xA2: case 0xAA: case 0xB2: case 0xBA: {                           // INI IND INIR INDR
      const uint8_t v = in(bc_.w);
      wr(hl_.w, v);
      const bool dec = op & 0x08;
      wz_ = dec ? bc_.w - 1 : bc_.w + 1;
      B--;
      hl_.w += dec ? -1 : 1;
      const unsigned k = v + (uint8_t)(C + (dec ? -1 : 1));
      F = T.sz[B] | ((v & 0x80) ? FN : 0) | (k > 255 ? (FH | FC) : 0) | (T.szp[(k & 7) ^ B] & FP);
      if ((op & 0x10) && B) { pc_.w -= 2; ciclos_ -= 21; } else ciclos_ -= 16;
      break;
    }
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: {                           // OUTI OUTD OTIR OTDR
      const uint8_t v = rd(hl_.w);
      B--;
      out(bc_.w, v);
      const bool dec = op & 0x08;
      hl_.w += dec ? -1 : 1;
      wz_ = dec ? bc_.w - 1 : bc_.w + 1;
      const unsigned k = v + L;
      F = T.sz[B] | ((v & 0x80) ? FN : 0) | (k > 255 ? (FH | FC) : 0) | (T.szp[(k & 7) ^ B] & FP);
      if ((op & 0x10) && B) { pc_.w -= 2; ciclos_ -= 21; } else ciclos_ -= 16;
      break;
    }
    default: ciclos_ -= 8; break;                                             // NOP de 2 bytes
  }
}

// DD / FD: HL vira IX/IY, H/L viram IXh/IXl e (HL) vira (IX+d)
void Z80::execIndex(Par& xy) {
  const uint8_t op = busca();
  switch (op) {
    case 0x09: xy.w = add16(xy.w, bc_.w); ciclos_ -= 15; return;
    case 0x19: xy.w = add16(xy.w, de_.w); ciclos_ -= 15; return;
    case 0x29: xy.w = add16(xy.w, xy.w); ciclos_ -= 15; return;
    case 0x39: xy.w = add16(xy.w, sp_.w); ciclos_ -= 15; return;
    case 0x21: xy.w = imm16(); ciclos_ -= 14; return;
    case 0x22: { const uint16_t a = imm16(); wr16(a, xy.w); wz_ = a + 1; ciclos_ -= 20; return; }
    case 0x2A: { const uint16_t a = imm16(); xy.w = rd16(a); wz_ = a + 1; ciclos_ -= 20; return; }
    case 0x23: xy.w++; ciclos_ -= 10; return;
    case 0x2B: xy.w--; ciclos_ -= 10; return;
    case 0x24: xy.b.h = inc8(xy.b.h); ciclos_ -= 8; return;
    case 0x25: xy.b.h = dec8(xy.b.h); ciclos_ -= 8; return;
    case 0x2C: xy.b.l = inc8(xy.b.l); ciclos_ -= 8; return;
    case 0x2D: xy.b.l = dec8(xy.b.l); ciclos_ -= 8; return;
    case 0x26: xy.b.h = imm8(); ciclos_ -= 11; return;
    case 0x2E: xy.b.l = imm8(); ciclos_ -= 11; return;
    case 0x34: { const uint16_t a = xy.w + (int8_t)imm8(); wz_ = a; wr(a, inc8(rd(a))); ciclos_ -= 23; return; }
    case 0x35: { const uint16_t a = xy.w + (int8_t)imm8(); wz_ = a; wr(a, dec8(rd(a))); ciclos_ -= 23; return; }
    case 0x36: { const uint16_t a = xy.w + (int8_t)imm8(); wz_ = a; wr(a, imm8()); ciclos_ -= 19; return; }
    case 0xCB: execIndexCB(xy); return;
    case 0xE1: xy.w = pop(); ciclos_ -= 14; return;
    case 0xE5: push(xy.w); ciclos_ -= 15; return;
    case 0xE3: { const uint16_t t = rd16(sp_.w); wr16(sp_.w, xy.w); xy.w = t; wz_ = t; ciclos_ -= 23; return; }
    case 0xE9: pc_.w = xy.w; ciclos_ -= 8; return;
    case 0xF9: sp_.w = xy.w; ciclos_ -= 10; return;
    case 0xDD: case 0xFD: case 0xED:
      // Prefixo repetido / ED depois de DD: o DD vale como NOP de 4 ciclos
      ciclos_ -= 4;
      pc_.w--;
      r_--;
      ciclos_ += 1;   // a busca será refeita (e contada) pelo laço principal
      return;
    default: break;
  }

  if (op >= 0x40 && op < 0xC0 && op != 0x76) {
    const int dst = (op >> 3) & 7, src = op & 7;
    const bool ld = op < 0x80;
    if (src == 6 || (ld && dst == 6)) {                                     // usa (IX+d)
      const uint16_t a = xy.w + (int8_t)imm8();
      wz_ = a;
      if (ld) {
        if (src == 6) reg(dst) = rd(a);
        else wr(a, reg(src));
      } else {
        alu(dst, rd(a));
      }
      ciclos_ -= 19;
      return;
    }
    // H/L -> IXh/IXl
    auto r = [&](int k) -> uint8_t& { return k == 4 ? xy.b.h : k == 5 ? xy.b.l : reg(k); };
    if (ld) r(dst) = r(src);
    else alu(dst, r(src));
    ciclos_ -= 8;
    return;
  }
  // Demais instruções: o prefixo não muda nada (4 ciclos a mais)
  ciclos_ -= 4;
  exec(op);
}

void Z80::execIndexCB(Par& xy) {
  const uint16_t a = xy.w + (int8_t)imm8();
  const uint8_t op = imm8();   // não é ciclo M1
  wz_ = a;
  const uint8_t v = rd(a);
  const int n = (op >> 3) & 7, k = op & 7;
  uint8_t r;
  switch (op >> 6) {
    case 0: r = rot(n, v); break;
    case 1:
      F = (F & FC) | FH | (T.sz[v & (1 << n)] & ~FXY) | ((v & (1 << n)) ? 0 : FP) | ((a >> 8) & FXY);
      ciclos_ -= 20;
      return;
    case 2: r = v & ~(1 << n); break;
    default: r = v | (1 << n); break;
  }
  wr(a, r);
  if (k != 6) reg(k) = r;   // não documentado: copia também no registrador
  ciclos_ -= 23;
}

}  // namespace msx
