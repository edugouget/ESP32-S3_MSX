#pragma once
/*
  Display.h - Takes the MSX frames to the 480x320 LCD (its own task on core 0).

  Resolution adaptation (the MSX2 has 512 pixel lines and 212 lines; the LCD is 480x320):
    - Vertical: 1.5x (212 -> 318 lines, 192 -> 288), every pair of lines becomes three.
    - 256 pixel lines (SCREEN 1..5, 8, 10..12): 1.5x -> 384 pixels, centered.
    - 512 pixel lines (SCREEN 6 and 7): 512 -> 480, joining 16 pixels into 15 (the two pixels
      of each join are blended, nothing disappears). The same in both scales.
    - TEXT2 (80 columns, SCREEN 0 WIDTH 80): the text fills exactly the middle 480 pixels of
      the 512 pixel line; it is shrunk to leave a margin on each side (setMargin80).
  "Sharp" scale: no enlargement (256 -> 256; 1 line = 1 line).

  The LCD SPI (20 MHz) cannot send 60 full frames per second: only the lines that changed
  since the last frame sent are transmitted. If the LCD falls behind, frames are skipped
  (the emulator keeps running in real time).
*/
#include <Arduino.h>

#include "msx/VDP.h"

namespace display {

enum class Scale : uint8_t { SCALED, SHARP };

bool begin();                         // allocates the frames and creates the task
msx::Frame* frameToDraw();            // free frame for the emulator to draw (nullptr: skip)
void frameReady(msx::Frame* f);       // hands over the drawn frame
void pause(bool paused);              // pauses the task (the menu uses the LCD directly)
void redrawAll();                     // the next frame is sent whole
void setScale(Scale s);
Scale scale();
// Margin (pixels on each side) of the 80 column mode: the 480 text columns are shrunk
// to 480 - 2 x margin (the panel hides a few pixels at the edges). 0 = 1:1, no margin.
void setMargin80(int pixels);
int margin80();
uint32_t lcdFramesPerSecond();        // frames sent to the LCD in the last second

#ifdef HOST_TEST
void sendNow(const msx::Frame* f);    // test on the PC (tools/host_test)
#endif

}  // namespace display
