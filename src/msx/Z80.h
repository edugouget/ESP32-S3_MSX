#pragma once
/*
  Z80.h - The MSX Z80 CPU (equivalent to openMSX's MSXCPU/CPUCore, simplified).

  - All documented instructions and the undocumented ones used by games (IXh/IXl,
    SLL, DDCB with copy to a register, X/Y flags).
  - Cycle counting with the MSX M1 wait state (+1 cycle per opcode fetch).
  - Level-triggered interrupt (the VDP keeps /INT active until the status is read).
*/
#include <stdint.h>

namespace msx {

class MSXMotherBoard;

class Z80 {
 public:
  explicit Z80(MSXMotherBoard& mb);
  void reset();

  // Runs until 'cycles' are used (may go a little over). Returns the cycles executed.
  int run(int cycles);

  void setIRQ(bool active) { irq_ = active; }
  uint16_t pc() const { return pc_.w; }
  int remaining() const { return cycles_; }   // cycles left in the current run()

 private:
  union Par {
    uint16_t w;
    struct { uint8_t l, h; } b;   // Xtensa is little-endian
  };

  MSXMotherBoard& mb_;
  Par af_, bc_, de_, hl_, ix_, iy_, sp_, pc_;
  uint16_t af2_, bc2_, de2_, hl2_;
  uint16_t wz_;          // MEMPTR (X/Y flags of BIT n,(HL))
  uint8_t i_, r_, r7_;   // r7_ = bit 7 of R (not changed by the increment)
  bool iff1_, iff2_, halt_, eiDelay_, irq_;
  uint8_t im_;
  int cycles_;           // cycles left in the current run()

  // Memory and port access (MSXMotherBoard)
  inline uint8_t rd(uint16_t a);
  inline void wr(uint16_t a, uint8_t v);
  inline uint8_t in(uint16_t p);
  inline void out(uint16_t p, uint8_t v);

  inline uint8_t fetch();          // opcode fetch (M1): R++ and wait state
  inline uint8_t imm8();
  inline uint16_t imm16();
  inline uint16_t rd16(uint16_t a);
  inline void wr16(uint16_t a, uint16_t v);
  inline void push(uint16_t v);
  inline uint16_t pop();

  uint8_t& reg(int k);             // B C D E H L - A (k = 0..7, k != 6)
  bool cond(int c) const;

  // ALU
  void add8(uint8_t v, uint8_t c);
  void sub8(uint8_t v, uint8_t c);
  void cp8(uint8_t v);
  void and8(uint8_t v);
  void xor8(uint8_t v);
  void or8(uint8_t v);
  void alu(int op, uint8_t v);
  uint8_t inc8(uint8_t v);
  uint8_t dec8(uint8_t v);
  uint16_t add16(uint16_t a, uint16_t b);
  void adc16(uint16_t v);
  void sbc16(uint16_t v);
  uint8_t rot(int op, uint8_t v);  // RLC RRC RL RR SLA SRA SLL SRL

  void exec(uint8_t op);
  void execCB();
  void execED();
  void execIndex(Par& xy);
  void execIndexCB(Par& xy);
  void interrupt();
};

}  // namespace msx
