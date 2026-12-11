// Builds the 480x320 image Display.cpp would send to the LCD (scaled and sharp)
#include <stdio.h>
#include <stdlib.h>
#include "../../src/Display.h"
#include "../../src/lcd.h"
static uint16_t screen[320][480];
void lcdPush(int x, int y, int w, int h, const uint16_t* p, int stride) {
  for (int r = 0; r < h; r++) for (int i = 0; i < w; i++) screen[y + r][x + i] = p[r * stride + i];
}
void lcdFill(int x, int y, int w, int h, uint16_t c) {
  c = (c << 8) | (c >> 8);
  for (int r = 0; r < h; r++) for (int i = 0; i < w; i++) screen[y + r][x + i] = c;
}
static void save(const char* n) {
  FILE* f = fopen(n, "wb"); fprintf(f, "P6 480 320 255\n");
  for (int y = 0; y < 320; y++) for (int x = 0; x < 480; x++) {
    uint16_t c = screen[y][x]; c = (c << 8) | (c >> 8);
    uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
int main(int argc, char** argv) {
  // argv[1] = 512xN PPM frame made by test_host; argv[2] = 1 if the lines are 512 wide
  FILE* f = fopen(argv[1], "rb"); int w, h; fscanf(f, "P6 %d %d 255", &w, &h); fgetc(f);
  msx::Frame* q = (msx::Frame*)calloc(1, sizeof(msx::Frame));
  const bool wide = atoi(argv[2]);
  q->lines = h; q->text80 = argc > 4 && atoi(argv[4]);
  for (int y = 0; y < h; y++) {
    q->wide[y] = wide;
    for (int x = 0; x < 512; x++) {
      uint8_t p[3]; fread(p, 1, 3, f);
      uint16_t c = ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3); c = (c << 8) | (c >> 8);
      if (wide) q->pix[y][x] = c; else if (!(x & 1)) q->pix[y][x / 2] = c;
      if (x == 0 && y == 0) q->border = c;
    }
  }
  display::begin();
  display::setScale(display::Scale::SCALED); display::sendNow(q);
  char n[256]; snprintf(n, sizeof n, "%s_scaled.ppm", argv[3]); save(n);
  display::setScale(display::Scale::SHARP); display::sendNow(q);
  snprintf(n, sizeof n, "%s_sharp.ppm", argv[3]); save(n);
  return 0;
}
