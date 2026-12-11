#include <stdarg.h>
#include "../../src/debug.h"
#include "../../src/sd_card.h"
#include "../../src/lcd.h"
volatile uint8_t g_debugMask = 0xFF;
std::string g_sdRoot;
void debugPrintf(uint8_t, const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
void debugHexDump(uint8_t, const char*, const uint8_t*, size_t) {}
LcdLock::LcdLock() {}
LcdLock::~LcdLock() {}
namespace sdcard { static fs::FS fsHost; bool mounted() { return true; } fs::FS& fs() { return fsHost; } }
