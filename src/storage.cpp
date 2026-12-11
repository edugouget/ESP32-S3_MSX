// storage.cpp - the /openmsx folder on the SD card (see storage.h)
#include "storage.h"

#include <vector>

#include "cbios_embedded.h"
#include "config.h"
#include "debug.h"
#include "keyboard_test_rom.h"
#include "lcd.h"
#include "machines.h"
#include "sd_card.h"

namespace storage {

namespace {

const char* const SETTINGS_FILE = "/openmsx/emulator.cfg";
const char* const SETTINGS_FILE_OLD = "/openmsx/emulador.cfg";
const char* const TOUCH_FILE = "/openmsx/touch.cal";
const char* const TOUCH_FILE_OLD = "/openmsx/toque.cal";
const char* const README_FILE = "/openmsx/README.txt";

const char README[] =
    "MSX emulator for the ESP32-S3 - the emulator folder on the SD card\r\n"
    "\r\n"
    "bios/cbios/   C-BIOS (free BIOS). Written by the emulator if missing.\r\n"
    "bios/         original BIOS ROMs (optional, to have MSX-BASIC):\r\n"
    "                MSX2:  msx2.rom + msx2ext.rom\r\n"
    "                MSX2+: msx2p.rom + msx2pext.rom\r\n"
    "                MSX1:  msx.rom\r\n"
    "                disk.rom = Philips style disk ROM (optional)\r\n"
    "roms/         cartridges (.rom .mx1 .mx2). Subfolders can be used.\r\n"
    "              Wrong mapper? Put it in the name: [KONAMI] [SCC] [ASCII8] [ASCII16]\r\n"
    "              MSX-DOS 2 cartridge: \"DOS2\" in the name (e.g. MSXDOS22.ROM)\r\n"
    "disks/        floppy disk images .dsk (360 or 720 KB)\r\n"
    "hds/          hard disk images for the Sunrise IDE interface (the menu creates a formatted one)\r\n"
    "cmos/         RTC memory of each MSX2/2+ machine (SET SCREEN, SET BEEP...), written by the emulator\r\n"
    "machines/     one machine per .txt file: name, model and the slot of each ROM,\r\n"
    "              RAM and disk (see the examples). Edit them or create others freely.\r\n"
    "              Sunrise IDE: \"ide = 3-3 sunrise/nextor.rom\" (ROM in bios/sunrise)\r\n"
    "emulator.cfg  settings (delete it to go back to the defaults)\r\n"
    "touch.cal     touch calibration (delete it to calibrate again)\r\n"
    "\r\n"
    "Nothing outside this folder is changed by the emulator.\r\n";

// Keys and values of the old Portuguese emulador.cfg
struct OldKey {
  const char *oldKey, *newKey;
};
const OldKey OLD_KEYS[] = {{"tela", "screen"},          {"maquina", "machine"}, {"cartucho1", "cartridge1"},
                           {"cartucho2", "cartridge2"}, {"discoA", "diskA"},    {"discoB", "diskB"},
                           {"margem80", "margin80"},    {"idioma", "language"}};

struct Setting {
  String key, value;
};
std::vector<Setting> settings;
bool settingsChanged = false;
String disksFolder = DIR_DISKS, machinesFolder = DIR_MACHINES;

fs::FS& sd() { return sdcard::fs(); }

bool isDir(const char* p) {
  fs::File f = sd().open(p, "r");
  const bool r = f && f.isDirectory();
  if (f) f.close();
  return r;
}

bool makeDir(const char* p) {
  if (sd().exists(p)) {
    if (isDir(p)) return true;
    fs::File f = sd().open(p, "r");
    uint8_t head[16] = {};
    const size_t size = f ? f.size() : 0;
    const size_t n = f ? f.read(head, sizeof(head)) : 0;
    if (f) f.close();
    if (size != 0) {
      // A file with content where the folder should be: it is not deleted (the card's files are kept)
      DBG(DBG_SYS, "SD: %s exists but is NOT a folder (%u byte file) - kept", p, (unsigned)size);
      if (n) DBG_HEX(DBG_SYS, "SD: start of the file", head, n);
      return false;
    }
    // An EMPTY file (0 bytes) with the name of an emulator folder: left over from an interrupted
    // copy. Nothing to lose: replace it with the folder.
    const bool ok = sd().remove(p) && sd().mkdir(p) && isDir(p);
    DBG(DBG_SYS, "SD: %s was an empty file -> replaced by a folder: %s", p, ok ? "ok" : "FAILED");
    return ok;
  }
  const bool ok = sd().mkdir(p) && isDir(p);
  DBG(DBG_SYS, "SD: create folder %s: %s", p, ok ? "ok" : "FAILED");
  return ok;
}

// Writes a whole file safely: first to .tmp, then renames it
bool writeFile(const String& path, const uint8_t* data, size_t size) {
  const String tmp = path + ".tmp";
  if (sd().exists(tmp)) sd().remove(tmp);   // left over from an interrupted write (ours only)
  fs::File f = sd().open(tmp, "w");
  if (!f) return false;
  size_t done = 0;
  while (done < size) {
    const size_t n = f.write(data + done, size - done > 4096 ? 4096 : size - done);
    if (!n) break;
    done += n;
  }
  f.close();
  if (done != size) {
    sd().remove(tmp);
    return false;
  }
  if (sd().exists(path)) sd().remove(path);
  return sd().rename(tmp, path);
}

// The new folder, or the old Portuguese one if only that exists on the card
String pickFolder(const char* newDir, const char* oldDir) {
  return !sd().exists(newDir) && isDir(oldDir) ? String(oldDir) : String(newDir);
}

bool readSettingsFile(const char* path) {
  fs::File f = sd().open(path, "r");
  if (!f) return false;
  String line;
  auto process = [&]() {
    line.trim();
    const int eq = line.indexOf('=');
    if (eq > 0 && line[0] != '#') {
      String k = line.substring(0, eq), v = line.substring(eq + 1);
      k.trim();
      v.trim();
      settings.push_back({k, v});
    }
    line = "";
  };
  while (f.available()) {
    const char c = f.read();
    if (c == '\n') process();
    else if (c != '\r') line += c;
  }
  process();
  f.close();
  return true;
}

}  // namespace

String disksDir() { return disksFolder; }
String machinesDir() { return machinesFolder; }

bool prepare() {
  if (!sdcard::mounted()) return false;
  LcdLock lock;
  disksFolder = pickFolder(DIR_DISKS, DIR_DISKS_OLD);
  machinesFolder = pickFolder(DIR_MACHINES, DIR_MACHINES_OLD);
  bool ok = makeDir(DIR_ROOT) && makeDir(DIR_BIOS) && makeDir(DIR_ROMS) && makeDir(disksFolder.c_str()) &&
            makeDir(machinesFolder.c_str()) && makeDir(DIR_HDS) &&
            makeDir(DIR_CMOS);
  const String cbiosDir = String(DIR_BIOS) + "/cbios";
  ok = ok && makeDir(cbiosDir.c_str());
  if (!ok) return false;

  // C-BIOS: writes only the missing files (the existing ones stay as they are)
  int written = 0;
  for (const auto& a : cbios::FILES) {
    const String c = cbiosDir + "/" + a.name;
    if (sd().exists(c)) continue;
    if (!writeFile(c, a.data, a.size)) {
      DBG(DBG_SYS, "SD: failed to write %s", c.c_str());
      return false;
    }
    written++;
  }
  // Default machines: only the missing ones (edited or deleted by the user stay as they are;
  // to get a default one back, delete its file and restart)
  for (int i = 0; i < machines::numDefaults(); i++) {
    const auto& m = machines::defaultFile(i);
    const String c = machinesFolder + "/" + m.name;
    if (sd().exists(c)) continue;
    if (writeFile(c, (const uint8_t*)m.text, strlen(m.text))) written++;
  }
  // Keyboard test cartridge (our own code): written only if missing
  const String test = String(DIR_ROMS) + "/" + kbtest::NAME;
  if (!sd().exists(test)) {
    uint8_t* img = (uint8_t*)calloc(1, kbtest::ROM_SIZE);
    if (img) {
      memcpy(img, kbtest::START, sizeof(kbtest::START));
      if (writeFile(test, img, kbtest::ROM_SIZE)) written++;
      free(img);
    }
  }
  if (!sd().exists(README_FILE)) writeFile(README_FILE, (const uint8_t*)README, sizeof(README) - 1);
  DBG(DBG_SYS, "SD: /openmsx ready (%d file(s) written; disks in %s, machines in %s)", written, disksFolder.c_str(),
      machinesFolder.c_str());
  return true;
}

// ---------------------------------------------------------------- settings
void loadSettings() {
  settings.clear();
  settingsChanged = false;
  if (!sdcard::mounted()) return;
  LcdLock lock;
  if (readSettingsFile(SETTINGS_FILE)) {
    DBG(DBG_SYS, "Settings: %s read (machine=%s)", SETTINGS_FILE, setting("machine", "").c_str());
    return;
  }
  // Old emulador.cfg (Portuguese keys): translated; emulator.cfg is written at the next save
  if (!readSettingsFile(SETTINGS_FILE_OLD)) return;
  for (auto& s : settings) {
    for (const auto& k : OLD_KEYS)
      if (s.key == k.oldKey) s.key = k.newKey;
    if (s.key == "screen") s.value = s.value == "nitida" ? "sharp" : "scaled";
  }
  settingsChanged = true;
  DBG(DBG_SYS, "Settings: read the old %s", SETTINGS_FILE_OLD);
}

String setting(const char* key, const char* defaultValue) {
  for (const auto& a : settings)
    if (a.key == key) return a.value;
  return defaultValue;
}

int settingInt(const char* key, int defaultValue) {
  const String v = setting(key, "");
  return v.length() ? v.toInt() : defaultValue;
}

void setSetting(const char* key, const String& value) {
  for (auto& a : settings) {
    if (a.key == key) {
      if (a.value != value) {
        a.value = value;
        settingsChanged = true;
      }
      return;
    }
  }
  settings.push_back({key, value});
  settingsChanged = true;
}

bool saveSettings() {
  if (!settingsChanged || !sdcard::mounted()) return false;
  String txt = "# MSX emulator ESP32-S3 - settings (delete this file to go back to the defaults)\r\n";
  for (const auto& a : settings) txt += a.key + "=" + a.value + "\r\n";
  LcdLock lock;
  const bool ok = writeFile(SETTINGS_FILE, (const uint8_t*)txt.c_str(), txt.length());
  if (ok) settingsChanged = false;
  DBG(DBG_SYS, "Settings: %s %s (machine=%s)", SETTINGS_FILE, ok ? "saved" : "NOT saved", setting("machine", "").c_str());
  return ok;
}

// ---------------------------------------------------------------- touch
bool readCalibration(uint16_t cal[5]) {
  if (!sdcard::mounted()) return false;
  LcdLock lock;
  fs::File f = sd().open(TOUCH_FILE, "r");
  if (!f) f = sd().open(TOUCH_FILE_OLD, "r");
  if (!f) return false;
  String s = f.readString();
  f.close();
  int n = 0, start = 0;
  for (int i = 0; i <= (int)s.length() && n < 5; i++) {
    if (i == (int)s.length() || s[i] == ' ' || s[i] == ',' || s[i] == '\n' || s[i] == '\r') {
      if (i > start) cal[n++] = (uint16_t)s.substring(start, i).toInt();
      start = i + 1;
    }
  }
  return n == 5;
}

bool writeCalibration(const uint16_t cal[5]) {
  if (!sdcard::mounted()) return false;
  char txt[64];
  const int n = snprintf(txt, sizeof(txt), "%u %u %u %u %u\r\n", cal[0], cal[1], cal[2], cal[3], cal[4]);
  LcdLock lock;
  return writeFile(TOUCH_FILE, (const uint8_t*)txt, n);
}

}  // namespace storage
