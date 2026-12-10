#pragma once
/*
  Z80.h - CPU Z80 do MSX (equivalente ao MSXCPU/CPUCore do openMSX, simplificado).

  - Todas as instruções documentadas e as não documentadas usadas pelos jogos (IXh/IXl,
    SLL, DDCB com cópia no registrador, flags X/Y).
  - Contagem de ciclos com o ciclo de espera M1 do MSX (+1 ciclo por busca de opcode).
  - Interrupção por nível (o VDP mantém a linha /INT ativa até o status ser lido).
*/
#include <stdint.h>

namespace msx {

class MSXMotherBoard;

class Z80 {
 public:
  explicit Z80(MSXMotherBoard& mb);
  void reset();

  // Executa até consumir 'ciclos' (pode passar um pouco). Devolve os ciclos executados.
  int run(int ciclos);

  void setIRQ(bool ativa) { irq_ = ativa; }
  uint16_t pc() const { return pc_.w; }
  int restante() const { return ciclos_; }   // ciclos que faltam no run() atual

 private:
  union Par {
    uint16_t w;
    struct { uint8_t l, h; } b;   // Xtensa é little-endian
  };

  MSXMotherBoard& mb_;
  Par af_, bc_, de_, hl_, ix_, iy_, sp_, pc_;
  uint16_t af2_, bc2_, de2_, hl2_;
  uint16_t wz_;          // MEMPTR (flags X/Y do BIT n,(HL))
  uint8_t i_, r_, r7_;   // r7_ = bit 7 do R (não muda com o incremento)
  bool iff1_, iff2_, halt_, eiAtraso_, irq_;
  uint8_t im_;
  int ciclos_;           // ciclos que faltam no run() atual

  // Acesso à memória e às portas (MSXMotherBoard)
  inline uint8_t rd(uint16_t a);
  inline void wr(uint16_t a, uint8_t v);
  inline uint8_t in(uint16_t p);
  inline void out(uint16_t p, uint8_t v);

  inline uint8_t busca();          // busca de opcode (M1): R++ e ciclo de espera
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
  void interrupcao();
};

}  // namespace msx
