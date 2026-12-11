#pragma once
/*
  emulator.h - Connects the MSX to the hardware: chooses the machine, loads BIOS/cartridges/disks
  from the SD card, runs one frame at a time in real time and opens the menu (F12 or a touch).
*/
#include <Arduino.h>

#include "machines.h"
#include "msx/MSXMotherBoard.h"

namespace emulator {

// Machines described in the machines folder (see machines.h)
void reloadMachines();           // reads the folder again (the menu calls it when opening the list)
int numMachines();
const machines::Def& machine(int i);
int currentMachine();            // -1 if the current one is gone from the folder
bool machineAvailable(int i);    // file without errors and required ROMs on the card

bool begin();                    // after the LCD, the SD card and USB
void step();                     // one frame

bool switchMachine(int i, String& error);
bool loadCartridge(int n, const char* path, String& error);
void ejectCartridge(int n);
String cartridgeName(int n);
bool hasDiskInterface();
bool insertDisk(int drive, const char* path);
void ejectDisk(int drive);
String diskName(int drive);
// Sunrise IDE interface ("ide =" part of the machine file): image of the master hard disk
bool hasIde();
bool insertHd(const char* path);
void ejectHd();
String hdName();
void reset();
void saveSettings();   // scale, joystick, machine, cartridges, disks, HD and language

}  // namespace emulator
