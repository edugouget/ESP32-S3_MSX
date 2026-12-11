#pragma once
/*
  MSXMotherBoard.h - The MSX motherboard (equivalent to openMSX's MSXMotherBoard/MSXCPUInterface):
  primary and secondary slots, I/O ports, PPI (keyboard), RTC, PSG and the per-line timing of
  the VDP.

  The slot layout comes from the MachineConfig (read from the files in /openmsx/machines, like
  the openMSX machine XML files): each part (ROM, RAM, disk interface or IDE interface) states
  its primary/secondary slot. A slot is expanded if any part uses the "p-s" form.
  Example (C-BIOS machines):
    slot 0   : main BIOS (0x0000) [+ C-BIOS logo at 0x8000]
    slot 1   : cartridge 1
    slot 2   : cartridge 2
    slot 3-0 : SUB-ROM (MSX2/2+)
    slot 3-1 : disk interface (ROM + WD2793)
    slot 3-2 : RAM with memory mapper
*/
#include <stdint.h>
#include <string.h>

#include "Devices.h"
#include "Sound.h"
#include "VDP.h"
#include "Z80.h"

namespace msx {

enum class Model : uint8_t { MSX1, MSX2, MSX2P };

enum class PartType : uint8_t { ROM, RAM, DISK, IDE };

struct Part {
  PartType type = PartType::ROM;
  uint8_t ps = 0, ss = 0;      // primary and secondary slot
  uint16_t base = 0;           // ROM: address where it starts (multiple of 8 KB)
  RomImage rom;               // ROM, or the ROM of the disk/IDE interface
  uint32_t ramKb = 0;          // RAM (memory mapper)
  FdcStyle fdc = FdcStyle::PHILIPS;
};

struct MachineConfig {
  static constexpr int MAX_PARTS = 12;
  Model model = Model::MSX2;
  Part parts[MAX_PARTS];
  int nParts = 0;
  bool expanded[4] = {false, false, false, false};
  uint8_t cartSlot[2][2] = {{1, 0}, {2, 0}};   // {primary, secondary} of cartridges 1 and 2 (0xFF: none)
};

class MSXMotherBoard {
 public:
  static constexpr int CYCLES_PER_LINE = 228;   // 3.579545 MHz / 15.7 kHz

  explicit MSXMotherBoard(MachineConfig& cfg);   // takes ownership of the config ROMs
  ~MSXMotherBoard();
  bool ok() const;
  void reset();
  Model model() const { return model_; }

  // Cartridges (n = 0 or 1) and disks (drive 0 = A:, 1 = B:)
  void insertCartridge(int n, RomImage rom, RomType type);
  void ejectCartridge(int n);
  Cartridge* cartridge(int n) { return cart_[n]; }
  bool hasDiskInterface() const { return disk_ != nullptr; }
  bool insertDisk(int drive, const char* path);
  void ejectDisk(int drive);
  const char* diskName(int drive) const;
  bool hasCartridgeSlot(int n) const { return cartSlot_[n][0] != 0xFF; }
  // IDE interface (Sunrise): n = 0 master, 1 slave
  bool hasIde() const { return ide_ != nullptr; }
  bool insertHd(int n, const char* path) { return ide_ && ide_->insert(n, path); }
  void ejectHd(int n) { if (ide_) ide_->eject(n); }
  const char* hdName(int n) const { return ide_ ? ide_->name(n) : ""; }

  // RTC RP5C01 memory (MSX2 and up): 4 blocks of 13 nibbles. Blocks 2 and 3 are the battery
  // backed CMOS with the BIOS settings (SET SCREEN, SET BEEP, SET TITLE...). The emulator saves
  // them on the card so they survive a restart.
  static constexpr int RTC_BYTES = 4 * 13;
  bool hasRtc() const { return model_ != Model::MSX1; }
  void getRtc(uint8_t* out) const { memcpy(out, rtc_, RTC_BYTES); }
  void setRtc(const uint8_t* in) {
    for (int i = 0; i < RTC_BYTES; i++) (&rtc_[0][0])[i] = in[i] & 0x0F;
  }
  bool rtcChanged() const { return rtcChanged_; }   // written by the MSX since clearRtcChanged()
  void clearRtcChanged() { rtcChanged_ = false; }

  // A whole frame (262 or 313 lines). audio = nullptr: no sound.
  void runFrame(Frame* q, bool draw, int16_t* audio, int samples, uint32_t rate);
  bool pal() const { return vdp_.linesPerFrame() == 313; }

  // Keyboard (11 x 8 matrix, bit 0 = key pressed) and joysticks (bit 1 = pressed:
  // 0 up, 1 down, 2 left, 3 right, 4 button A, 5 button B)
  void setMatrix(const uint8_t m[11]);
  void setJoystick(int port, uint8_t state) { joy_[port & 1] = state; }
  bool capsLed() const { return !(ppiC_ & 0x40); }

  // ---- used by the CPU and the devices
  inline uint8_t memRead(uint16_t a) {
    if (__builtin_expect(a == 0xFFFF, 0) && expanded_[primary_ >> 6]) return ~secondary_[primary_ >> 6];
    const uint8_t* p = rd_[a >> 13];
    return p ? p[a & 0x1FFF] : dev_[a >> 13]->read(a);
  }
  inline void memWrite(uint16_t a, uint8_t v) {
    if (__builtin_expect(a == 0xFFFF, 0) && expanded_[primary_ >> 6]) {
      secondary_[primary_ >> 6] = v;
      remap();
      return;
    }
    uint8_t* p = wr_[a >> 13];
    if (p) p[a & 0x1FFF] = v;
    else dev_[a >> 13]->write(a, v);
  }
  uint8_t ioRead(uint8_t port);
  void ioWrite(uint8_t port, uint8_t v);
  void remap();
  void cpuIRQ(bool active) { cpu_.setIRQ(active); }
  int cycleInLine() const;
  int currentLine() const { return line_; }
  VDP& vdp() { return vdp_; }

 private:
  Model model_;
  Z80 cpu_;
  VDP vdp_;
  AY8910 psg_;
  PlainRom roms_[4][4];   // fixed ROMs of each slot (several parts per slot)
  RamMapper* ram_ = nullptr;
  Cartridge* cart_[2] = {nullptr, nullptr};
  uint8_t cartSlot_[2][2] = {{1, 0}, {2, 0}};
  DiskInterface* disk_ = nullptr;
  SunriseIde* ide_ = nullptr;
  Device empty_;
  RomImage ownRoms_[MachineConfig::MAX_PARTS];
  bool hasRom_ = false;

  Device* slot_[4][4];
  bool expanded_[4] = {false, false, false, false};
  uint8_t primary_ = 0;
  uint8_t secondary_[4] = {};
  const uint8_t* rd_[8];
  uint8_t* wr_[8];
  Device* dev_[8];

  // PPI
  uint8_t ppiC_ = 0;
  uint8_t matrix_[11];
  uint8_t joy_[2] = {0, 0};
  // RTC RP5C01
  uint8_t rtcReg_ = 0, rtcMode_ = 0;
  uint8_t rtc_[4][13] = {};
  bool rtcChanged_ = false;
  uint8_t f4_ = 0;

  int line_ = 0;
  int carry_ = 0;
  uint32_t cycles_ = 0;
  int32_t* mix_ = nullptr;
  int mixSize_ = 0;
  bool lastClick_ = false;

  uint8_t readRtc();
  void writeRtc(uint8_t v);
  void generateAudio(int16_t* audio, int n, uint32_t rate);
};

}  // namespace msx
