#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// Debug output on the Serial port (UART0, "COM" port, 115200).
//
// Each line looks like:  [   12345 ms][USB ] message
// Categories are turned on or off by changing the default mask below.
// To remove everything at compile time: -DDEBUG_ENABLED=0 in platformio.ini.
// ---------------------------------------------------------------------------

#ifndef DEBUG_ENABLED
#define DEBUG_ENABLED 1
#endif

enum DebugCat : uint8_t {
  DBG_SYS = 1 << 0,   // boot, memory, tasks
  DBG_USB = 1 << 1,   // enumeration, interfaces, USB errors
  DBG_DESC = 1 << 2,  // dump of the HID report descriptors
  DBG_RAW = 1 << 3,   // raw HID report (hex) of every packet; also IDE and FDC sectors
  DBG_KEY = 1 << 4,   // decoded key events
  DBG_BTN = 1 << 5,   // physical buttons
  DBG_UI = 1 << 6,    // LCD, screen scale and menu
};

// RAW is OFF by default: it can print hundreds of lines per second, more than a 115200 Serial
// can take, and printing would stall the USB task. DBG_KEY and DBG_DESC are off as well (each
// key on the Serial would delay the USB task).
constexpr uint8_t DEBUG_DEFAULT_MASK = DBG_SYS | DBG_USB | DBG_UI;

extern volatile uint8_t g_debugMask;

// Creates the Serial mutex. Call it at the start of setup(), before creating tasks.
void debugBegin();
// Holds the Serial for the caller only (other tasks wait to print).
void debugLock();
void debugUnlock();

const char *debugCatName(uint8_t cat);
void debugPrintf(uint8_t cat, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
// Raw line (no prefix), protected by the same mutex.
void debugRawLine(const char *line);
void debugHexDump(uint8_t cat, const char *label, const uint8_t *data, size_t len);

#if DEBUG_ENABLED
#define DBG(cat, fmt, ...)                                              \
  do {                                                                  \
    if (g_debugMask & (cat)) debugPrintf((cat), fmt, ##__VA_ARGS__);    \
  } while (0)
#define DBG_HEX(cat, label, data, len)                                  \
  do {                                                                  \
    if (g_debugMask & (cat)) debugHexDump((cat), (label), (data), (len)); \
  } while (0)
#else
#define DBG(cat, fmt, ...) do {} while (0)
#define DBG_HEX(cat, label, data, len) do {} while (0)
#endif
