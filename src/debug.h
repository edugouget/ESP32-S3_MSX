#pragma once
#include <Arduino.h>

// ---------------------------------------------------------------------------
// Depuração pela Serial (UART0, porta "COM", 115200).
//
// Cada linha sai como:  [   12345 ms][USB ] mensagem
// Categorias podem ser ligadas/desligadas em tempo de execução pelos
// comandos da Serial (digite 'h' no monitor) ou mudando os padrões abaixo.
// Para desligar tudo na compilação: -DDEBUG_ENABLED=0 no platformio.ini.
// ---------------------------------------------------------------------------

#ifndef DEBUG_ENABLED
#define DEBUG_ENABLED 1
#endif

enum DebugCat : uint8_t {
  DBG_SYS = 1 << 0,   // boot, memória, tasks
  DBG_USB = 1 << 1,   // enumeração, interfaces, erros USB
  DBG_DESC = 1 << 2,  // dump dos descritores HID (report descriptor)
  DBG_RAW = 1 << 3,   // relatório HID cru (hex) a cada pacote
  DBG_KEY = 1 << 4,   // eventos de tecla decodificados
  DBG_BTN = 1 << 5,   // botões físicos
  DBG_UI = 1 << 6,    // displays / I2C / tempo de desenho
};

// RAW (cada relatório USB em hex) fica DESLIGADO por padrão: com mouse são ~100 linhas/s,
// mais do que a serial de 115200 aguenta, e a impressão trava a task do USB (o mouse e o
// teclado da ponte BLE ficam lentos). Ligue com !r só para depurar.
// Emulador MSX: sem DBG_KEY/DBG_DESC por padrão (cada tecla na Serial atrasaria a task do USB)
constexpr uint8_t DEBUG_DEFAULT_MASK = DBG_SYS | DBG_USB | DBG_UI;

extern volatile uint8_t g_debugMask;

// Cria o mutex da Serial. Chamar no início do setup(), antes de criar tasks.
void debugBegin();
// Segura a Serial só para quem chamou (outras tasks esperam para imprimir).
// Usado na transferência de arquivos, para log nenhum se misturar aos dados.
void debugLock();
void debugUnlock();

const char *debugCatName(uint8_t cat);
void debugPrintf(uint8_t cat, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
// Linha crua (sem prefixo), protegida pelo mesmo mutex. Usada pelo @ST.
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
