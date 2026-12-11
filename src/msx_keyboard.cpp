// msx_keyboard.cpp - USB keyboard -> MSX matrix (see msx_keyboard.h)
#include "msx_keyboard.h"

#include <string.h>

#include "usb_keyboard.h"

namespace msx_keyboard {

namespace {

// (row << 4) | bit; 0xFF = no MSX key
#define K(l, b) (uint8_t)(((l) << 4) | (b))
constexpr uint8_t NO_KEY = 0xFF;

uint8_t table[256];
bool tableReady = false;

void buildTable() {
  memset(table, NO_KEY, sizeof(table));
  // Letters: A..Z (HID 0x04..0x1D)
  const uint8_t letters[26] = {K(2, 6), K(2, 7), K(3, 0), K(3, 1), K(3, 2), K(3, 3), K(3, 4), K(3, 5), K(3, 6),
                              K(3, 7), K(4, 0), K(4, 1), K(4, 2), K(4, 3), K(4, 4), K(4, 5), K(4, 6), K(4, 7),
                              K(5, 0), K(5, 1), K(5, 2), K(5, 3), K(5, 4), K(5, 5), K(5, 6), K(5, 7)};
  for (int i = 0; i < 26; i++) table[0x04 + i] = letters[i];
  // 1..9, 0 (HID 0x1E..0x27)
  for (int i = 0; i < 9; i++) table[0x1E + i] = (i + 1) < 8 ? K(0, i + 1) : K(1, i + 1 - 8);
  table[0x27] = K(0, 0);
  table[0x28] = K(7, 7);   // Enter -> RETURN
  table[0x29] = K(7, 2);   // Esc
  table[0x2A] = K(7, 5);   // Backspace -> BS
  table[0x2B] = K(7, 3);   // Tab
  table[0x2C] = K(8, 0);   // Space
  table[0x2D] = K(1, 2);   // -
  table[0x2E] = K(1, 3);   // =
  table[0x2F] = K(1, 5);   // [
  table[0x30] = K(1, 6);   // ]
  table[0x31] = K(1, 4);   // backslash
  table[0x32] = K(1, 4);   // # (ISO keyboards)
  table[0x33] = K(1, 7);   // ;
  table[0x34] = K(2, 0);   // '
  table[0x35] = K(2, 1);   // `
  table[0x36] = K(2, 2);   // ,
  table[0x37] = K(2, 3);   // .
  table[0x38] = K(2, 4);   // /
  table[0x39] = K(6, 3);   // CapsLock -> CAPS
  table[0x3A] = K(6, 5);   // F1
  table[0x3B] = K(6, 6);   // F2
  table[0x3C] = K(6, 7);   // F3
  table[0x3D] = K(7, 0);   // F4
  table[0x3E] = K(7, 1);   // F5
  table[0x3F] = K(7, 6);   // F6 -> SELECT
  table[0x40] = K(7, 4);   // F7 -> STOP
  table[0x48] = K(7, 4);   // Pause -> STOP
  table[0x49] = K(8, 2);   // Insert
  table[0x4A] = K(8, 1);   // Home
  table[0x4B] = K(7, 6);   // Page Up -> SELECT
  table[0x4C] = K(8, 3);   // Delete
  table[0x4D] = K(7, 4);   // End -> STOP
  table[0x4F] = K(8, 7);   // Right
  table[0x50] = K(8, 4);   // Left
  table[0x51] = K(8, 6);   // Down
  table[0x52] = K(8, 5);   // Up
  // Numeric keypad
  table[0x54] = K(9, 2);   // /
  table[0x55] = K(9, 0);   // *
  table[0x56] = K(10, 5);  // -
  table[0x57] = K(9, 1);   // +
  table[0x58] = K(7, 7);   // Enter
  table[0x59] = K(9, 4);   // 1
  table[0x5A] = K(9, 5);   // 2
  table[0x5B] = K(9, 6);   // 3
  table[0x5C] = K(9, 7);   // 4
  table[0x5D] = K(10, 0);  // 5
  table[0x5E] = K(10, 1);  // 6
  table[0x5F] = K(10, 2);  // 7
  table[0x60] = K(10, 3);  // 8
  table[0x61] = K(10, 4);  // 9
  table[0x62] = K(9, 3);   // 0
  table[0x63] = K(10, 7);  // .
  table[0x85] = K(10, 6);  // , (ABNT2 numeric keypad)
  table[0x64] = K(2, 5);   // extra key of ISO/ABNT2 keyboards (\|) -> MSX "dead" key
  table[0x87] = K(2, 4);   // ABNT2 /? -> /
  tableReady = true;
}

uint8_t pressed_[32];     // bitset of the pressed HID keys
uint8_t releaseLater_[32]; // released in the same frame they were pressed
uint8_t pressedNow_[32];
bool joystick_ = false;

inline bool hasBit(const uint8_t* s, uint8_t k) { return s[k >> 3] & (1 << (k & 7)); }
inline void setBit(uint8_t* s, uint8_t k) { s[k >> 3] |= (1 << (k & 7)); }
inline void clearBit(uint8_t* s, uint8_t k) { s[k >> 3] &= ~(1 << (k & 7)); }

inline void press(State& e, uint8_t k) {
  if (k != NO_KEY) e.matrix[k >> 4] &= ~(1 << (k & 7));
}

}  // namespace

void setJoystick(bool on) { joystick_ = on; }
bool joystick() { return joystick_; }

void releaseAll() {
  memset(pressed_, 0, sizeof(pressed_));
  memset(releaseLater_, 0, sizeof(releaseLater_));
  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {}
}

bool update(State& e) {
  if (!tableReady) buildTable();
  bool menu = false;

  // Keys pressed and released in the previous frame: released now
  for (int i = 0; i < 32; i++) pressed_[i] &= ~releaseLater_[i];
  memset(releaseLater_, 0, sizeof(releaseLater_));
  memset(pressedNow_, 0, sizeof(pressedNow_));

  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {
    if (ev.keycode == 0x45) {   // F12: menu
      if (ev.pressed) menu = true;
      continue;
    }
    if (ev.pressed) {
      setBit(pressed_, ev.keycode);
      setBit(pressedNow_, ev.keycode);
    } else if (hasBit(pressedNow_, ev.keycode)) {
      setBit(releaseLater_, ev.keycode);   // the MSX must see the key in at least 1 frame
    } else {
      clearBit(pressed_, ev.keycode);
    }
  }
  const KeyboardStatus st = UsbKeyboard::status();
  if (!st.connected) memset(pressed_, 0, sizeof(pressed_));

  memset(e.matrix, 0xFF, sizeof(e.matrix));
  e.joy[0] = e.joy[1] = 0;
  for (int k = 4; k < 256; k++) {
    if (!hasBit(pressed_, k)) continue;
    if (joystick_) {
      switch (k) {
        case 0x52: e.joy[0] |= 0x01; continue;   // up
        case 0x51: e.joy[0] |= 0x02; continue;   // down
        case 0x50: e.joy[0] |= 0x04; continue;   // left
        case 0x4F: e.joy[0] |= 0x08; continue;   // right
        case 0x2C: e.joy[0] |= 0x10; break;      // space: button A (and space)
        case 0x10: e.joy[0] |= 0x20; break;      // M: button B (and M)
        default: break;
      }
    }
    press(e, table[k]);
  }
  // Modifiers (bit0 LCtrl, 1 LShift, 2 LAlt, 3 LGui, 4 RCtrl, 5 RShift, 6 RAlt, 7 RGui)
  const uint8_t m = st.connected ? st.modifiers : 0;
  if (m & 0x22) press(e, K(6, 0));   // SHIFT
  if (m & 0x11) press(e, K(6, 1));   // CTRL
  if (m & 0x04) press(e, K(6, 2));   // GRAPH
  if (m & 0x40) press(e, K(6, 4));   // CODE
  return menu;
}

}  // namespace msx_keyboard
