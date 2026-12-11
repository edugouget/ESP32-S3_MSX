#pragma once
/*
  Devices.h - What goes into the MSX slots (equivalent to openMSX's MSXDevice classes):
  plain ROM, RAM with memory mapper, cartridges with mappers (Konami, Konami SCC, ASCII8,
  ASCII16, MSX-DOS2...), the disk interfaces (WD2793 in Philips and National style, and the
  Panasonic TC8566AF) and the Sunrise IDE interface.

  For each 8 KB block (0..7), each device gives a direct pointer for reading and/or writing
  (fast access) or nullptr, and then the CPU calls read()/write().
*/
#include <stdint.h>
#include <stddef.h>

#include <FS.h>

namespace msx {

class MSXMotherBoard;
class SCC;

class Device {
 public:
  virtual ~Device() = default;
  virtual void reset() {}
  virtual const uint8_t* readBlock(int block) { (void)block; return nullptr; }
  virtual uint8_t* writeBlock(int block) { (void)block; return nullptr; }
  virtual uint8_t read(uint16_t a) { (void)a; return 0xFF; }
  virtual void write(uint16_t a, uint8_t v) { (void)a; (void)v; }
};

// ROM image in PSRAM (the owner frees it with freeRom)
struct RomImage {
  uint8_t* data = nullptr;
  uint32_t size = 0;
  bool valid() const { return data && size; }
};
void freeRom(RomImage& r);

// Fixed ROM from 'base' on (e.g. BIOS at 0x0000, SUB-ROM at 0x0000, logo at 0x8000)
class PlainRom : public Device {
 public:
  void add(const RomImage& rom, uint16_t base);   // several parts in the same slot
  const uint8_t* readBlock(int b) override { return blocks_[b]; }
 private:
  const uint8_t* blocks_[8] = {};
};

// RAM with memory mapper (ports FC..FF)
class RamMapper : public Device {
 public:
  explicit RamMapper(uint32_t kb);
  ~RamMapper() override;
  bool ok() const { return ram_ != nullptr; }
  void reset() override;
  const uint8_t* readBlock(int b) override { return ptr(b); }
  uint8_t* writeBlock(int b) override { return ptr(b); }
  uint8_t readPort(int page) const { return seg_[page] | (uint8_t)~mask_; }
  void writePort(int page, uint8_t v) { seg_[page] = v & mask_; }
 private:
  uint8_t* ram_ = nullptr;
  uint8_t seg_[4];
  uint8_t mask_;
  uint8_t* ptr(int b) { return ram_ + (uint32_t)seg_[b >> 1] * 0x4000 + (b & 1) * 0x2000; }
};

// ---------------------------------------------------------------- cartridges
// MSXDOS2: the MSX-DOS 2 cartridge (like openMSX's RomMSXDOS2): only 4000..7FFF, 16 KB banks
enum class RomType : uint8_t { AUTO, PLAIN, KONAMI, KONAMI_SCC, ASCII8, ASCII16, GENERIC8, MSXDOS2 };
const char* romTypeName(RomType t);
RomType guessRomType(const uint8_t* d, uint32_t size);   // same as openMSX's RomFactory
RomType romTypeFromName(const char* fileName);              // "[KONAMI]", "[SCC]", "[ASCII8]", "DOS2"...

class Cartridge : public Device {
 public:
  Cartridge(MSXMotherBoard& mb, RomImage rom, RomType type);   // takes ownership of the ROM
  ~Cartridge() override;
  void reset() override;
  RomType type() const { return type_; }
  const uint8_t* readBlock(int b) override;
  uint8_t read(uint16_t a) override;
  void write(uint16_t a, uint8_t v) override;
  SCC* scc() { return scc_; }
 private:
  MSXMotherBoard& mb_;
  RomImage rom_;
  RomType type_;
  uint32_t nBanks8_;          // 8 KB banks
  uint32_t bank_[8];          // 8 KB bank in each block (PLAIN: offset / 8 KB)
  bool empty_[8];
  SCC* scc_ = nullptr;
  bool sccActive_ = false;
  uint8_t dos2Range_ = 0x60;   // MSXDOS2: byte 0x94 of the ROM (0x60: 6000..6FFF, 0x7F: 7FFE, 0x00: 7FF0)
  void initialBanks();
  void switchBank(int block, uint32_t bank);
};

// ---------------------------------------------------------------- disk
// PHILIPS / NATIONAL: WD2793 (registers at 7FF8 / 7F80). TC8566AF: the Panasonic controller
// (FS-A1WX/WSX, turboR), uPD765 compatible, with the ROM in 16 KB banks.
// MICROSOL: the Brazilian Microsol interface (WD2793 on I/O ports D0..D4, like openMSX's MicrosolFDC)
enum class FdcStyle : uint8_t { PHILIPS, NATIONAL, TC8566AF, MICROSOL };

// .DSK floppy disk image on the SD card (512 byte sectors, tracks of 9 or 8 sectors)
class DiskImage {
 public:
  bool insert(const char* path, char letter);
  void eject();
  bool ok() const { return ok_; }
  bool readOnly() const { return readOnly_; }
  uint8_t sides() const { return sides_; }
  uint8_t sectorsPerTrack() const { return spt_; }
  const char* name() const { return name_; }
  bool valid(int track, int side, int sector) const {
    return ok_ && track >= 0 && track < 86 && side >= 0 && side < sides_ && sector >= 1 && sector <= spt_;
  }
  bool read(int track, int side, int sector, uint8_t* buf);          // 512 bytes
  bool write(int track, int side, int sector, const uint8_t* buf);
  bool format(int track, int side, uint8_t filler);
  bool changed = true;   // disk inserted/ejected since the last query

