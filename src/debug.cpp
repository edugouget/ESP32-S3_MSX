#include "debug.h"

#include <stdarg.h>

volatile uint8_t g_debugMask = DEBUG_DEFAULT_MASK;

// Várias tasks escrevem na Serial: o mutex evita linhas misturadas.
static SemaphoreHandle_t s_lock = nullptr;

void debugBegin() {
  if (!s_lock) s_lock = xSemaphoreCreateRecursiveMutex();
}
// Recursivo: quem segura o lock (ex.: transferência de arquivo) ainda pode imprimir.
void debugLock() {
  if (!s_lock) debugBegin();
  xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}
void debugUnlock() { xSemaphoreGiveRecursive(s_lock); }
static void lock() { debugLock(); }
static void unlock() { debugUnlock(); }

const char *debugCatName(uint8_t cat) {
  switch (cat) {
    case DBG_SYS: return "SYS ";
    case DBG_USB: return "USB ";
    case DBG_DESC: return "DESC";
    case DBG_RAW: return "RAW ";
    case DBG_KEY: return "KEY ";
    case DBG_BTN: return "BTN ";
    case DBG_UI: return "UI  ";
    default: return "??? ";
  }
}

void debugPrintf(uint8_t cat, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  lock();
  Serial.printf("[%8lu ms][%s] %s\n", (unsigned long)millis(), debugCatName(cat), buf);
  unlock();
}

void debugHexDump(uint8_t cat, const char *label, const uint8_t *data, size_t len) {
  lock();
  Serial.printf("[%8lu ms][%s] %s (%u bytes)\n", (unsigned long)millis(), debugCatName(cat), label,
                (unsigned)len);
  for (size_t off = 0; off < len; off += 16) {
    Serial.printf("            %04X: ", (unsigned)off);
    for (size_t i = 0; i < 16; i++) {
      if (off + i < len) Serial.printf("%02X ", data[off + i]);
      else Serial.print("   ");
    }
    Serial.print(" |");
    for (size_t i = 0; i < 16 && off + i < len; i++) {
      const char c = data[off + i];
      Serial.print((c >= 0x20 && c < 0x7F) ? c : '.');
    }
    Serial.println("|");
  }
  unlock();
}

void debugRawLine(const char *line) {
  lock();
  Serial.println(line);
  unlock();
}
