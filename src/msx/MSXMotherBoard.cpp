// MSXMotherBoard.cpp - slots, I/O, PPI, RTC and timing (see MSXMotherBoard.h)
#include "MSXMotherBoard.h"

#include <esp_heap_caps.h>
#include <string.h>

namespace msx {

namespace {
VdpVersion vdpVersionFor(Model m) {
  switch (m) {
    case Model::MSX1: return VdpVersion::TMS9918;
    case Model::MSX2: return VdpVersion::V9938;
    default: return VdpVersion::V9958;
  }
}
}  // namespace

MSXMotherBoard::MSXMotherBoard(MachineConfig& cfg)
    : model_(cfg.model), cpu_(*this), vdp_(*this, vdpVersionFor(cfg.model)) {
  for (int p = 0; p < 4; p++) {
    expanded_[p] = cfg.expanded[p];
    for (int s = 0; s < 4; s++) slot_[p][s] = &empty_;
  }
  for (int n = 0; n < 2; n++) {
    const bool noCart = cfg.cartSlot[n][0] == 0xFF;
    cartSlot_[n][0] = noCart ? 0xFF : cfg.cartSlot[n][0] & 3;
    cartSlot_[n][1] = cfg.cartSlot[n][1] & 3;
  }
  // The board takes ownership of the config ROMs
  for (int i = 0; i < cfg.nParts && i < MachineConfig::MAX_PARTS; i++) {
    Part& p = cfg.parts[i];
    const int ps = p.ps & 3, ss = expanded_[ps] ? (p.ss & 3) : 0;
    switch (p.type) {
      case PartType::ROM:
        if (!p.rom.valid()) break;
        ownRoms_[i] = p.rom;
        p.rom = RomImage();
        roms_[ps][ss].add(ownRoms_[i], p.base);
        slot_[ps][ss] = &roms_[ps][ss];
        hasRom_ = true;
        break;
      case PartType::RAM:
        if (ram_) break;   // a single RAM (the memory mapper one)
        ram_ = new RamMapper(p.ramKb ? p.ramKb : 64);
        slot_[ps][ss] = ram_;
        break;
      case PartType::DISK:
        if (disk_ || !p.rom.valid()) break;
        disk_ = new DiskInterface(p.rom, p.fdc, &cycles_);
        p.rom = RomImage();
        slot_[ps][ss] = disk_;
        break;
      case PartType::IDE:
        if (ide_ || !p.rom.valid()) break;
        ide_ = new SunriseIde(*this, p.rom);
        p.rom = RomImage();
        if (!ide_->ok()) {
          delete ide_;
          ide_ = nullptr;
          break;
        }
        slot_[ps][ss] = ide_;
        break;
    }
  }
  if (ok()) reset();
}

MSXMotherBoard::~MSXMotherBoard() {
  ejectCartridge(0);
  ejectCartridge(1);
  delete disk_;
  delete ide_;
  delete ram_;
  for (auto& r : ownRoms_) freeRom(r);
  heap_caps_free(mix_);
}

bool MSXMotherBoard::ok() const { return vdp_.ok() && ram_ && ram_->ok() && hasRom_; }

void MSXMotherBoard::reset() {
  primary_ = 0;
  memset(secondary_, 0, sizeof(secondary_));
  ppiC_ = 0x50;
  memset(matrix_, 0xFF, sizeof(matrix_));
  rtcReg_ = rtcMode_ = 0;
  f4_ = 0;
  ram_->reset();
  for (auto* c : cart_)
    if (c) c->reset();
  if (disk_) disk_->reset();
  if (ide_) ide_->reset();
  psg_.reset();
  vdp_.reset();
  cpu_.reset();
  carry_ = 0;
  remap();
}

void MSXMotherBoard::remap() {
  for (int p = 0; p < 4; p++) {
    const int ps = (primary_ >> (p * 2)) & 3;
    const int ss = expanded_[ps] ? (secondary_[ps] >> (p * 2)) & 3 : 0;
    Device* d = slot_[ps][ss];
    for (int b = p * 2; b < p * 2 + 2; b++) {
      dev_[b] = d;
      rd_[b] = d->readBlock(b);
      wr_[b] = d->writeBlock(b);
    }
  }
}

// ---------------------------------------------------------------- cartridges and disks
void MSXMotherBoard::insertCartridge(int n, RomImage rom, RomType type) {
  ejectCartridge(n);
  if (!hasCartridgeSlot(n)) {   // this machine has no such cartridge
    freeRom(rom);
    return;
  }
  cart_[n] = new Cartridge(*this, rom, type);
  slot_[cartSlot_[n][0]][expanded_[cartSlot_[n][0]] ? cartSlot_[n][1] : 0] = cart_[n];
  remap();
}

void MSXMotherBoard::ejectCartridge(int n) {
  if (!cart_[n]) return;
  slot_[cartSlot_[n][0]][expanded_[cartSlot_[n][0]] ? cartSlot_[n][1] : 0] = &empty_;
  remap();
  delete cart_[n];
  cart_[n] = nullptr;
}

bool MSXMotherBoard::insertDisk(int drive, const char* path) {
  return disk_ && disk_->insert(drive, path);
}

void MSXMotherBoard::ejectDisk(int drive) {
  if (disk_) disk_->eject(drive);
}

const char* MSXMotherBoard::diskName(int drive) const {
  return disk_ ? disk_->diskName(drive) : "";
}

void MSXMotherBoard::setMatrix(const uint8_t m[11]) { memcpy(matrix_, m, 11); }

// ---------------------------------------------------------------- I/O
int MSXMotherBoard::cycleInLine() const {
  int c = CYCLES_PER_LINE - cpu_.remaining();
  if (c < 0) c = 0;
  if (c >= CYCLES_PER_LINE) c = CYCLES_PER_LINE - 1;
  return c;
}

uint8_t MSXMotherBoard::ioRead(uint8_t port) {
  switch (port) {
    case 0x98: case 0x99:
      return vdp_.readPort(port);
    case 0x9A: case 0x9B:
      return model_ == Model::MSX1 ? 0xFF : vdp_.readPort(port);
    case 0xA2:
      if (psg_.currentRegister() == 14) {
        const int jp = (psg_.r(15) & 0x40) ? 1 : 0;
        return (uint8_t)((~joy_[jp] & 0x3F) | 0x40);
      }
      return psg_.read();
    case 0xA8: return primary_;
    case 0xA9: {
      const int line = ppiC_ & 0x0F;
      return line < 11 ? matrix_[line] : 0xFF;
    }
    case 0xAA: return ppiC_;
    case 0xB5: return model_ == Model::MSX1 ? 0xFF : readRtc();
    case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xD4:
      return disk_ && disk_->style() == FdcStyle::MICROSOL ? disk_->readIO(port - 0xD0) : 0xFF;
    case 0xF4: return model_ == Model::MSX2P ? f4_ : 0xFF;
    case 0xFC: case 0xFD: case 0xFE: case 0xFF:
      return model_ == Model::MSX1 ? 0xFF : ram_->readPort(port - 0xFC);
    default: return 0xFF;
  }
}

void MSXMotherBoard::ioWrite(uint8_t port, uint8_t v) {
  switch (port) {
    case 0x98: case 0x99:
      vdp_.writePort(port, v);
      break;
    case 0x9A: case 0x9B:
      if (model_ != Model::MSX1) vdp_.writePort(port, v);
      break;
    case 0xA0: psg_.address(v); break;
    case 0xA1: psg_.write(v); break;
    case 0xA8: primary_ = v; remap(); break;
    case 0xAA: ppiC_ = v; break;
    case 0xAB:   // set/reset of one bit of port C
      if (!(v & 0x80)) {
        const int nb = (v >> 1) & 7;
        if (v & 1) ppiC_ |= (1 << nb);
        else ppiC_ &= ~(1 << nb);
      }
      break;
    case 0xB4: rtcReg_ = v & 0x0F; break;
    case 0xB5: if (model_ != Model::MSX1) writeRtc(v); break;
    case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xD4:
      if (disk_ && disk_->style() == FdcStyle::MICROSOL) disk_->writeIO(port - 0xD0, v);
      break;
    case 0xF4: f4_ = v; break;
    case 0xFC: case 0xFD: case 0xFE: case 0xFF:
      ram_->writePort(port - 0xFC, v);
      remap();
      break;
    default: break;
  }
}

// ---------------------------------------------------------------- RTC RP5C01
uint8_t MSXMotherBoard::readRtc() {
  if (rtcReg_ == 13) return 0xF0 | rtcMode_;
  if (rtcReg_ > 13) return 0xFF;
  return 0xF0 | (rtc_[rtcMode_ & 3][rtcReg_] & 0x0F);
}

void MSXMotherBoard::writeRtc(uint8_t v) {
  v &= 0x0F;
  if (rtcReg_ == 13) rtcMode_ = v;
  else if (rtcReg_ < 13 && rtc_[rtcMode_ & 3][rtcReg_] != v) {
    rtc_[rtcMode_ & 3][rtcReg_] = v;
    rtcChanged_ = true;
  }
}

// ---------------------------------------------------------------- execution
void MSXMotherBoard::runFrame(Frame* q, bool draw, int16_t* audio, int samples, uint32_t rate) {
  vdp_.beginFrame(q, draw);
  const int total = vdp_.linesPerFrame();
  const int active = vdp_.activeLines();
  for (line_ = 0; line_ < total; line_++) {
    if (line_ < active) vdp_.line(line_);
    else if (line_ == active) vdp_.startVblank();
    const int target = CYCLES_PER_LINE + carry_;
    const int done = cpu_.run(target);
    carry_ = target - done;
    cycles_ += done;
  }
  vdp_.endFrame();
  if (audio && samples > 0) generateAudio(audio, samples, rate);
}

void MSXMotherBoard::generateAudio(int16_t* audio, int n, uint32_t rate) {
  if (mixSize_ < n) {
    heap_caps_free(mix_);
    mix_ = (int32_t*)heap_caps_malloc(n * sizeof(int32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    mixSize_ = mix_ ? n : 0;
    if (!mix_) return;
  }
  memset(mix_, 0, n * sizeof(int32_t));
  psg_.generate(mix_, n, rate);
  for (auto* c : cart_)
    if (c && c->scc()) c->scc()->generate(mix_, n, rate);
  // Key click (bit 7 of PPI port C)
  const bool click = ppiC_ & 0x80;
  if (click != lastClick_) {
    for (int i = 0; i < n && i < 8; i++) mix_[i] += click ? 3000 : -3000;
    lastClick_ = click;
  }
  for (int i = 0; i < n; i++) {
    int32_t s = mix_[i] - 6000;   // removes part of the PSG DC level
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    audio[i] = (int16_t)s;
  }
}

}  // namespace msx