 private:
  bool ok_ = false, readOnly_ = false;
  fs::File file_;
  uint8_t sides_ = 2, spt_ = 9;
  char name_[40] = "";
  long offset(int track, int side, int sector) const {
    return ((long)(track * sides_ + side) * spt_ + (sector - 1)) * 512L;
  }
};

// WD2793 controller + .DSK image on the SD card
class WD2793 {
 public:
  void reset();
  bool insert(int drive, const char* path) { return disk_[drive & 1].insert(path, 'A' + (drive & 1)); }
  void eject(int drive) { disk_[drive & 1].eject(); }
  bool hasDisk(int drive) const { return disk_[drive & 1].ok(); }
  const char* diskName(int drive) const { return disk_[drive & 1].name(); }

  uint8_t status();
  uint8_t track() const { return track_; }
  uint8_t sector() const { return sector_; }
  uint8_t data();
  void command(uint8_t v);
  void setTrack(uint8_t v) { track_ = v; }
  void setSector(uint8_t v) { sector_ = v; }
  void writeData(uint8_t v);
  bool irq() const { return irq_; }
  bool drq() const { return drq_; }
  void select(int drive, int side, bool motor) { drive_ = drive; side_ = side; motor_ = motor; }
  uint32_t* clock = nullptr;   // the board cycle counter (index pulse)

 private:
  using Disk = DiskImage;
  DiskImage disk_[2];
  int drive_ = 0, side_ = 0;
  bool motor_ = false;
  uint8_t st_ = 0, track_ = 0, sector_ = 1, data_ = 0, cmd_ = 0;
  uint8_t head_[2] = {0, 0};
  bool irq_ = false, drq_ = false, type1_ = true;
  uint8_t buf_[512];
  int pos_ = 0, bufSize_ = 0;
  enum { PH_NONE, PH_READ, PH_WRITE, PH_READ_ADDR, PH_WRITE_TRACK } phase_ = PH_NONE;

  Disk* current() { return (drive_ >= 0 && drive_ < 2 && disk_[drive_].ok()) ? &disk_[drive_] : nullptr; }
  bool readSector();
  bool writeSector();
  void formatTrack();
  void finish(uint8_t err);
};

// TC8566AF (port of openMSX's TC8566AF.cc, based on NLMSX by Frits Hilderink and blueMSX by
// Daniel Vik). Here the disk is read by sector (.DSK images), without emulating the raw track
// or the rotation timing: the data is ready at once (RQM always on).
class TC8566AF {
 public:
  void reset();
  bool insert(int drive, const char* path) { return disk_[drive & 1].insert(path, 'A' + (drive & 1)); }
  void eject(int drive) { disk_[drive & 1].eject(); }
  bool hasDisk(int drive) const { return disk_[drive & 1].ok(); }
  const char* diskName(int drive) const { return disk_[drive & 1].name(); }

  uint8_t readStatus() const;
  uint8_t readData();
  void writeData(uint8_t v);
  void writeControl0(uint8_t v);   // motors and drive select
  void writeControl1(uint8_t v);   // bit 0: Terminal Count
  bool diskChanged(int drive);

 private:
  enum class Cmd : uint8_t { UNKNOWN, READ_DATA, WRITE_DATA, READ_ID, FORMAT, SEEK, RECALIBRATE,
                             SENSE_INT, SPECIFY, SENSE_DRIVE };
  enum class Phase : uint8_t { IDLE, COMMAND, DATA, RESULT };
  DiskImage disk_[2];   // drives 0 and 1 (drives 2 and 3 do not exist)
  Cmd cmd_ = Cmd::UNKNOWN;
  Phase phase_ = Phase::IDLE;
  int step_ = 0;
  uint8_t drive_ = 0, side_ = 0;
  uint8_t main_ = 0, st0_ = 0, st1_ = 0, st2_ = 0, st3_ = 0;
  uint8_t cyl_ = 0, headAddr_ = 0, sector_ = 0, n_ = 0, endOfTrack_ = 0, formatSectors_ = 0, filler_ = 0;
  uint8_t specify_[2] = {0, 0};
  uint8_t track_[4] = {0, 0, 0, 0};   // head position of each drive
  uint8_t buf_[512];
  int pos_ = 0;

