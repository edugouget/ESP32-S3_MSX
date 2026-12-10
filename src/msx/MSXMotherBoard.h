#pragma once
/*
  MSXMotherBoard.h - A placa-mãe do MSX (equivalente ao MSXMotherBoard/MSXCPUInterface do
  openMSX): slots primários e secundários, portas de E/S, PPI (teclado), RTC, PSG e a
  temporização por linha do VDP.

  Mapa de slots (igual às máquinas C-BIOS do openMSX):
    slot 0   : BIOS principal (0x0000) [+ logo do C-BIOS em 0x8000]
    slot 1   : cartucho 1
    slot 2   : cartucho 2
    slot 3-0 : SUB-ROM (MSX2/2+)
    slot 3-1 : interface de disco (ROM + WD2793)
    slot 3-2 : RAM com memory mapper
*/
#include <stdint.h>

#include "Dispositivos.h"
#include "Som.h"
#include "VDP.h"
#include "Z80.h"

namespace msx {

enum class Modelo : uint8_t { MSX1, MSX2, MSX2P };

struct ConfigMaquina {
  Modelo modelo = Modelo::MSX2;
  ImagemRom principal;     // 32 KB
  ImagemRom logo;          // C-BIOS (opcional), em 0x8000 do slot 0
  ImagemRom sub;           // SUB-ROM (MSX2/2+)
  ImagemRom disco;         // ROM da interface de disco (opcional)
  EstiloFDC estiloFdc = EstiloFDC::PHILIPS;
  uint32_t ramKb = 256;
};

class MSXMotherBoard {
 public:
  static constexpr int CICLOS_LINHA = 228;   // 3.579545 MHz / 15.7 kHz

  explicit MSXMotherBoard(ConfigMaquina& cfg);   // fica dono das ROMs da config
  ~MSXMotherBoard();
  bool ok() const;
  void reset();
  Modelo modelo() const { return modelo_; }

  // Cartuchos (n = 0 ou 1) e discos (drive 0 = A:, 1 = B:)
  void inserirCartucho(int n, ImagemRom rom, TipoRom tipo);
  void ejetarCartucho(int n);
  Cartucho* cartucho(int n) { return cart_[n]; }
  bool temInterfaceDisco() const { return disco_ != nullptr; }
  bool inserirDisco(int drive, const char* caminho);
  void ejetarDisco(int drive);
  const char* nomeDisco(int drive) const;

  // Um quadro inteiro (262 ou 313 linhas). audio = nullptr: sem som.
  void executarQuadro(Quadro* q, bool desenhar, int16_t* audio, int amostras, uint32_t taxa);
  bool pal() const { return vdp_.linhasPorQuadro() == 313; }

  // Teclado (matriz 11 x 8, bit 0 = tecla apertada) e joysticks (bit 1 = apertado:
  // 0 cima, 1 baixo, 2 esquerda, 3 direita, 4 botão A, 5 botão B)
  void definirMatriz(const uint8_t m[11]);
  void definirJoystick(int porta, uint8_t estado) { joy_[porta & 1] = estado; }
  bool capsLed() const { return !(ppiC_ & 0x40); }

  // ---- usado pela CPU e pelos dispositivos
  inline uint8_t memRead(uint16_t a) {
    if (__builtin_expect(a == 0xFFFF, 0) && expandido_[primario_ >> 6]) return ~secundario_[primario_ >> 6];
    const uint8_t* p = rd_[a >> 13];
    return p ? p[a & 0x1FFF] : dev_[a >> 13]->read(a);
  }
  inline void memWrite(uint16_t a, uint8_t v) {
    if (__builtin_expect(a == 0xFFFF, 0) && expandido_[primario_ >> 6]) {
      secundario_[primario_ >> 6] = v;
      remap();
      return;
    }
    uint8_t* p = wr_[a >> 13];
    if (p) p[a & 0x1FFF] = v;
    else dev_[a >> 13]->write(a, v);
  }
  uint8_t ioRead(uint8_t porta);
  void ioWrite(uint8_t porta, uint8_t v);
  void remap();
  void cpuIRQ(bool ativa) { cpu_.setIRQ(ativa); }
  int cicloNaLinha() const;
  int linhaAtual() const { return linha_; }
  VDP& vdp() { return vdp_; }

 private:
  Modelo modelo_;
  Z80 cpu_;
  VDP vdp_;
  AY8910 psg_;
  RomSimples slot0_, sub_;
  RamMapper* ram_ = nullptr;
  Cartucho* cart_[2] = {nullptr, nullptr};
  InterfaceDisco* disco_ = nullptr;
  Dispositivo vazio_;
  ImagemRom romsProprias_[3];

  Dispositivo* slot_[4][4];
  bool expandido_[4] = {false, false, false, true};
  uint8_t primario_ = 0;
  uint8_t secundario_[4] = {};
  const uint8_t* rd_[8];
  uint8_t* wr_[8];
  Dispositivo* dev_[8];

  // PPI
  uint8_t ppiC_ = 0;
  uint8_t matriz_[11];
  uint8_t joy_[2] = {0, 0};
  // RTC RP5C01
  uint8_t rtcReg_ = 0, rtcModo_ = 0;
  uint8_t rtc_[4][13] = {};
  uint8_t f4_ = 0;

  int linha_ = 0;
  int sobra_ = 0;
  uint32_t ciclos_ = 0;
  int32_t* mix_ = nullptr;
  int tamMix_ = 0;
  bool cliqueAnterior_ = false;

  uint8_t lerRtc();
  void escreverRtc(uint8_t v);
  void gerarAudio(int16_t* audio, int n, uint32_t taxa);
};

}  // namespace msx
