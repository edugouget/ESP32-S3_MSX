#pragma once
/*
  msx_keyboard.h - USB (HID) keyboard -> MSX keyboard matrix (11 rows x 8 columns).

  Mapping by POSITION (international MSX layout, like openMSX "positional"):
    Letter/number/symbol keys          -> same position on the MSX
    Shift / Ctrl / CapsLock            -> SHIFT / CTRL / CAPS
    Left Alt                           -> GRAPH          Right Alt (AltGr) -> CODE
    F1..F5                             -> F1..F5         F6 -> SELECT        F7 -> STOP
    Home / Insert / Delete / Backspace -> HOME / INS / DEL / BS
    End / Pause                        -> STOP           Page Up -> SELECT
    Arrows / numeric keypad            -> MSX arrows / numeric keypad
    F12                                -> opens the emulator menu
*/
#include <stdint.h>

namespace msx { class MSXMotherBoard; }

namespace msx_keyboard {

struct State {
  uint8_t matrix[11];   // bit 0 = pressed
  uint8_t joy[2];       // bit 1 = pressed
};

// Reads the USB keyboard events and builds the matrix. Returns true if F12 (menu) was pressed.
bool update(State& s);
void releaseAll();

// Arrows + Space/M become joystick 1 (the arrows stop being keys)
void setJoystick(bool on);
bool joystick();

}  // namespace msx_keyboard