  DiskImage* disk() { return drive_ < 2 ? &disk_[drive_] : nullptr; }
  bool driveExists() const { return drive_ < 2; }
  void begin(uint8_t v);
  void phase1(uint8_t v);
  void parameter(uint8_t v);
  void startSector();
  void nextSector();
  void result();
  void endCommand();
  void seek(int drive, int target, bool recalibrate);
};

class DiskInterface : public Device {
 public:
  DiskInterface(RomImage rom, FdcStyle style, uint32_t* clock);   // takes ownership of the ROM
  ~DiskInterface() override;
  void reset() override;
  const uint8_t* readBlock(int b) override;
  uint8_t read(uint16_t a) override;
  void write(uint16_t a, uint8_t v) override;
  bool insert(int drive, const char* path);
  void eject(int drive);
  const char* diskName(int drive) const;
  FdcStyle style() const { return style_; }
  // Microsol: I/O ports D0..D4 (n = port - 0xD0)
  uint8_t readIO(int n);
  void writeIO(int n, uint8_t v);
 private:
  RomImage rom_;
  FdcStyle style_;
  WD2793 fdc_;
  TC8566AF tc_;
  uint8_t sideReg_ = 0, driveReg_ = 0;
  uint8_t bank_ = 0, bankMask_ = 0;   // TC8566AF: 16 KB bank visible at 4000..7FFF
  uint8_t readTc(uint16_t a);
  void writeTc(uint16_t a, uint8_t v);
};

// ---------------------------------------------------------------- IDE
// IDE/ATA hard disk in an image on the card (like openMSX's IDEHD + AbstractIDEDevice).
// Without an image, it answers like DummyIDEDevice (0x7F everywhere).
class IdeDisk {
 public:
  bool insert(const char* path);
  void eject();
  bool present() const { return ok_; }
  const char* name() const { return name_; }
  uint32_t sectors() const { return sectors_; }
  void reset();
  uint8_t readReg(int reg);               // 1..7 (0 and 14 are handled by the interface)
  void writeReg(int reg, uint8_t v);
  uint16_t readData();
  void writeData(uint16_t v);

 private:
  static constexpr uint8_t DRDY = 0x40, DSC = 0x10, DRQ = 0x08, ERR = 0x01;
  static constexpr uint8_t UNC = 0x40, IDNF = 0x10, ABORT = 0x04;
  fs::File file_;
  bool ok_ = false, readOnly_ = false;
  uint32_t sectors_ = 0;
  char name_[40] = "";
  uint8_t buf_[512];
  uint16_t idx_ = 0, left_ = 0;   // position in the buffer and bytes left in it
  uint32_t count_ = 0;          // bytes of the transfer after this buffer
  uint32_t transferLba_ = 0;
  bool reading_ = false, writing_ = false;
  uint8_t error_ = 0, sectorCount_ = 0, sector_ = 0, cylLow_ = 0, cylHigh_ = 0, head_ = 0, status_ = 0, feature_ = 0;

  void signature();
  void setError(uint8_t e);
  void execute(uint8_t cmd);
  void readNext();
  void identify();
};

// Sunrise IDE interface (like openMSX's SunriseIDE): flash ROM of up to 512 KB in 16 KB banks
// (4000..7FFF), control register at x104 (pages 0 and 1) and the IDE registers at 3C00..3EFF
// of every page when enabled (bit 0 of the control register).
class SunriseIde : public Device {
 public:
  SunriseIde(MSXMotherBoard& mb, RomImage rom);   // takes ownership of the ROM
  ~SunriseIde() override;
  bool ok() const { return rom_.data != nullptr; }
  void reset() override;
  const uint8_t* readBlock(int b) override;
  uint8_t read(uint16_t a) override;
  void write(uint16_t a, uint8_t v) override;
  bool insert(int n, const char* path) { return dev_[n & 1].insert(path); }
  void eject(int n) { dev_[n & 1].eject(); }
  const char* name(int n) const { return dev_[n & 1].name(); }

 private:
  MSXMotherBoard& mb_;
  RomImage rom_;
  uint32_t nBanks_ = 1;
  const uint8_t* bank_ = nullptr;
  IdeDisk dev_[2];
  uint8_t control_ = 0xFF, sel_ = 0, readLatch_ = 0, writeLatch_ = 0;
  bool regs_ = true, softReset_ = false;
  void writeControl(uint8_t v, bool doRemap);
  uint8_t readReg(int reg);
  void writeReg(int reg, uint8_t v);
};

}  // namespace msx
