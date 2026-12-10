#include <stdarg.h>
#include "../../src/debug.h"
#include "../../src/disco_sd.h"
#include "../../src/lcd.h"
volatile uint8_t g_debugMask = 0xFF;
std::string g_raizSd;
void debugPrintf(uint8_t, const char* fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
void debugHexDump(uint8_t, const char*, const uint8_t*, size_t) {}
TravaLcd::TravaLcd() {}
TravaLcd::~TravaLcd() {}
namespace discosd { static fs::FS fsHost; bool montado() { return true; } fs::FS& sistema() { return fsHost; } }
