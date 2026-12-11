#pragma once
/*
  machines.h - Descriptions of the MSX machines in text files, in /openmsx/machines on the card
  (a simplified equivalent of the XML files in openMSX's share/machines).

  One .txt file per machine, one "key = value" line per item; '#' starts a comment.
  ROM files are relative to /openmsx/bios (or full paths, starting with /).

    name       = MSX2 (C-BIOS)        name shown in the menu
    model      = MSX2                 MSX1, MSX2 or MSX2+ (chooses the VDP)
    rom        = 0   0000 cbios/cbios_main_msx2.rom
    rom        = 0   8000 cbios/cbios_logo_msx2.rom  optional
    rom        = 3-0 0000 cbios/cbios_sub.rom
    ram        = 3-2 256              slot and size in KB (memory mapper)
    disk       = 3-1 cbios/cbios_disk.rom national   (or philips, tc8566af, microsol)
    ide        = 3-3 sunrise/nextor.rom             Sunrise IDE interface (ROM up to 512 KB)
    cartridge1 = 1                    cartridge slots (default 1 and 2)
    cartridge2 = 2                    ("none": the machine has no such cartridge)

  Slot: "p" (primary) or "p-s" (secondary: slot p becomes expanded). The ROM address is in
  hexadecimal (0000, 4000, 8000 or C000). "optional" at the end: the machine starts without
  that file.

  Files written by older versions, in Portuguese, are still accepted: nome, modelo, disco,
  cartucho1, cartucho2, opcional and nenhum mean the same as the English words.
*/
#include <Arduino.h>

#include <vector>

#include "msx/MSXMotherBoard.h"

namespace machines {

struct PartDef {
  msx::PartType type = msx::PartType::ROM;
  uint8_t ps = 0, ss = 0;
  uint16_t base = 0;
  String file;           // full path on the card
  uint32_t ramKb = 0;
  msx::FdcStyle fdc = msx::FdcStyle::PHILIPS;
  bool optional = false;
};

struct Def {
  String file;           // file name in the machines folder (identifies the machine)
  String name;
  msx::Model model = msx::Model::MSX2;
  std::vector<PartDef> parts;
  bool expanded[4] = {false, false, false, false};
  uint8_t cartSlot[2][2] = {{1, 0}, {2, 0}};   // {primary, secondary}; primary 0xFF = no cartridge
  String error;          // not empty: the file has an error and the machine cannot be used
};

// Parses the text of a machine file. false = error (in def.error, with the line number).
bool parse(const String& text, Def& def);

// Reads all .txt files of the machines folder (in alphabetical order). Without a card or
// without any file, uses the default machines built into the firmware.
void load();
int count();
const Def& get(int i);
int find(const String& file);   // -1 if not found

// Default machine files (the firmware writes the missing ones to the machines folder)
struct DefaultFile {
  const char* name;
  const char* text;
};
int numDefaults();
const DefaultFile& defaultFile(int i);

}  // namespace machines
