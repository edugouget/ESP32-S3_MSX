// emulator.cpp - see emulator.h
#include "emulator.h"

#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "Display.h"
#include "audio.h"
#include "config.h"
#include "debug.h"
#include "lang.h"
#include "lcd.h"
#include "menu.h"
#include "msx_keyboard.h"
#include "sd_card.h"
#include "storage.h"

namespace emulator {

namespace {

using namespace msx;

// The machines come from the machines folder (machines.cpp). C-BIOS is free and the firmware
// writes it to the card (storage.cpp); the original BIOS ROMs must be copied by the user (see README).
// Default machine names in the old order (old settings with "machine=<number>")
const char* const OLD_MACHINE[] = {"01_msx2p_cbios.txt", "02_msx2_cbios.txt", "03_msx1_cbios.txt",
                                   "11_msx2p_original.txt", "12_msx2_original.txt", "13_msx1_original.txt"};

// Machine used when the saved one is missing or does not start: the MSX2 with C-BIOS
constexpr const char* DEFAULT_MACHINE = "02_msx2_cbios.txt";

MSXMotherBoard* mb = nullptr;
int currentMachine_ = -1;
String machineFile_;   // file in the machines folder of the machine in use
String cartPath_[2];
String diskPath_[2];
String hdPath_;

msx_keyboard::State keys;
int16_t* audioBuf = nullptr;
int64_t nextFrame = 0;
uint32_t frameCount = 0, drawnCount = 0, secondStart = 0;
int touchCount = 0;
bool cmosPending = false;   // the MSX changed its RTC memory and it was not saved yet
uint32_t cmosChangedMs = 0;

bool exists(const String& path) {
  if (!sdcard::mounted()) return false;
  LcdLock lock;
  return sdcard::fs().exists(path);
}

// Reads a whole file into PSRAM
bool loadFile(const String& path, RomImage& rom, uint32_t maxSize, String& error) {
  rom = RomImage();
  if (!sdcard::mounted()) {
    error = TR("No SD card", "Sem cartao SD");
    return false;
  }
  LcdLock lock;
  fs::File f = sdcard::fs().open(path, "r");
  if (!f || f.isDirectory()) {
    error = String(TR("File not found: ", "Arquivo nao encontrado: ")) + path;
    return false;
  }
  const size_t size = f.size();
  if (size == 0 || size > maxSize) {
    error = String(TR("Invalid size: ", "Tamanho invalido: ")) + path;
    f.close();
    return false;
  }
  // Size rounded up to 8 KB (the mappers switch 8 KB banks)
  const size_t allocated = (size + 0x1FFF) & ~0x1FFF;
  uint8_t* d = (uint8_t*)heap_caps_malloc(allocated, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!d) {
    error = String(TR("Out of memory for ", "Sem memoria para ")) + path;
    f.close();
    return false;
  }
  memset(d, 0xFF, allocated);
  const size_t got = f.read(d, size);
  f.close();
  if (got != size) {
    heap_caps_free(d);
    error = String(TR("Error reading ", "Erro lendo ")) + path;
    return false;
  }
  rom.data = d;
  rom.size = size;
  DBG(DBG_SYS, "Loaded %s (%u bytes)", path.c_str(), (unsigned)size);
  return true;
}

// Settings in /openmsx/emulator.cfg (nothing in the internal flash)
void savePrefs() {
  storage::setSetting("machine", machineFile_);
  storage::setSetting("cartridge1", cartPath_[0]);
  storage::setSetting("cartridge2", cartPath_[1]);
  storage::setSetting("diskA", diskPath_[0]);
  storage::setSetting("diskB", diskPath_[1]);
  storage::setSetting("hd", hdPath_);
  storage::setSetting("screen", display::scale() == display::Scale::SHARP ? "sharp" : "scaled");
  storage::setSetting("joystick", msx_keyboard::joystick() ? "1" : "0");
  storage::setSetting("margin80", String(display::margin80()));   // pixels on each side in the 80 column mode
  storage::setSetting("language", lang::code());
  storage::saveSettings();
}

// RTC memory of the machine in use: /openmsx/cmos/<machine file without .txt>.cmos (52 bytes,
// one nibble per byte, like the 4 blocks of 13 registers of the RP5C01)
String cmosPath() {
  String base = machineFile_;
  if (base.endsWith(".txt") || base.endsWith(".TXT")) base.remove(base.length() - 4);
  return String(DIR_CMOS) + "/" + base + ".cmos";
}

void loadCmos() {
  cmosPending = false;
  if (!mb || !mb->hasRtc() || !sdcard::mounted()) return;
  uint8_t data[MSXMotherBoard::RTC_BYTES];
  LcdLock lock;
  const String path = cmosPath();
  fs::File f = sdcard::fs().open(path, "r");
  if (!f) return;   // first time: the BIOS fills in its defaults
  const bool ok = f.size() == sizeof(data) && f.read(data, sizeof(data)) == sizeof(data);
  f.close();
  if (ok) {
    mb->setRtc(data);
    mb->clearRtcChanged();
    DBG(DBG_SYS, "CMOS: %s loaded", path.c_str());
  } else {
    DBG(DBG_SYS, "CMOS: %s has the wrong size - ignored", path.c_str());
  }
}

void saveCmos() {
  cmosPending = false;
  if (!mb || !mb->hasRtc() || !sdcard::mounted()) return;
  uint8_t data[MSXMotherBoard::RTC_BYTES];
  mb->getRtc(data);
  LcdLock lock;
  const String path = cmosPath();
  if (!sdcard::fs().exists(DIR_CMOS)) sdcard::fs().mkdir(DIR_CMOS);
  fs::File f = sdcard::fs().open(path, "w");
  const bool ok = f && f.write(data, sizeof(data)) == sizeof(data);
  if (f) f.close();
  DBG(DBG_SYS, "CMOS: %s %s", path.c_str(), ok ? "saved" : "NOT saved");
}

// Saves the RTC memory if the MSX changed it (before switching machines or opening the menu)
void flushCmos() {
  if (mb && (cmosPending || mb->rtcChanged())) {
    mb->clearRtcChanged();
    saveCmos();
  }
}

String fileNameOf(const String& c) {
  const int i = c.lastIndexOf('/');
  return i >= 0 ? c.substring(i + 1) : c;
}

void errorScreen(const String& title, const String& msg) { menu::message(title.c_str(), msg.c_str(), true); }

}  // namespace

void reloadMachines() {
  machines::load();
  currentMachine_ = machines::find(machineFile_);
}
int numMachines() { return machines::count(); }
const machines::Def& machine(int i) { return machines::get(i); }
int currentMachine() { return currentMachine_; }

bool machineAvailable(int i) {
  if (i < 0 || i >= machines::count()) return false;
  const machines::Def& m = machines::get(i);
  if (m.error.length()) return false;
  for (const auto& p : m.parts)
    if (p.type != PartType::RAM && !p.optional && !exists(p.file)) return false;
  return true;
}

bool switchMachine(int i, String& error) {
  if (i < 0 || i >= machines::count()) return false;
  const machines::Def& def = machines::get(i);
  if (def.error.length()) {
    error = def.file + ": " + def.error;
    return false;
  }
  MachineConfig cfg;
  cfg.model = def.model;
  memcpy(cfg.expanded, def.expanded, sizeof(cfg.expanded));
  memcpy(cfg.cartSlot, def.cartSlot, sizeof(cfg.cartSlot));
  auto freeAll = [&]() {
    for (int k = 0; k < cfg.nParts; k++) freeRom(cfg.parts[k].rom);
  };
  for (const auto& p : def.parts) {
    if (cfg.nParts >= MachineConfig::MAX_PARTS) break;
    Part& q = cfg.parts[cfg.nParts];
    q = Part();
    q.type = p.type;
    q.ps = p.ps;
    q.ss = p.ss;
    q.base = p.base;
    q.fdc = p.fdc;
    q.ramKb = p.ramKb;
    if (p.type != PartType::RAM) {
      // Disk ROM: 16 KB with the WD2793; up to 64 KB (16 KB banks) with the TC8566AF; IDE: 512 KB
      const uint32_t maxSize = p.type == PartType::IDE    ? 0x80000
                               : p.type != PartType::DISK ? 0x10000 - p.base
                               : p.fdc == FdcStyle::TC8566AF ? 0x10000
                                                             : 0x4000;
      String e;
      if (!loadFile(p.file, q.rom, maxSize, e)) {
        if (!p.optional) {
          error = e;
          freeAll();
          return false;
        }
        DBG(DBG_SYS, "Optional part missing: %s", e.c_str());
        continue;   // a missing optional part: the machine starts without it
      }
    }
    cfg.nParts++;
  }

  flushCmos();   // the RTC memory of the machine that is leaving
  delete mb;
  mb = new MSXMotherBoard(cfg);
  freeAll();   // (the board already took what it uses; leftovers are freed)
  if (!mb->ok()) {
    error = TR("Not enough memory for the machine", "Sem memoria para a maquina");
    delete mb;
    mb = nullptr;
    return false;
  }
  currentMachine_ = i;
  machineFile_ = def.file;
  loadCmos();   // before the reset: the BIOS reads its settings from the RTC at boot
  DBG(DBG_SYS, "Machine: %s [%s] (free internal heap %u, free PSRAM %u)", def.name.c_str(), def.file.c_str(),
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  // Puts the cartridges, disks and hard disk back
  for (int n = 0; n < 2; n++) {
    if (cartPath_[n].length()) {
      String e;
      if (!loadCartridge(n, cartPath_[n].c_str(), e)) cartPath_[n] = "";
    }
    if (diskPath_[n].length() && !insertDisk(n, diskPath_[n].c_str())) diskPath_[n] = "";
  }
  if (hdPath_.length() && mb->hasIde() && !mb->insertHd(0, hdPath_.c_str())) hdPath_ = "";
  mb->reset();
  savePrefs();
  return true;
}

bool loadCartridge(int n, const char* path, String& error) {
  if (!mb) return false;
  if (!mb->hasCartridgeSlot(n)) {
    error = String(TR("This machine has no cartridge ", "Esta maquina nao tem o cartucho ")) + String(n + 1);
    return false;
  }
  RomImage rom;
  if (!loadFile(path, rom, 4 * 1024 * 1024, error)) return false;
  const RomType type = romTypeFromName(path);
  mb->insertCartridge(n, rom, type);
  cartPath_[n] = path;
  DBG(DBG_SYS, "Cartridge %d: %s (mapper %s)", n + 1, path, romTypeName(mb->cartridge(n)->type()));
  savePrefs();
  return true;
}

void ejectCartridge(int n) {
  if (mb) mb->ejectCartridge(n);
  cartPath_[n] = "";
  savePrefs();
}

String cartridgeName(int n) {
  if (!mb || !mb->cartridge(n)) return "";
  return fileNameOf(cartPath_[n]) + " (" + romTypeName(mb->cartridge(n)->type()) + ")";
}

bool hasDiskInterface() { return mb && mb->hasDiskInterface(); }

bool insertDisk(int drive, const char* path) {
  if (!mb || !mb->insertDisk(drive, path)) return false;
  diskPath_[drive] = path;
  savePrefs();
  return true;
}

void ejectDisk(int drive) {
  if (mb) mb->ejectDisk(drive);
  diskPath_[drive] = "";
  savePrefs();
}

bool hasIde() { return mb && mb->hasIde(); }

bool insertHd(const char* path) {
  if (!mb || !mb->insertHd(0, path)) return false;
  hdPath_ = path;
  savePrefs();
  return true;
}

void ejectHd() {
  if (mb) mb->ejectHd(0);
  hdPath_ = "";
  savePrefs();
}

String hdName() { return mb ? String(mb->hdName(0)) : String(); }

String diskName(int drive) { return mb ? String(mb->diskName(drive)) : String(); }

void reset() {
  if (mb) mb->reset();
}

void saveSettings() { savePrefs(); }

bool begin() {
  // (the settings were read in setup(), before the first message, for the language)
  machines::load();
  // "machine" = file in the machines folder (old versions saved a number)
  String saved = storage::setting("machine");
  // (only a value that is all digits: the file names also start with digits, "12_msx2_original.txt")
  bool oldNumber = saved.length() > 0;
  for (size_t k = 0; k < saved.length(); k++) oldNumber &= isdigit((unsigned char)saved[k]) != 0;
  if (oldNumber) {
    const int n = atoi(saved.c_str());
    saved = n >= 0 && n < (int)(sizeof(OLD_MACHINE) / sizeof(OLD_MACHINE[0])) ? OLD_MACHINE[n] : "";
  }
  // The last machine used; if there is none (or it is gone), the MSX2 with C-BIOS
  const int cbios2 = machines::find(DEFAULT_MACHINE);
  int m = saved.length() ? machines::find(saved) : -1;
  if (m < 0) DBG(DBG_SYS, "Saved machine \"%s\" not found in %s", saved.c_str(), storage::machinesDir().c_str());
  if (m < 0) m = cbios2;
  if (m < 0) m = 0;
  cartPath_[0] = storage::setting("cartridge1");
  cartPath_[1] = storage::setting("cartridge2");
  diskPath_[0] = storage::setting("diskA");
  diskPath_[1] = storage::setting("diskB");
  hdPath_ = storage::setting("hd");
  display::setScale(storage::setting("screen") == "sharp" ? display::Scale::SHARP : display::Scale::SCALED);
  msx_keyboard::setJoystick(storage::settingInt("joystick", 0) != 0);
  display::setMargin80(storage::settingInt("margin80", 12));

  audioBuf = (int16_t*)heap_caps_malloc((AUDIO_RATE / 50 + 8) * sizeof(int16_t), MALLOC_CAP_INTERNAL);

  if (!sdcard::mounted()) {
    errorScreen(TR("No SD card", "Sem cartao SD"),
                String(TR("The emulator keeps everything on the card, in the /openmsx folder (created "
                          "automatically). Insert a FAT32/exFAT card and restart. ",
                          "O emulador guarda tudo no cartao, na pasta /openmsx (criada "
                          "automaticamente). Coloque um cartao FAT32/exFAT e reinicie. ")) +
                    sdcard::error());
  }
  // Tries the saved machine; if it fails (missing file, error in the machine file), the MSX2
  // with C-BIOS, and then the first one that starts
  String error;
  if (!switchMachine(m, error)) {
    DBG(DBG_SYS, "Machine %s: %s - trying %s", saved.c_str(), error.c_str(), DEFAULT_MACHINE);
    bool ok = cbios2 >= 0 && cbios2 != m && switchMachine(cbios2, error);
    for (int i = 0; i < machines::count() && !ok; i++) {
      if (i != m && i != cbios2 && machineAvailable(i)) ok = switchMachine(i, error);
    }
    if (!ok) {
      errorScreen(TR("MSX BIOS not found", "BIOS do MSX nao encontrada"),
                  TR("C-BIOS should be in /openmsx/bios/cbios on the SD card. Check that the card "
                     "accepts writes and restart.",
                     "O C-BIOS deveria estar em /openmsx/bios/cbios no cartao SD. Verifique se o "
                     "cartao aceita gravacao e reinicie."));
      return false;
    }
  }
  nextFrame = esp_timer_get_time();
  secondStart = millis();
  return true;
}

void step() {
  if (!mb) {
    // No machine: only the menu
    menu::open();
    return;
  }
  // Keyboard and joystick
  const bool menuRequested = msx_keyboard::update(keys);
  mb->setMatrix(keys.matrix);
  mb->setJoystick(0, keys.joy[0]);
  mb->setJoystick(1, keys.joy[1]);

  // A touch on the screen opens the menu (read every 6 frames: the touch shares the SPI with the LCD)
  bool touched = false;
  if (++touchCount >= 6) {
    touchCount = 0;
    int x, y;
    touched = lcdTouch(x, y);
  }
  if (menuRequested || touched) {
    flushCmos();
    menu::open();
    msx_keyboard::releaseAll();
    nextFrame = esp_timer_get_time();
    return;
  }

  // One frame (drawn only if the LCD already took the previous one)
  msx::Frame* f = display::frameToDraw();
  const bool withSound = audio::active() && audioBuf;
  const int samples = mb->pal() ? AUDIO_RATE / 50 : AUDIO_RATE / 60;
  mb->runFrame(f, f != nullptr, withSound ? audioBuf : nullptr, samples, AUDIO_RATE);
  if (f) {
    display::frameReady(f);
    drawnCount++;
  }
  frameCount++;

  // Real time: I2S blocks when its buffer is full; without sound, waits on the clock
  if (withSound) {
    audio::write(audioBuf, samples);
  } else {
    const int64_t period = mb->pal() ? 20000 : 16683;
    nextFrame += period;
    const int64_t now = esp_timer_get_time();
    const int64_t left = nextFrame - now;
    if (left > 0) {
      if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
      while (esp_timer_get_time() < nextFrame) {}
    } else if (left < -100000) {
      nextFrame = now;   // too late: does not try to catch up
    }
  }

  const uint32_t nowMs = millis();
  // RTC memory: saved 1 s after the MSX stops changing it (SET SCREEN writes several registers)
  if (mb->rtcChanged()) {
    mb->clearRtcChanged();
    cmosPending = true;
    cmosChangedMs = nowMs;
  } else if (cmosPending && nowMs - cmosChangedMs >= 1000) {
    saveCmos();
  }
  if (nowMs - secondStart >= 5000) {
    DBG(DBG_SYS, "Emulation: %lu frames/s, drawn %lu/s, LCD %lu/s",
        (unsigned long)(frameCount * 1000 / (nowMs - secondStart)),
        (unsigned long)(drawnCount * 1000 / (nowMs - secondStart)), (unsigned long)display::lcdFramesPerSecond());
    frameCount = drawnCount = 0;
    secondStart = nowMs;
  }
}

}  // namespace emulator
