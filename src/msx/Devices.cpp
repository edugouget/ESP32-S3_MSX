// Devices.cpp - ROM, RAM mapper, cartridges with mappers, disk interfaces and the IDE interface
#include "Devices.h"

#include <esp_heap_caps.h>
#include <string.h>
#include <strings.h>

#include "../debug.h"
#include "../sd_card.h"
#include "../lcd.h"
#include "MSXMotherBoard.h"
#include "Sound.h"

namespace msx {

void freeRom(RomImage& r) {
  if (r.data) heap_caps_free(r.data);
  r.data = nullptr;
  r.size = 0;
}

// ---------------------------------------------------------------- PlainRom
void PlainRom::add(const RomImage& rom, uint16_t base) {
  if (!rom.valid()) return;
  for (uint32_t off = 0; off < rom.size && base + off < 0x10000; off += 0x2000) {
    blocks_[(base + off) >> 13] = rom.data + off;
  }
}

// ---------------------------------------------------------------- RamMapper
RamMapper::RamMapper(uint32_t kb) {
  uint32_t segs = kb / 16;
  if (segs < 4) segs = 4;
  // power of 2 (mapper mask)
  uint32_t p = 4;
  while (p < segs && p < 256) p <<= 1;
  mask_ = p - 1;
  ram_ = (uint8_t*)heap_caps_malloc(p * 0x4000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ram_) ram_ = (uint8_t*)malloc(p * 0x4000);
  if (ram_) memset(ram_, 0, p * 0x4000);
  reset();
}

RamMapper::~RamMapper() { heap_caps_free(ram_); }

void RamMapper::reset() {
  // As on the MSX: page 0 = segment 3 ... page 3 = segment 0
  for (int i = 0; i < 4; i++) seg_[i] = (3 - i) & mask_;
}

// ---------------------------------------------------------------- ROM types
const char* romTypeName(RomType t) {
  switch (t) {
    case RomType::PLAIN: return "Plain";
    case RomType::KONAMI: return "Konami";
    case RomType::KONAMI_SCC: return "Konami SCC";
    case RomType::ASCII8: return "ASCII 8K";
    case RomType::ASCII16: return "ASCII 16K";
    case RomType::GENERIC8: return "Generic 8K";
    case RomType::MSXDOS2: return "MSX-DOS2";
    default: return "Auto";
  }
}

RomType guessRomType(const uint8_t* d, uint32_t size) {
  if (size == 0) return RomType::PLAIN;
  if (size < 0x10000) return RomType::PLAIN;
  if (size == 0x10000 && !(d[0] == 'A' && d[1] == 'B')) return RomType::PLAIN;
  // Counts the "LD (nn),A" writes to the bank switch addresses of each mapper
  // (same heuristic as openMSX's RomFactory)
  uint32_t k = 0, scc = 0, a8 = 0, a16 = 0;
  for (uint32_t i = 0; i + 3 < size; i++) {
    if (d[i] != 0x32) continue;
    const uint16_t v = d[i + 1] | (d[i + 2] << 8);
    switch (v) {
      case 0x5000: case 0x9000: case 0xB000: scc++; break;
      case 0x4000: case 0x8000: case 0xA000: k++; break;
      case 0x6800: case 0x7800: a8++; break;
      case 0x6000: k++; a8++; a16++; break;
      case 0x7000: scc++; a8++; a16++; break;
      case 0x77FF: a16++; break;
      default: break;
    }
  }
  if (a8) a8--;
  RomType t = RomType::GENERIC8;
  uint32_t best = 0;
  auto test = [&](uint32_t n, RomType type) {
    if (n && n >= best) { best = n; t = type; }
  };
  test(a8, RomType::ASCII8);
  test(a16, RomType::ASCII16);
  test(k, RomType::KONAMI);
  test(scc, RomType::KONAMI_SCC);
  return t;
}

RomType romTypeFromName(const char* name) {
  String s(name);
  s.toUpperCase();
  // MSX-DOS 2 cartridge (the content heuristic does not recognize it): "[MSXDOS2]" or "DOS2" in
  // the name. Checked before the other tags (an "[ASCII16]" in the name does not suit it).
  if (s.indexOf("[MSXDOS2]") >= 0 || s.indexOf("DOS2") >= 0) return RomType::MSXDOS2;
  if (s.indexOf("[SCC]") >= 0 || s.indexOf("[KONAMI5]") >= 0 || s.indexOf("[KONAMISCC]") >= 0) return RomType::KONAMI_SCC;
  if (s.indexOf("[KONAMI]") >= 0 || s.indexOf("[KONAMI4]") >= 0) return RomType::KONAMI;
  if (s.indexOf("[ASCII8]") >= 0) return RomType::ASCII8;
  if (s.indexOf("[ASCII16]") >= 0) return RomType::ASCII16;
  if (s.indexOf("[PLAIN]") >= 0 || s.indexOf("[PLANA]") >= 0) return RomType::PLAIN;
  if (s.indexOf("[GENERIC8]") >= 0 || s.indexOf("[GENERICO8]") >= 0) return RomType::GENERIC8;
  return RomType::AUTO;
}

// ---------------------------------------------------------------- Cartridge
Cartridge::Cartridge(MSXMotherBoard& mb, RomImage rom, RomType type) : mb_(mb), rom_(rom), type_(type) {
  if (type_ == RomType::MSXDOS2) {
    // As in openMSX: the bank switch address comes from byte 0x94 of the ROM
    dos2Range_ = rom_.size > 0x94 ? rom_.data[0x94] : 0xFF;
    if (rom_.size < 0x8000 || (dos2Range_ != 0x00 && dos2Range_ != 0x60 && dos2Range_ != 0x7F)) {
      DBG(DBG_SYS, "Cartridge: does not look like MSX-DOS2 (byte 0x94 = %02X); automatic type", dos2Range_);
      type_ = RomType::AUTO;
    }
  }
  if (type_ == RomType::AUTO) type_ = guessRomType(rom_.data, rom_.size);
  nBanks8_ = (rom_.size + 0x1FFF) / 0x2000;
  if (!nBanks8_) nBanks8_ = 1;
  if (type_ == RomType::KONAMI_SCC) {
    scc_ = new SCC();
    scc_->reset();
  }
  initialBanks();
}

Cartridge::~Cartridge() {
  delete scc_;
  freeRom(rom_);
}

void Cartridge::reset() {
  sccActive_ = false;
  if (scc_) scc_->reset();
  initialBanks();
}

void Cartridge::initialBanks() {
  for (int b = 0; b < 8; b++) { bank_[b] = 0; empty_[b] = true; }
  if (type_ == RomType::PLAIN) {
    // Where the ROM starts: up to 32 KB at 0x4000 (mirrored in the other pages, like openMSX's
    // "Mirrored"); 48/64 KB at 0x0000 if there is an "AB" header at 0x4000.
    uint32_t start = 0x4000;
    if (rom_.size > 0x8000 && rom_.size > 0x4001 && rom_.data[0x4000] == 'A' && rom_.data[0x4001] == 'B') start = 0;
    if (rom_.size > 0x8000 && !(rom_.data[0] == 'A' && rom_.data[1] == 'B')) start = 0;
    // A 16 KB ROM that runs at 0x8000 (BASIC): it is mirrored, so it shows up there too
    const uint32_t mirrorSize = rom_.size <= 0x2000 ? 0x2000 : rom_.size <= 0x4000 ? 0x4000
                              : rom_.size <= 0x8000 ? 0x8000 : 0x10000;
    for (int b = 0; b < 8; b++) {
      const uint32_t addr = b * 0x2000;
      if (rom_.size > 0x8000) {
        if (addr < start || addr - start >= rom_.size) continue;
        bank_[b] = (addr - start) / 0x2000;
      } else {
        bank_[b] = ((addr - start) & (mirrorSize - 1)) / 0x2000;
        if (bank_[b] * 0x2000 >= rom_.size) bank_[b] %= nBanks8_;
      }
      empty_[b] = false;
    }
    return;
  }
  if (type_ == RomType::MSXDOS2) {   // only page 1 (4000..7FFF), bank 0
    bank_[2] = 0;
    bank_[3] = 1 % nBanks8_;
    empty_[2] = empty_[3] = false;
    return;
  }
  // Mappers: banks 0..3 at 0x4000..0xBFFF
  for (int b = 2; b < 6; b++) empty_[b] = false;
  switch (type_) {
    case RomType::ASCII8:
    case RomType::ASCII16:
      for (int b = 2; b < 6; b++) bank_[b] = (type_ == RomType::ASCII16) ? (b & 1) : 0;
      break;
    default:
      for (int b = 2; b < 6; b++) bank_[b] = (b - 2) % nBanks8_;
      break;
  }
}

void Cartridge::switchBank(int block, uint32_t bank) {
  bank %= nBanks8_;
  if (bank_[block] == bank && !empty_[block]) return;
  bank_[block] = bank;
  empty_[block] = false;
  mb_.remap();
}

const uint8_t* Cartridge::readBlock(int b) {
  if (empty_[b]) return nullptr;
  if (b == 4 && sccActive_) return nullptr;   // 0x9800..0x9FFF reads the SCC
  return rom_.data + bank_[b] * 0x2000;
}

uint8_t Cartridge::read(uint16_t a) {
  const int b = a >> 13;
  if (sccActive_ && a >= 0x9800 && a < 0xA000) return scc_->read(a & 0xFF);
  if (empty_[b]) return 0xFF;
  return rom_.data[bank_[b] * 0x2000 + (a & 0x1FFF)];
}

void Cartridge::write(uint16_t a, uint8_t v) {
  switch (type_) {
    case RomType::KONAMI:
      if (a >= 0x6000 && a < 0xC000) switchBank(a >> 13, v);
      break;
    case RomType::KONAMI_SCC:
      if (sccActive_ && a >= 0x9800 && a < 0xA000) { scc_->write(a & 0xFF, v); break; }
      switch (a & 0xF800) {
        case 0x5000: switchBank(2, v); break;
        case 0x7000: switchBank(3, v); break;
        case 0x9000: {
          const bool active = (v & 0x3F) == 0x3F;
          switchBank(4, v);
          if (active != sccActive_) { sccActive_ = active; mb_.remap(); }
          break;
        }
        case 0xB000: switchBank(5, v); break;
        default: break;
      }
      break;
    case RomType::ASCII8:
      if (a >= 0x6000 && a < 0x8000) switchBank(2 + ((a >> 11) & 3), v);
      break;
    case RomType::ASCII16:
      if (a >= 0x6000 && a < 0x6800) { switchBank(2, v * 2); switchBank(3, v * 2 + 1); }
      else if (a >= 0x7000 && a < 0x7800) { switchBank(4, v * 2); switchBank(5, v * 2 + 1); }
      break;
    case RomType::GENERIC8:
      if (a >= 0x4000 && a < 0xC000) switchBank(a >> 13, v);
      break;
    case RomType::MSXDOS2: {
      const bool swap16 = dos2Range_ == 0x60 ? (a & 0xF000) == 0x6000 : dos2Range_ == 0x7F ? a == 0x7FFE : a == 0x7FF0;
      if (swap16) {
        switchBank(2, v * 2u);
        switchBank(3, v * 2u + 1);
      }
      break;
    }
    default:
      break;
  }
}

void WD2793::reset() {
  st_ = 0;
  track_ = 0;
  sector_ = 1;
  data_ = 0;
  irq_ = drq_ = false;
  type1_ = true;
  phase_ = PH_NONE;
  head_[0] = head_[1] = 0;
}

// ---------------------------------------------------------------- DiskImage
bool DiskImage::insert(const char* path, char letter) {
  eject();
  if (!sdcard::mounted()) return false;
  LcdLock lock;
  file_ = sdcard::fs().open(path, "r+");
  readOnly_ = false;
  if (!file_) {
    file_ = sdcard::fs().open(path, "r");
    readOnly_ = true;
  }
  if (!file_) return false;
  const size_t size = file_.size();
  switch (size) {
    case 368640: sides_ = 1; spt_ = 9; break;   // 360 KB
    case 327680: sides_ = 1; spt_ = 8; break;   // 320 KB
    case 655360: sides_ = 2; spt_ = 8; break;   // 640 KB
    default:     sides_ = 2; spt_ = 9; break;   // 720 KB
  }
  const char* name = strrchr(path, '/');
  strlcpy(name_, name ? name + 1 : path, sizeof(name_));
  ok_ = true;
  changed = true;
  DBG(DBG_SYS, "Disk %c: %s (%u bytes, %u side(s), %u sectors/track%s)", letter, path, (unsigned)size, sides_,
      spt_, readOnly_ ? ", read-only" : "");
  return true;
}

void DiskImage::eject() {
  if (file_) {
    LcdLock lock;
    file_.close();
  }
  if (ok_) changed = true;
  ok_ = false;
  name_[0] = 0;
}

bool DiskImage::read(int track, int side, int sector, uint8_t* buf) {
  if (!valid(track, side, sector)) return false;
  DBG(DBG_RAW, "FDC: read track %d side %d sector %d", track, side, sector);
  LcdLock lock;
  if (!file_.seek(offset(track, side, sector))) return false;
  return file_.read(buf, 512) == 512;
}

bool DiskImage::write(int track, int side, int sector, const uint8_t* buf) {
  if (readOnly_ || !valid(track, side, sector)) return false;
  LcdLock lock;
  if (!file_.seek(offset(track, side, sector))) return false;
  const bool ok = file_.write(buf, 512) == 512;
  file_.flush();
  return ok;
}

bool DiskImage::format(int track, int side, uint8_t filler) {
  if (readOnly_ || !valid(track, side, 1)) return false;
  uint8_t b[512];
  memset(b, filler, sizeof(b));
  LcdLock lock;
  bool ok = true;
  for (int st = 1; st <= spt_; st++)
    ok = ok && file_.seek(offset(track, side, st)) && file_.write(b, 512) == 512;
  file_.flush();
  return ok;
}

// ---------------------------------------------------------------- WD2793
uint8_t WD2793::status() {
  irq_ = false;
  if (type1_) {
    uint8_t s = st_ & 0x19;   // busy, seek error, CRC
    Disk* d = current();
    if (!d) {
      s |= 0x80;
    } else {
      s |= 0x20;   // head loaded
      if (d->readOnly()) s |= 0x40;
      if (head_[drive_ & 1] == 0) s |= 0x04;
      if (clock && (*clock % 715909) < 14000) s |= 0x02;   // index pulse (300 rpm)
    }
    return s;
  }
  uint8_t s = st_ & ~0x02;
  if (drq_) s |= 0x02;
  if (!current()) s |= 0x80;
  return s;
}

void WD2793::finish(uint8_t err) {
  phase_ = PH_NONE;
  drq_ = false;
  st_ = err;   // busy = 0
  irq_ = true;
}

bool WD2793::readSector() {
  Disk* d = current();
  return d && d->read(head_[drive_ & 1], side_, sector_, buf_);
}

bool WD2793::writeSector() {
  Disk* d = current();
  return d && d->write(head_[drive_ & 1], side_, sector_, buf_);
}

void WD2793::formatTrack() {
  Disk* d = current();
  if (d) d->format(head_[drive_ & 1], side_, 0xE5);
}

void WD2793::command(uint8_t v) {
  irq_ = false;
  if ((v & 0xF0) == 0xD0) {   // Force Interrupt
    phase_ = PH_NONE;
    drq_ = false;
    st_ &= ~0x01;
    type1_ = true;
    if (v & 0x0F) irq_ = true;
    return;
  }
  cmd_ = v;
  const int dr = drive_ & 1;
  switch (v >> 4) {
    case 0x0:   // Restore
      head_[dr] = 0;
      track_ = 0;
      type1_ = true;
      finish(0);
      return;
    case 0x1:   // Seek
      head_[dr] = data_ > 85 ? 85 : data_;
      track_ = data_;
      type1_ = true;
      finish(0);
      return;
    case 0x2: case 0x3: case 0x4: case 0x5: case 0x6: case 0x7: {   // Step / Step in / Step out
      static int direcao = 1;
      if ((v >> 4) >= 0x6) direcao = -1;
      else if ((v >> 4) >= 0x4) direcao = 1;
      int t = head_[dr] + direcao;
      if (t < 0) t = 0;
      if (t > 85) t = 85;
      head_[dr] = t;
      if (v & 0x10) track_ += direcao;
      type1_ = true;
      finish(0);
      return;
    }
    case 0x8: case 0x9:   // Read Sector
      type1_ = false;
      if (!readSector()) { finish(current() ? 0x10 : 0x80); return; }
      phase_ = PH_READ;
      pos_ = 0;
      bufSize_ = 512;
      st_ = 0x01;
      drq_ = true;
      return;
    case 0xA: case 0xB: {  // Write Sector
      type1_ = false;
      Disk* d = current();
      if (!d) { finish(0x80); return; }
      if (d->readOnly()) { finish(0x40); return; }
      if (!d->valid(head_[dr], side_, sector_)) { finish(0x10); return; }
      phase_ = PH_WRITE;
      pos_ = 0;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    case 0xC: {   // Read Address
      type1_ = false;
      if (!current()) { finish(0x80); return; }
      buf_[0] = head_[dr];
      buf_[1] = side_;
      buf_[2] = 1;
      buf_[3] = 2;      // 512 bytes
      buf_[4] = buf_[5] = 0;
      sector_ = head_[dr];
      phase_ = PH_READ_ADDR;
      pos_ = 0;
      bufSize_ = 6;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    case 0xE:   // Read Track: not supported (finishes without data)
      type1_ = false;
      finish(current() ? 0 : 0x80);
      return;
    case 0xF: {   // Write Track (formatting)
      type1_ = false;
      Disk* d = current();
      if (!d) { finish(0x80); return; }
      if (d->readOnly()) { finish(0x40); return; }
      phase_ = PH_WRITE_TRACK;
      pos_ = 0;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    default:
      finish(0);
      return;
  }
}

uint8_t WD2793::data() {
  if ((phase_ == PH_READ || phase_ == PH_READ_ADDR) && drq_) {
    const uint8_t v = buf_[pos_++];
    data_ = v;
    if (pos_ >= bufSize_) {
      if (phase_ == PH_READ && (cmd_ & 0x10)) {   // multiple sectors
        sector_++;
        if (readSector()) { pos_ = 0; return v; }
        finish(0x10);
      } else {
        finish(0);
      }
    }
    return v;
  }
  return data_;
}

void WD2793::writeData(uint8_t v) {
  data_ = v;
  if (!drq_) return;
  if (phase_ == PH_WRITE) {
    buf_[pos_++] = v;
    if (pos_ >= 512) {
      if (!writeSector()) { finish(0x10); return; }
      if (cmd_ & 0x10) {
        sector_++;
        Disk* d = current();
        if (d && sector_ <= d->sectorsPerTrack()) { pos_ = 0; return; }
        finish(0x10);
        return;
      }
      finish(0);
    }
  } else if (phase_ == PH_WRITE_TRACK) {
    if (++pos_ >= 6250) {
      formatTrack();
      finish(0);
    }
  }
}

// ---------------------------------------------------------------- TC8566AF
// Port of openMSX's TC8566AF.cc (which in turn came from NLMSX and blueMSX), at sector level:
// commands, phases and status bits follow openMSX; reading the raw track (MFM, CRC, rotation
// and seek timing) was replaced by direct access to the .DSK image.
namespace {
constexpr uint8_t STM_CB = 0x10, STM_NDM = 0x20, STM_DIO = 0x40, STM_RQM = 0x80;
constexpr uint8_t ST0_DS0 = 0x01, ST0_DS1 = 0x02, ST0_NR = 0x08, ST0_EC = 0x10, ST0_SE = 0x20, ST0_IC0 = 0x40,
                  ST0_IC1 = 0x80;
constexpr uint8_t ST1_MA = 0x01, ST1_NW = 0x02;
constexpr uint8_t ST3_TK0 = 0x10, ST3_2S = 0x08, ST3_RDY = 0x20, ST3_WP = 0x40;
}  // namespace

void TC8566AF::reset() {
  drive_ = side_ = 0;
  st0_ = st1_ = st2_ = st3_ = 0;
  cmd_ = Cmd::UNKNOWN;
  phase_ = Phase::IDLE;
  step_ = 0;
  cyl_ = headAddr_ = sector_ = n_ = endOfTrack_ = formatSectors_ = filler_ = 0;
  specify_[0] = specify_[1] = 0;
  memset(track_, 0, sizeof(track_));
  pos_ = 0;
  main_ = STM_RQM;   // no rotation timing: always ready
}

uint8_t TC8566AF::readStatus() const {
  const bool ndm = (specify_[1] & 1) && phase_ == Phase::DATA;
  return main_ | (ndm ? STM_NDM : 0);
}

bool TC8566AF::diskChanged(int drive) {
  if (drive < 0 || drive > 1) return false;
  const bool r = disk_[drive].changed;
  disk_[drive].changed = false;
  return r;
}

void TC8566AF::writeControl0(uint8_t v) { drive_ = v & 3; }   // bits 4..7: motors

void TC8566AF::writeControl1(uint8_t v) {
  if ((v & 1) && phase_ == Phase::DATA) result();   // Terminal Count
}

void TC8566AF::result() {
  main_ |= STM_DIO;
  phase_ = Phase::RESULT;
  step_ = 0;
}

void TC8566AF::endCommand() {
  phase_ = Phase::IDLE;
  main_ &= ~(STM_CB | STM_DIO);
}

void TC8566AF::phase1(uint8_t v) {
  side_ = (v >> 2) & 1;
  st0_ &= ~(ST0_DS0 | ST0_DS1 | ST0_IC0 | ST0_IC1);
  st0_ |= (v & (ST0_DS0 | ST0_DS1)) | (driveExists() ? 0 : ST0_IC1);
  st3_ = v & 0x07;
  if (driveExists()) {
    const DiskImage& d = disk_[drive_];
    if (track_[drive_] == 0) st3_ |= ST3_TK0;
    st3_ |= ST3_2S;
    if (!d.ok() || d.readOnly()) st3_ |= ST3_WP;
    if (d.ok()) st3_ |= ST3_RDY;
  }
}

void TC8566AF::seek(int n, int target, bool recalibrate) {
  // No seek time: the head arrives at once and SENSE INTERRUPT STATUS already sees SE
  const bool exists = n < 2;
  if (!exists) st0_ |= ST0_NR;
  if (recalibrate) {
    if (!exists) st0_ |= ST0_EC | ST0_IC0;   // track 0 is never found
    track_[n] = 0;
  } else {
    track_[n] = target > 85 ? 85 : target;
  }
  st0_ |= ST0_SE;
}

void TC8566AF::begin(uint8_t c) {
  cmd_ = Cmd::UNKNOWN;
  if ((c & 0x1F) == 0x06) cmd_ = Cmd::READ_DATA;
  if ((c & 0x3F) == 0x05) cmd_ = Cmd::WRITE_DATA;
  if ((c & 0xBF) == 0x0A) cmd_ = Cmd::READ_ID;
  if ((c & 0xBF) == 0x0D) cmd_ = Cmd::FORMAT;
  if (c == 0x0F) cmd_ = Cmd::SEEK;
  if (c == 0x07) cmd_ = Cmd::RECALIBRATE;
  if (c == 0x08) cmd_ = Cmd::SENSE_INT;
  if (c == 0x03) cmd_ = Cmd::SPECIFY;
  if (c == 0x04) cmd_ = Cmd::SENSE_DRIVE;
  phase_ = Phase::COMMAND;
  step_ = 0;
  main_ |= STM_CB;
  switch (cmd_) {
    case Cmd::READ_DATA: case Cmd::WRITE_DATA: case Cmd::FORMAT: case Cmd::READ_ID:
      st0_ &= ~(ST0_IC0 | ST0_IC1);
      st1_ = st2_ = 0;
      break;
    case Cmd::RECALIBRATE: st0_ &= ~ST0_SE; break;
    case Cmd::SENSE_INT: result(); break;
    case Cmd::SEEK: case Cmd::SPECIFY: case Cmd::SENSE_DRIVE: break;
    default: endCommand(); break;   // commands not emulated (scan, deleted data, diagnostic)
  }
}

void TC8566AF::parameter(uint8_t v) {
  switch (cmd_) {
    case Cmd::READ_DATA: case Cmd::WRITE_DATA:
      switch (step_++) {
        case 0: phase1(v); break;
        case 1: cyl_ = v; break;
        case 2: headAddr_ = v; break;
        case 3: sector_ = v; break;
        case 4: n_ = v; break;
        case 5: endOfTrack_ = v; break;
        case 6: break;               // GPL
        case 7: startSector(); break;   // DTL
      }
      break;
    case Cmd::FORMAT:
      switch (step_++) {
        case 0: phase1(v); break;
        case 1: n_ = v; break;
        case 2: formatSectors_ = sector_ = v; break;
        case 3: break;   // GPL
        case 4:
          filler_ = v;
          main_ &= ~STM_DIO;
          phase_ = Phase::DATA;
          step_ = 0;
          if (!disk() || !disk()->ok() || disk()->readOnly()) {
            st0_ |= ST0_IC0;
            st1_ |= ST1_NW;
            result();
          }
          break;
      }
      break;
    case Cmd::READ_ID:
      phase1(v);
      startSector();
      break;
    case Cmd::SEEK:
      if (step_++ == 0) {
        phase1(v);
      } else {
        endCommand();
        seek(st0_ & 3, v, false);
      }
      break;
    case Cmd::RECALIBRATE:
      phase1(v);
      endCommand();
      seek(st0_ & 3, 0, true);
      break;
    case Cmd::SPECIFY:
      specify_[step_ & 1] = v;
      if (step_++ == 1) endCommand();
      break;
    case Cmd::SENSE_DRIVE:
      phase1(v);
      result();
      break;
    default:
      break;
  }
}

// Read/write sector and read ID: finds the sector (header = physical track, side, 1..N, 512 bytes)
void TC8566AF::startSector() {
  phase_ = Phase::DATA;
  step_ = 0;
  DiskImage* d = disk();
  const int t = drive_ < 4 ? track_[drive_] : 0;
  if (cmd_ == Cmd::READ_ID) {
    if (d && d->ok() && side_ < d->sides()) {
      cyl_ = t;
      headAddr_ = side_;
      sector_ = 1;
      n_ = 2;
    } else {
      st0_ |= ST0_IC0;
      st1_ |= ST1_MA;
    }
    result();
    return;
  }
  const bool found = d && cyl_ == t && headAddr_ == side_ && n_ == 2 && d->valid(t, side_, sector_);
  if (!found) {
    st0_ |= ST0_IC0;
    st1_ |= ST1_MA;
    result();
    return;
  }
  pos_ = 0;
  if (cmd_ == Cmd::READ_DATA) {
    main_ |= STM_DIO;
    if (!d->read(t, side_, sector_, buf_)) {
      st0_ |= ST0_IC0;
      st1_ |= ST1_MA;
      result();
    }
  } else {
    main_ &= ~STM_DIO;
    if (d->readOnly()) {
      st0_ |= ST0_IC0;
      st1_ |= ST1_NW;
      result();
    }
  }
}

void TC8566AF::nextSector() {
  ++sector_;
  if (sector_ > endOfTrack_) result();   // end (the disk ROM usually stops before, with TC)
  else startSector();
}

uint8_t TC8566AF::readData() {
  if (phase_ == Phase::DATA) {
    if (cmd_ != Cmd::READ_DATA) return 0xFF;
    const uint8_t v = buf_[pos_++];
    if (pos_ >= 512) nextSector();
    return v;
  }
  if (phase_ != Phase::RESULT) return 0xFF;
  uint8_t v = 0xFF;
  switch (cmd_) {
    case Cmd::READ_DATA: case Cmd::WRITE_DATA: case Cmd::FORMAT: case Cmd::READ_ID:
      switch (step_) {
        case 0: v = st0_; st0_ = 0; break;
        case 1: v = st1_; break;
        case 2: v = st2_; break;
        case 3: v = cyl_; break;
        case 4: v = headAddr_; break;
        case 5: v = sector_; break;
        case 6: v = n_; endCommand(); break;
      }
      step_++;
      break;
    case Cmd::SENSE_INT:
      // (as in openMSX: after clearing ST0, the track returned is the one of drive 0)
      if (step_ == 0) { v = st0_; st0_ = 0; }
      else { v = track_[st0_ & 3]; endCommand(); }
      step_++;
      break;
    case Cmd::SENSE_DRIVE:
      v = st3_;
      endCommand();
      break;
    default:
      break;
  }
  return v;
}

void TC8566AF::writeData(uint8_t v) {
  switch (phase_) {
    case Phase::IDLE: begin(v); return;
    case Phase::COMMAND: parameter(v); return;
    case Phase::DATA: break;
    default: return;
  }
  DiskImage* d = disk();
  if (cmd_ == Cmd::WRITE_DATA) {
    buf_[pos_++] = v;
    if (pos_ >= 512) {
      if (!d || !d->write(track_[drive_], side_, sector_, buf_)) {
        st0_ |= ST0_IC0;
        st1_ |= ST1_NW;
        result();
        return;
      }
      nextSector();
    }
  } else if (cmd_ == Cmd::FORMAT) {
    switch (step_ & 3) {
      case 0: cyl_ = v; break;
      case 1: headAddr_ = v; break;
      case 2: sector_ = v; break;
      case 3: {
        n_ = v;
        // Each sector gets the filler byte (only 512 byte sectors fit in a .DSK)
        if (d && n_ == 2 && d->valid(track_[drive_], side_, sector_)) {
          memset(buf_, filler_, sizeof(buf_));
          if (!d->write(track_[drive_], side_, sector_, buf_)) {
            st0_ |= ST0_IC0;
            st1_ |= ST1_NW;
          }
        }
        break;
      }
    }
    if (++step_ >= 4 * formatSectors_) result();
  }
}

// ---------------------------------------------------------------- DiskInterface
DiskInterface::DiskInterface(RomImage rom, FdcStyle style, uint32_t* clock) : rom_(rom), style_(style) {
  fdc_.clock = clock;
  // TC8566AF: ROM in 16 KB banks (the turboR has 64 KB; the others, 16 KB or 32 KB)
  uint32_t banks = 1;
  while (banks * 0x4000 < rom_.size && banks < 256) banks <<= 1;
  bankMask_ = (uint8_t)(banks - 1);
  reset();
}

DiskInterface::~DiskInterface() {
  for (int d = 0; d < 2; d++) eject(d);
  freeRom(rom_);
}

void DiskInterface::reset() {
  fdc_.reset();
  tc_.reset();
  bank_ = 0;
}

bool DiskInterface::insert(int drive, const char* path) {
  return style_ == FdcStyle::TC8566AF ? tc_.insert(drive, path) : fdc_.insert(drive, path);
}

void DiskInterface::eject(int drive) {
  if (style_ == FdcStyle::TC8566AF) tc_.eject(drive);
  else fdc_.eject(drive);
}

const char* DiskInterface::diskName(int drive) const {
  if (style_ == FdcStyle::TC8566AF) return tc_.hasDisk(drive) ? tc_.diskName(drive) : "";
  return fdc_.hasDisk(drive) ? fdc_.diskName(drive) : "";
}

// TC8566AF like openMSX's TurboRFDC: registers in the last 16 bytes of every 16 KB
// (7FF2..7FF5 = turboR, 7FF8..7FFB = MSX2: both sets are active), bank at 7FF0.
uint8_t DiskInterface::readTc(uint16_t a) {
  switch (a & 0xF) {
    case 0x0: return bank_;
    case 0x1: {   // disk change (active at 0) and high density
      uint8_t v = 0x33;
      if (tc_.diskChanged(0)) v &= ~0x10;
      if (tc_.diskChanged(1)) v &= ~0x20;
      return v;
    }
    case 0x4: case 0xA: return tc_.readStatus();
    case 0x5: case 0xB: return tc_.readData();
    case 0xC: case 0xD: return 0xFC;   // values measured on a real machine (see openMSX)
    case 0xE: return 0xFF;
    case 0xF: return 0x3F;
    default: return 0xFF;
  }
}

void DiskInterface::writeTc(uint16_t a, uint8_t v) {
  if (a == 0x7FF0) {
    bank_ = v & bankMask_;
    return;
  }
  switch (a & 0x3FFF) {
    case 0x3FF2: case 0x3FF8: tc_.writeControl0(v); break;
    case 0x3FF3: case 0x3FF9: tc_.writeControl1(v); break;
    case 0x3FF5: case 0x3FFB: tc_.writeData(v); break;
    default: break;
  }
}

const uint8_t* DiskInterface::readBlock(int b) {
  // TC8566AF: everything goes through read() (the bank switch would change blocks already mapped)
  if (style_ == FdcStyle::TC8566AF) return nullptr;
  // Microsol: the registers are I/O ports and the 16 KB ROM is mirrored in all 4 pages
  // (like openMSX's MicrosolFDC: no rom_visibility limit)
  if (style_ == FdcStyle::MICROSOL)
    return rom_.valid() && rom_.size >= 0x4000 ? rom_.data + (b & 1) * 0x2000 : nullptr;
  // 16 KB ROM at 0x4000..0xBFFF (mirrored); the blocks with FDC registers
  // (0x6000..0x7FFF and 0xA000..0xBFFF) go through read()
  if (b < 2 || b > 5 || b == 3 || b == 5 || !rom_.valid()) return nullptr;
  return rom_.data + ((b * 0x2000) & 0x3FFF) % (rom_.size < 0x4000 ? 0x4000 : rom_.size);
}

uint8_t DiskInterface::read(uint16_t a) {
  if (style_ == FdcStyle::TC8566AF) {
    if ((a & 0x3FFF) >= 0x3FF0) return readTc(a);
    if (a < 0x4000 || a >= 0x8000) return 0xFF;
    const uint32_t off = (uint32_t)bank_ * 0x4000 + (a & 0x3FFF);
    return off < rom_.size ? rom_.data[off] : 0xFF;
  }
  if (style_ == FdcStyle::MICROSOL) {
    const uint32_t off = a & 0x3FFF;
    return off < rom_.size ? rom_.data[off] : 0xFF;
  }
  if (a < 0x4000 || a >= 0xC000) return 0xFF;
  if (style_ == FdcStyle::PHILIPS) {
    switch (a & 0x3FFF) {
      case 0x3FF8: return fdc_.status();
      case 0x3FF9: return fdc_.track();
      case 0x3FFA: return fdc_.sector();
      case 0x3FFB: return fdc_.data();
      case 0x3FFC: return sideReg_ | 0xFE;
      case 0x3FFD: return (driveReg_ & ~0x04) | 0x04;   // bit 2: disk not changed
      case 0x3FFF: {
        uint8_t v = 0xFF;
        if (fdc_.irq()) v &= ~0x40;
        if (fdc_.drq()) v &= ~0x80;
        return v;
      }
      default: break;
    }
  } else {
    switch (a & 0x3FC7) {
      case 0x3F80: return fdc_.status();
      case 0x3F81: return fdc_.track();
      case 0x3F82: return fdc_.sector();
      case 0x3F83: return fdc_.data();
      case 0x3F84: case 0x3F85: case 0x3F86: case 0x3F87: {
        uint8_t v = 0x7F;
        if (fdc_.irq()) v |= 0x80;
        if (fdc_.drq()) v &= ~0x40;
        return v;
      }
      default: break;
    }
  }
  const uint32_t off = a & 0x3FFF;
  return off < rom_.size ? rom_.data[off] : 0xFF;
}

uint8_t DiskInterface::readIO(int n) {
  switch (n) {
    case 0: return fdc_.status();
    case 1: return fdc_.track();
    case 2: return fdc_.sector();
    case 3: return fdc_.data();
    case 4: {
      uint8_t v = 0x7F;
      if (fdc_.irq()) v |= 0x80;
      if (fdc_.drq()) v &= ~0x40;
      return v;
    }
    default: return 0xFF;
  }
}

void DiskInterface::writeIO(int n, uint8_t v) {
  switch (n) {
    case 0: fdc_.command(v); break;
    case 1: fdc_.setTrack(v); break;
    case 2: fdc_.setSector(v); break;
    case 3: fdc_.writeData(v); break;
    case 4:   // bits 0-3 drive A..D, 4 side, 5 motor (only A: and B: exist here)
      fdc_.select((v & 0x0F) == 1 ? 0 : (v & 0x0F) == 2 ? 1 : -1, (v >> 4) & 1, v & 0x20);
      break;
    default: break;
  }
}

void DiskInterface::write(uint16_t a, uint8_t v) {
  if (style_ == FdcStyle::TC8566AF) {
    writeTc(a, v);
    return;
  }
  if (style_ == FdcStyle::MICROSOL) return;   // registers on I/O ports only
  if (a < 0x4000 || a >= 0xC000) return;
  if (style_ == FdcStyle::PHILIPS) {
    switch (a & 0x3FFF) {
      case 0x3FF8: fdc_.command(v); break;
      case 0x3FF9: fdc_.setTrack(v); break;
      case 0x3FFA: fdc_.setSector(v); break;
      case 0x3FFB: fdc_.writeData(v); break;
      case 0x3FFC:
        sideReg_ = v & 1;
        fdc_.select((driveReg_ & 3) == 1 ? 1 : (driveReg_ & 3) == 3 ? -1 : 0, sideReg_, driveReg_ & 0x80);
        break;
      case 0x3FFD:
        driveReg_ = v;
        fdc_.select((v & 3) == 1 ? 1 : (v & 3) == 3 ? -1 : 0, sideReg_, v & 0x80);
        break;
      default: break;
    }
  } else {
    switch (a & 0x3FC7) {
      case 0x3F80: fdc_.command(v); break;
      case 0x3F81: fdc_.setTrack(v); break;
      case 0x3F82: fdc_.setSector(v); break;
      case 0x3F83: fdc_.writeData(v); break;
      case 0x3F84: case 0x3F85: case 0x3F86: case 0x3F87:
        fdc_.select((v & 3) == 1 ? 0 : (v & 3) == 2 ? 1 : -1, (v >> 2) & 1, v & 0x08);
        break;
      default: break;
    }
  }
}

// ---------------------------------------------------------------- IDE (IdeDisk)
bool IdeDisk::insert(const char* path) {
  eject();
  if (!sdcard::mounted()) return false;
  LcdLock lock;
  file_ = sdcard::fs().open(path, "r+");
  readOnly_ = false;
  if (!file_) {
    file_ = sdcard::fs().open(path, "r");
    readOnly_ = true;
  }
  if (!file_) return false;
  sectors_ = (uint32_t)(file_.size() / 512);
  if (sectors_ == 0) {
    file_.close();
    return false;
  }
  const char* name = strrchr(path, '/');
  strlcpy(name_, name ? name + 1 : path, sizeof(name_));
  ok_ = true;
  reset();
  DBG(DBG_SYS, "HD IDE: %s (%u sectors, %u MB%s)", path, (unsigned)sectors_, (unsigned)(sectors_ / 2048),
      readOnly_ ? ", read-only" : "");
  return true;
}

void IdeDisk::eject() {
  if (ok_) {
    LcdLock lock;
    file_.close();
  }
  ok_ = false;
  sectors_ = 0;
  name_[0] = 0;
  reading_ = writing_ = false;
}

void IdeDisk::signature() {
  sectorCount_ = 1;
  sector_ = 1;
  cylLow_ = cylHigh_ = 0;
  head_ = 0;
}

void IdeDisk::reset() {
  error_ = 0x01;   // diagnostic: passed
  status_ = DRDY | DSC;
  feature_ = 0;
  signature();
  reading_ = writing_ = false;
}

void IdeDisk::setError(uint8_t e) {
  error_ = e;
  if (e) status_ |= ERR;
  else status_ &= ~ERR;
  status_ &= ~DRQ;
  reading_ = writing_ = false;
}

uint8_t IdeDisk::readReg(int reg) {
  if (!ok_) return 0x7F;
  switch (reg) {
    case 1: return error_;
    case 2: return sectorCount_;
    case 3: return sector_;
    case 4: return cylLow_;
    case 5: return cylHigh_;
    case 6: return head_;
    case 7: return status_;
    default: return 0x7F;
  }
}

void IdeDisk::writeReg(int reg, uint8_t v) {
  if (!ok_) return;
  switch (reg) {
    case 1: feature_ = v; break;
    case 2: sectorCount_ = v; break;
    case 3: sector_ = v; break;
    case 4: cylLow_ = v; break;
    case 5: cylHigh_ = v; break;
    case 6: head_ = v; break;
    case 7:
      status_ &= ~(DRQ | ERR);
      reading_ = writing_ = false;
      execute(v);
      break;
    default: break;
  }
}

void IdeDisk::readNext() {
  bool ok = transferLba_ < sectors_;
  if (ok) {
    LcdLock lock;
    ok = file_.seek((uint32_t)transferLba_ * 512u) && file_.read(buf_, 512) == 512;
  }
  if (!ok) {
    setError(UNC | ABORT);
    left_ = 0;
    return;
  }
  DBG(DBG_RAW, "IDE: read sector %u", (unsigned)transferLba_);
  transferLba_++;
  idx_ = 0;
  left_ = 512;
  count_ -= 512;
}

uint16_t IdeDisk::readData() {
  if (!ok_ || !reading_) return 0x7F7F;
  const uint16_t v = buf_[idx_] | (buf_[idx_ + 1] << 8);
  idx_ += 2;
  left_ -= 2;
  if (left_ == 0) {
    if (count_ == 0) {   // end of the transfer
      reading_ = false;
      status_ &= ~DRQ;
    } else {
      readNext();
    }
  }
  return v;
}

void IdeDisk::writeData(uint16_t v) {
  if (!ok_ || !writing_) return;
  buf_[idx_] = v & 0xFF;
  buf_[idx_ + 1] = v >> 8;
  idx_ += 2;
  left_ -= 2;
  if (left_ != 0) return;
  const bool finish = count_ == 0;
  if (finish) {
    writing_ = false;
    status_ &= ~DRQ;
  } else {
    idx_ = 0;
    left_ = 512;
    count_ -= 512;
  }
  bool ok = !readOnly_ && transferLba_ < sectors_;
  if (ok) {
    LcdLock lock;
    ok = file_.seek((uint32_t)transferLba_ * 512u) && file_.write(buf_, 512) == 512;
    if (finish) file_.flush();
  }
  DBG(DBG_RAW, "IDE: write sector %u%s", (unsigned)transferLba_, ok ? "" : " (ERROR)");
  transferLba_++;
  if (!ok) setError(UNC | ABORT);
}

namespace {
void identifyString(uint8_t* dst, int bytes, const char* s) {   // ASCII with swapped bytes
  const int n = strlen(s);
  for (int i = 0; i < bytes; i += 2) {
    dst[i] = i + 1 < n ? s[i + 1] : ' ';
    dst[i + 1] = i < n ? s[i] : ' ';
  }
}
inline void writeL16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
}  // namespace

void IdeDisk::identify() {
  memset(buf_, 0, sizeof(buf_));
  identifyString(&buf_[10 * 2], 20, "s00000001");   // serial number
  identifyString(&buf_[23 * 2], 8, "ESP32S3");      // firmware
  identifyString(&buf_[27 * 2], 40, "ESP32-S3 MSX hard disk");
  const uint16_t cabecas = 16, spt = 32;
  const uint32_t cil = sectors_ / (cabecas * spt);
  writeL16(&buf_[1 * 2], cil > 0xFFFF ? 0xFFFF : (uint16_t)cil);
  writeL16(&buf_[3 * 2], cabecas);
  writeL16(&buf_[6 * 2], spt);
  buf_[47 * 2 + 0] = 16;     // maximum sectors per interrupt
  buf_[47 * 2 + 1] = 0x80;
  buf_[49 * 2 + 1] = 0x0A;   // IORDY and LBA
  writeL16(&buf_[60 * 2], sectors_ & 0xFFFF);
  writeL16(&buf_[61 * 2], sectors_ >> 16);
  status_ |= DRQ;
  reading_ = true;
  count_ = 0;
  idx_ = 0;
  left_ = 512;
}

void IdeDisk::execute(uint8_t cmd) {
  DBG(DBG_RAW, "IDE: command %02X", cmd);
  if (cmd >= 0x10 && cmd < 0x20) {   // recalibrate
    setError(0);
    cylLow_ = cylHigh_ = 0;
    return;
  }
  switch (cmd) {
    case 0x20: case 0x21:     // read sectors
    case 0x30: case 0x31: {   // write sectors
      const uint32_t lba = sector_ | (cylLow_ << 8) | ((uint32_t)cylHigh_ << 16) | ((uint32_t)(head_ & 0x0F) << 24);
      const uint32_t n = sectorCount_ ? sectorCount_ : 256;
      if (lba + n > sectors_) {
        setError(IDNF);
        break;
      }
      transferLba_ = lba;
      status_ |= DRQ;
      count_ = n * 512;
      if (cmd < 0x30) {
        reading_ = true;
        readNext();
      } else {
        writing_ = true;
        idx_ = 0;
        left_ = 512;
        count_ -= 512;
      }
      break;
    }
    case 0xF8:   // Read Native Max Address (SymbOS uses it)
      sector_ = sectors_ & 0xFF;
      cylLow_ = (sectors_ >> 8) & 0xFF;
      cylHigh_ = (sectors_ >> 16) & 0xFF;
      head_ = (sectors_ >> 24) & 0x0F;
      break;
    case 0x90:   // diagnostic
      error_ = 0x01;
      signature();
      break;
    case 0x91:   // Initialize Device Parameters: ignored
      break;
    case 0xEC:   // Identify Device
      identify();
      break;
    case 0xEF:   // Set Features: only "Set Transfer Mode"
      if (feature_ != 0x03) setError(ABORT);
      break;
    default:     // 0x08 (ATAPI only), 0xA1 (ATAPI only) and the rest
      DBG(DBG_SYS, "IDE: command %02X not supported", cmd);
      setError(ABORT);
      break;
  }
}

// ---------------------------------------------------------------- IDE (SunriseIde)
SunriseIde::SunriseIde(MSXMotherBoard& mb, RomImage rom) : mb_(mb) {
  // 16 KB banks, a power of 2 (the rest of the flash reads FF)
  const uint32_t used = (rom.size + 0x3FFF) / 0x4000;
  while (nBanks_ < used && nBanks_ < 32) nBanks_ <<= 1;
  const uint32_t size = nBanks_ * 0x4000;
  if (rom.size == size) {
    rom_ = rom;
  } else {
    rom_.data = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (rom_.data) {
      rom_.size = size;
      memset(rom_.data, 0xFF, size);
      memcpy(rom_.data, rom.data, rom.size < size ? rom.size : size);
    }
    freeRom(rom);
  }
  writeControl(0xFF, false);
}

SunriseIde::~SunriseIde() {
  dev_[0].eject();
  dev_[1].eject();
  freeRom(rom_);
}

void SunriseIde::reset() {
  writeControl(0xFF, false);   // as at power-on
  sel_ = 0;
  softReset_ = false;
  dev_[0].reset();
  dev_[1].reset();
}

void SunriseIde::writeControl(uint8_t v, bool doRemap) {
  control_ = v;
  regs_ = v & 1;
  // bank = bits 7..3 reversed (bit 7 is bit 0 of the bank)
  uint32_t b = 0;
  for (int i = 0; i < 5; i++)
    if (v & (0x80 >> i)) b |= 1u << i;
  b &= nBanks_ - 1;
  const uint8_t* next_ = rom_.data ? rom_.data + b * 0x4000 : nullptr;
  bank_ = next_;
  if (doRemap) mb_.remap();
}

const uint8_t* SunriseIde::readBlock(int b) {
  if (!bank_) return nullptr;
  if (b == 2) return bank_;
  if (b == 3 && !regs_) return bank_ + 0x2000;   // with the registers on, 7C00..7EFF is I/O
  return nullptr;
}

uint8_t SunriseIde::readReg(int reg) {
  if (reg == 14) reg = 7;   // alternate status
  if (softReset_) return reg == 7 ? 0xFF : 0x7F;
  if (reg == 0) return dev_[sel_].readData() & 0xFF;
  uint8_t r = dev_[sel_].readReg(reg);
  if (reg == 6) r = (r & 0xEF) | (sel_ ? 0x10 : 0x00);
  return r;
}

void SunriseIde::writeReg(int reg, uint8_t v) {
  if (softReset_) {
    if (reg == 14 && !(v & 0x04)) softReset_ = false;
    return;
  }
  if (reg == 0) {
    dev_[sel_].writeData((uint16_t)(v << 8) | v);
  } else if (reg == 14 && (v & 0x04)) {   // SRST
    softReset_ = true;
    dev_[0].reset();
    dev_[1].reset();
  } else {
    if (reg == 6) sel_ = (v & 0x10) ? 1 : 0;
    dev_[sel_].writeReg(reg, v);
  }
}

uint8_t SunriseIde::read(uint16_t a) {
  if (regs_ && (a & 0x3E00) == 0x3C00) {
    if (a & 1) return readLatch_;
    const uint16_t v = dev_[sel_].readData();
    readLatch_ = v >> 8;
    return v & 0xFF;
  }
  if (regs_ && (a & 0x3F00) == 0x3E00) return readReg(a & 0xF);
  if (a >= 0x4000 && a < 0x8000 && bank_) return bank_[a & 0x3FFF];
  return 0xFF;
}

void SunriseIde::write(uint16_t a, uint8_t v) {
  if ((a & 0xBF04) == 0x0104) {
    const bool changed = (v & 1) != (control_ & 1) || ((v ^ control_) & 0xF8);
    writeControl(v, changed);
    return;
  }
  if (regs_ && (a & 0x3E00) == 0x3C00) {
    if (a & 1) dev_[sel_].writeData((uint16_t)(v << 8) | writeLatch_);
    else writeLatch_ = v;
    return;
  }
  if (regs_ && (a & 0x3F00) == 0x3E00) writeReg(a & 0xF, v);
}

}  // namespace msx
