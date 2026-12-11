#pragma once
/*
  menu.h - The emulator menu on the LCD (F12 or a touch on the screen).
  Keyboard navigation (arrows, Enter, Esc, PgUp/PgDn) or touch (touch the item).
*/

namespace menu {

void open();
// Notice screen. wait = waits for a key/touch.
void message(const char* title, const char* text, bool wait);

}  // namespace menu
