#pragma once
#include <Arduino.h>

#include "HIDReportParser.h"   // MouseInput

// Minimal USB Host driver for an HID keyboard (boot protocol) on the ESP32-S3.
// Runs in two tasks on core 0 and delivers events through a queue.

struct KeyEvent {
  uint8_t keycode;    // HID usage (0x04 = 'a' ...)
  uint8_t modifiers;  // bitmask: bit0 LCtrl, 1 LShift, 2 LAlt, 3 LGui, 4..7 right side
  bool pressed;       // true = pressed, false = released
  char ascii;         // printable character (US layout) or 0
};

struct KeyboardStatus {
  bool connected;
  uint16_t vid;
  uint16_t pid;
  uint8_t modifiers;
  uint8_t keys[6];
  bool capsLock;
  bool numLock;
  bool scrollLock;
  uint32_t reports;  // HID reports received
  uint32_t errors;   // transfer errors
};

// A USB device with at least one open HID interface (to show on the screen)
struct UsbDevice {
  uint8_t addr;
  uint16_t vid, pid;
  char name[32];      // USB "product" (or manufacturer, or "VID:PID")
  bool keyboard, mouse, media;
};

namespace UsbKeyboard {
// Installs the USB Host and starts the tasks. Call once in setup().
bool begin();

// Takes an event from the queue (does not block). Returns false if empty.
bool poll(KeyEvent &ev);

// Copy of the current state (thread-safe).
KeyboardStatus status();

// true if there is an HID interface that is NOT a boot keyboard (mouse, etc.) and no keyboard.
// (Non-HID devices give no notice: the HID library only reports HID interfaces.)
bool otherDevice();

// Prints USB counters and state on Serial (SYS category).
void printStats();

// Bridge mode (USB HID -> BLE app). With callbacks set, the reports go to them and the
// keyboard does NOT generate local keys (nor change Caps/Num: the PC decides, through
// setLeds). The callbacks run in the USB driver task (core 0): keep them fast.
// Pass nullptr to all three to go back to normal.
using KeyboardCb = void (*)(const uint8_t *report8);   // boot: [mods][0][6 keys]
using MouseCb = void (*)(const MouseInput &m);
using MediaCb = void (*)(const uint16_t *usages, size_t n);
void bridgeMode(KeyboardCb keyboard, MouseCb mouse, MediaCb media);

// LEDs coming from the PC through the bridge (bit0 Num, bit1 Caps, bit2 Scroll): updates
// the state and lights the LEDs of the physical keyboard.
void setLeds(uint8_t leds);

// Copies the list of connected USB devices. Returns how many.
int devices(UsbDevice *out, int max);

// Short name of special keys (Enter, F1, arrows...) or nullptr.
const char *keyName(uint8_t keycode);
}  // namespace UsbKeyboard
