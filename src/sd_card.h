#pragma once
/*
  sd_card.h - microSD card through SdFat (FAT16, FAT32 and exFAT), seen as a regular fs::FS.

  The Arduino-ESP32 SD library uses the ESP-IDF FatFs, which is built without exFAT.
  SdFat reads all three formats; this adapter wraps it in the same fs::FS / File interface
  as FFat, so the rest of the code does not change.

  - Every operation goes through a (recursive) lock: safe from more than one task.
  - The card shares the SPI bus with the LCD and the touch (SHARED_SPI: one transaction per operation).
  - Long UTF-8 names (USE_UTF8_LONG_NAMES in platformio.ini), as in FFat.
*/
#include <Arduino.h>
#include <FS.h>

class SPIClass;

namespace sdcard {

// Mounts the card (its own CS, SPI already started). false = no card or invalid format.
bool mount(uint8_t csPin, SPIClass& spi, uint32_t frequencyHz);

bool mounted();

// Checks the reader (call from time to time): mounts a card inserted with the board on,
// unmounts one that was removed and remounts if the card was swapped.
// 1 = card mounted now, -1 = card removed, 0 = nothing changed.
int check();
fs::FS& fs();                 // the card as an fs::FS (valid only while mounted())
const char* fsType();         // "FAT16", "FAT32", "exFAT" or "?"
const char* error();          // description of the last mount error
uint32_t frequency();         // SPI speed in use (Hz); may be lower than requested

uint64_t totalBytes();
// Used space. In the task that mounted the card it is recalculated on the spot; in other
// tasks it returns the last calculated value, without touching the card.
uint64_t usedBytes();

}  // namespace sdcard
