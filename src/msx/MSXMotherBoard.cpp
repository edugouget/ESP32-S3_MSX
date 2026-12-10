// MSXMotherBoard.cpp - slots, E/S, PPI, RTC e temporização (ver MSXMotherBoard.h)
#include "MSXMotherBoard.h"

#include <esp_heap_caps.h>
#include <string.h>

namespace msx {

namespace {
VersaoVDP versaoDoModelo(Modelo m) {
  switch (m) {
    case Modelo::MSX1: return VersaoVDP::TMS9918;
    case Modelo::MSX2: return VersaoVDP::V9938;
    default: return VersaoVDP::V9958;
  }
}
}  // namespace

MSXMotherBoard::MSXMotherBoard(ConfigMaquina& cfg)
    : modelo_(cfg.modelo), cpu_(*this), vdp_(*this, versaoDoModelo(cfg.modelo)) {
  // A placa fica dona das ROMs fixas
  romsProprias_[0] = cfg.principal;
  romsProprias_[1] = cfg.logo;
  romsProprias_[2] = cfg.sub;
  cfg.principal = cfg.logo = cfg.sub = ImagemRom();

  slot0_.adicionar(romsProprias_[0], 0x0000);
  slot0_.adicionar(romsProprias_[1], 0x8000);
  sub_.adicionar(romsProprias_[2], 0x0000);
  ram_ = new RamMapper(cfg.modelo == Modelo::MSX1 ? 64 : cfg.ramKb);
  if (cfg.disco.valida()) {
    disco_ = new InterfaceDisco(cfg.disco, cfg.estiloFdc, &ciclos_);
    cfg.disco = ImagemRom();
  }

  for (int p = 0; p < 4; p++)
    for (int s = 0; s < 4; s++) slot_[p][s] = &vazio_;
  slot_[0][0] = &slot0_;
  if (romsProprias_[2].valida()) slot_[3][0] = &sub_;
  if (disco_) slot_[3][1] = disco_;
  slot_[3][2] = ram_;
  reset();
}

MSXMotherBoard::~MSXMotherBoard() {
  ejetarCartucho(0);
  ejetarCartucho(1);
  delete disco_;
  delete ram_;
  for (auto& r : romsProprias_) liberarRom(r);
  heap_caps_free(mix_);
}

bool MSXMotherBoard::ok() const { return vdp_.ok() && ram_ && ram_->ok() && romsProprias_[0].valida(); }

void MSXMotherBoard::reset() {
  primario_ = 0;
  memset(secundario_, 0, sizeof(secundario_));
  ppiC_ = 0x50;
  memset(matriz_, 0xFF, sizeof(matriz_));
  rtcReg_ = rtcModo_ = 0;
  f4_ = 0;
  ram_->reset();
  for (auto* c : cart_)
    if (c) c->reset();
  if (disco_) disco_->reset();
  psg_.reset();
  vdp_.reset();
  cpu_.reset();
  sobra_ = 0;
  remap();
}

void MSXMotherBoard::remap() {
  for (int p = 0; p < 4; p++) {
    const int ps = (primario_ >> (p * 2)) & 3;
    const int ss = expandido_[ps] ? (secundario_[ps] >> (p * 2)) & 3 : 0;
    Dispositivo* d = slot_[ps][ss];
    for (int b = p * 2; b < p * 2 + 2; b++) {
      dev_[b] = d;
      rd_[b] = d->blocoLeitura(b);
      wr_[b] = d->blocoEscrita(b);
    }
  }
}

// ---------------------------------------------------------------- cartuchos e discos
void MSXMotherBoard::inserirCartucho(int n, ImagemRom rom, TipoRom tipo) {
  ejetarCartucho(n);
  cart_[n] = new Cartucho(*this, rom, tipo);
  slot_[1 + n][0] = cart_[n];
  remap();
}

void MSXMotherBoard::ejetarCartucho(int n) {
  if (!cart_[n]) return;
  slot_[1 + n][0] = &vazio_;
  remap();
  delete cart_[n];
  cart_[n] = nullptr;
}

bool MSXMotherBoard::inserirDisco(int drive, const char* caminho) {
  return disco_ && disco_->fdc().inserir(drive, caminho);
}

void MSXMotherBoard::ejetarDisco(int drive) {
  if (disco_) disco_->fdc().ejetar(drive);
}

const char* MSXMotherBoard::nomeDisco(int drive) const {
  return disco_ && disco_->fdc().temDisco(drive) ? disco_->fdc().nomeDisco(drive) : "";
}

void MSXMotherBoard::definirMatriz(const uint8_t m[11]) { memcpy(matriz_, m, 11); }

// ---------------------------------------------------------------- E/S
int MSXMotherBoard::cicloNaLinha() const {
  int c = CICLOS_LINHA - cpu_.restante();
  if (c < 0) c = 0;
  if (c >= CICLOS_LINHA) c = CICLOS_LINHA - 1;
  return c;
}

uint8_t MSXMotherBoard::ioRead(uint8_t porta) {
  switch (porta) {
    case 0x98: case 0x99:
      return vdp_.lerPorta(porta);
    case 0x9A: case 0x9B:
      return modelo_ == Modelo::MSX1 ? 0xFF : vdp_.lerPorta(porta);
    case 0xA2:
      if (psg_.registradorAtual() == 14) {
        const int jp = (psg_.r(15) & 0x40) ? 1 : 0;
        return (uint8_t)((~joy_[jp] & 0x3F) | 0x40);
      }
      return psg_.ler();
    case 0xA8: return primario_;
    case 0xA9: {
      const int linha = ppiC_ & 0x0F;
      return linha < 11 ? matriz_[linha] : 0xFF;
    }
    case 0xAA: return ppiC_;
    case 0xB5: return modelo_ == Modelo::MSX1 ? 0xFF : lerRtc();
    case 0xF4: return modelo_ == Modelo::MSX2P ? f4_ : 0xFF;
    case 0xFC: case 0xFD: case 0xFE: case 0xFF:
      return modelo_ == Modelo::MSX1 ? 0xFF : ram_->lerPorta(porta - 0xFC);
    default: return 0xFF;
  }
}

void MSXMotherBoard::ioWrite(uint8_t porta, uint8_t v) {
  switch (porta) {
    case 0x98: case 0x99:
      vdp_.escreverPorta(porta, v);
      break;
    case 0x9A: case 0x9B:
      if (modelo_ != Modelo::MSX1) vdp_.escreverPorta(porta, v);
      break;
    case 0xA0: psg_.endereco(v); break;
    case 0xA1: psg_.escrever(v); break;
    case 0xA8: primario_ = v; remap(); break;
    case 0xAA: ppiC_ = v; break;
    case 0xAB:   // set/reset de um bit da porta C
      if (!(v & 0x80)) {
        const int nb = (v >> 1) & 7;
        if (v & 1) ppiC_ |= (1 << nb);
        else ppiC_ &= ~(1 << nb);
      }
      break;
    case 0xB4: rtcReg_ = v & 0x0F; break;
    case 0xB5: if (modelo_ != Modelo::MSX1) escreverRtc(v); break;
    case 0xF4: f4_ = v; break;
    case 0xFC: case 0xFD: case 0xFE: case 0xFF:
      ram_->escreverPorta(porta - 0xFC, v);
      remap();
      break;
    default: break;
  }
}

// ---------------------------------------------------------------- RTC RP5C01
uint8_t MSXMotherBoard::lerRtc() {
  if (rtcReg_ == 13) return 0xF0 | rtcModo_;
  if (rtcReg_ > 13) return 0xFF;
  return 0xF0 | (rtc_[rtcModo_ & 3][rtcReg_] & 0x0F);
}

void MSXMotherBoard::escreverRtc(uint8_t v) {
  v &= 0x0F;
  if (rtcReg_ == 13) rtcModo_ = v;
  else if (rtcReg_ < 13) rtc_[rtcModo_ & 3][rtcReg_] = v;
}

// ---------------------------------------------------------------- execução
void MSXMotherBoard::executarQuadro(Quadro* q, bool desenhar, int16_t* audio, int amostras, uint32_t taxa) {
  vdp_.iniciarQuadro(q, desenhar);
  const int total = vdp_.linhasPorQuadro();
  const int ativas = vdp_.linhasAtivas();
  for (linha_ = 0; linha_ < total; linha_++) {
    if (linha_ < ativas) vdp_.linha(linha_);
    else if (linha_ == ativas) vdp_.inicioVblank();
    const int alvo = CICLOS_LINHA + sobra_;
    const int feitos = cpu_.run(alvo);
    sobra_ = alvo - feitos;
    ciclos_ += feitos;
  }
  vdp_.fimQuadro();
  if (audio && amostras > 0) gerarAudio(audio, amostras, taxa);
}

void MSXMotherBoard::gerarAudio(int16_t* audio, int n, uint32_t taxa) {
  if (tamMix_ < n) {
    heap_caps_free(mix_);
    mix_ = (int32_t*)heap_caps_malloc(n * sizeof(int32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    tamMix_ = mix_ ? n : 0;
    if (!mix_) return;
  }
  memset(mix_, 0, n * sizeof(int32_t));
  psg_.gerar(mix_, n, taxa);
  for (auto* c : cart_)
    if (c && c->scc()) c->scc()->gerar(mix_, n, taxa);
  // Clique das teclas (bit 7 da porta C do PPI)
  const bool clique = ppiC_ & 0x80;
  if (clique != cliqueAnterior_) {
    for (int i = 0; i < n && i < 8; i++) mix_[i] += clique ? 3000 : -3000;
    cliqueAnterior_ = clique;
  }
  for (int i = 0; i < n; i++) {
    int32_t s = mix_[i] - 6000;   // tira parte do nível DC do PSG
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    audio[i] = (int16_t)s;
  }
}

}  // namespace msx
