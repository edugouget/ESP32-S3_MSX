#pragma once
/*
  storage.h - The /openmsx folder on the SD card: everything the emulator uses lives there
  (nothing in the internal flash).

    /openmsx/bios/cbios/   C-BIOS (written by the firmware if missing)
    /openmsx/bios/         original BIOS ROMs (msx2.rom, msx2ext.rom, disk.rom...) - optional
    /openmsx/roms/         cartridges (.rom .mx1 .mx2)
    /openmsx/disks/        floppy disk images (.dsk)
    /openmsx/hds/          hard disk images (Sunrise IDE interface)
    /openmsx/cmos/         RTC memory (BIOS settings) of each MSX2/2+ machine, <machine>.cmos
    /openmsx/machines/     machine descriptions (.txt, see machines.h)
    /openmsx/emulator.cfg  settings (machine, cartridges, disks, screen, joystick, language)
    /openmsx/touch.cal     touch calibration
    /openmsx/README.txt    explains the folders

  Cards prepared by older versions (in Portuguese) keep working: the folders "discos" and
  "maquinas" are used when they exist, and emulador.cfg and toque.cal are read when the new
  files are missing. Nothing old is renamed or deleted.

  The rest of the card is never touched: the card is never formatted and no file outside
  /openmsx is created, changed or deleted. Inside /openmsx, files that already exist are kept
  as well (only what is missing is created).
*/
#include <Arduino.h>

namespace storage {

// Creates the folders and writes the missing files. Call after mounting the SD card.
// Returns false if the card is not mounted or did not accept writes.
bool prepare();

// Folders that may still have their old Portuguese name on the card
String disksDir();
String machinesDir();

// ---- Settings in /openmsx/emulator.cfg ("key=value" lines)
void loadSettings();
String setting(const char* key, const char* defaultValue = "");
int settingInt(const char* key, int defaultValue);
void setSetting(const char* key, const String& value);
bool saveSettings();                  // writes only if something changed

// ---- Touch calibration in /openmsx/touch.cal
bool readCalibration(uint16_t cal[5]);
bool writeCalibration(const uint16_t cal[5]);

}  // namespace storage
