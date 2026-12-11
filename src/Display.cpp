// Display.cpp - adapts the MSX frames to the 480x320 LCD (see Display.h)
#include "Display.h"

#include <esp_heap_caps.h>
#include <string.h>

#include "config.h"
#include "debug.h"
#include "lcd.h"

namespace display {

namespace {

constexpr int BATCH_LINES = 24;   // LCD lines per transfer (24 x 480 x 2 = 23 KB)

msx::Frame* q_[3] = {};
msx::Frame* prev_ = nullptr;     // what is on the LCD now (MSX resolution)
volatile int pending_ = -1, inUse_ = -1, drawing_ = -1;
portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t task_ = nullptr;
volatile bool paused_ = false;
volatile bool force_ = true;
volatile Scale scale_ = Scale::SCALED;
volatile int margin80_ = 12;
// TEXT2 shrink table (480 -> 480 - 2 x margin): source pixel and whether it blends with the next
int marginTab_ = -1;
uint16_t src80_[LCD_WIDTH];
bool mix80_[LCD_WIDTH];
uint16_t* batch_ = nullptr;
uint16_t tmpLine_[LCD_WIDTH];
volatile uint32_t fps_ = 0;
uint32_t fpsCount_ = 0, fpsStart_ = 0;

// State of the last transfer (changed = redraw everything)
uint16_t prevBorder_ = 0;
uint16_t prevLines_ = 0;
bool prevText80_ = false;
bool prevWide_ = false;
Scale prevScale_ = Scale::SCALED;

inline uint16_t swap16(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
inline uint16_t blend(uint16_t a, uint16_t b) {   // average of two colors (swapped bytes)
  if (a == b) return a;   // (the formula below would lose the lowest bit of each color)
  const uint16_t x = swap16(a), y = swap16(b);
  return swap16((uint16_t)(((x & 0xF7DE) >> 1) + ((y & 0xF7DE) >> 1)));
}

// Horizontal geometry of an MSX line on the LCD
struct Geo {
  int x0, w;   // area on the LCD
};
Geo geometry(bool wide, bool text80, Scale e) {
  if (wide) return {0, 480};
  return e == Scale::SCALED ? Geo{48, 384} : Geo{112, 256};
}

void prepareMargin80(int m) {
  if (m == marginTab_) return;
  const int w = LCD_WIDTH - 2 * m;
  for (int x = 0; x < w; x++) {
    // center of destination pixel x, in source pixels: ((2x + 1) * 480 - w) / (2w)
    const int num = (2 * x + 1) * 480 - w, den = 2 * w;
    int i = num / den;
    const int f4 = (num % den) * 4 / den;   // fraction in quarters
    if (f4 >= 3) i++;
    if (i > 479) i = 479;
    src80_[x] = (uint16_t)i;
    mix80_[x] = (f4 == 1 || f4 == 2) && i < 479;
  }
  marginTab_ = m;
}

// Converts an MSX line into an LCD line (480 pixels, with the borders)
void convertLine(const uint16_t* src, bool wide, bool text80, Scale e, uint16_t border, uint16_t* dst) {
  if (wide && text80 && marginTab_ > 0) {
    // 80 columns with margin: 480 -> 480 - 2 x margin (blending neighbors where it falls between two)
    const int m = marginTab_, w = LCD_WIDTH - 2 * m;
    const uint16_t* s = src + 16;
    for (int i = 0; i < m; i++) dst[i] = dst[LCD_WIDTH - 1 - i] = border;
    for (int x = 0; x < w; x++) {
      const uint16_t a = s[src80_[x]];
      dst[m + x] = mix80_[x] ? blend(a, s[src80_[x] + 1]) : a;
    }
    return;
  }
  if (wide) {
    // 512 pixels do not fit 1:1: in both scales they become 480 without losing anything (only
    // TEXT2 without margin goes 1:1, because the text fills exactly 480 pixels)
    if (text80) {
      memcpy(dst, src + 16, 480 * sizeof(uint16_t));   // cuts only the border (16 pixels on each side)
    } else {
      // 512 -> 480: every 16 pixels become 15 (the middle ones are blended)
      for (int b = 0; b < 32; b++) {
        const uint16_t* s = src + b * 16;
        uint16_t* d = dst + b * 15;
        for (int i = 0; i < 7; i++) d[i] = s[i];
        d[7] = blend(s[7], s[8]);
        for (int i = 8; i < 15; i++) d[i] = s[i + 1];
      }
    }
    return;
  }
  const Geo g = geometry(false, text80, e);
  for (int i = 0; i < g.x0; i++) dst[i] = border;
  for (int i = g.x0 + g.w; i < 480; i++) dst[i] = border;
  uint16_t* d = dst + g.x0;
  if (e == Scale::SHARP) {
    memcpy(d, src, 256 * sizeof(uint16_t));
  } else {
    for (int i = 0; i < 128; i++) {   // 2 pixels -> 3
      d[0] = src[0];
      d[1] = src[0];
      d[2] = src[1];
      d += 3;
      src += 2;
    }
  }
}

// LCD span (x) affected by pixels [a, b] of an MSX line
void lcdSpan(int a, int b, bool wide, bool text80, Scale e, int& x0, int& x1) {
  if (wide && text80 && marginTab_ > 0) {
    const int m = marginTab_, w = LCD_WIDTH - 2 * m;
    x0 = m + (a - 16) * w / 480 - 1;
    x1 = m + (b - 16) * w / 480 + 1;
  } else if (wide) {
    if (text80) { x0 = a - 16; x1 = b - 16; }
    else { x0 = a * 15 / 16 - 1; x1 = b * 15 / 16 + 1; }
  } else {
    const Geo g = geometry(false, text80, e);
    if (e == Scale::SHARP) { x0 = g.x0 + a; x1 = g.x0 + b; }
    else { x0 = g.x0 + a * 3 / 2; x1 = g.x0 + b * 3 / 2 + 1; }
  }
  if (x0 < 0) x0 = 0;
  if (x1 > 479) x1 = 479;
}

// LCD lines of an MSX line: [y, y + n)
inline void lcdLines(int l, int lines, Scale e, int& y, int& n) {
  if (e == Scale::SHARP) {
    y = (LCD_HEIGHT - lines) / 2 + l;
    n = 1;
  } else {
    const int top = (LCD_HEIGHT - lines * 3 / 2) / 2;
    y = top + (l * 3) / 2;
    n = ((l + 1) * 3) / 2 - (l * 3) / 2;
  }
}

void send(const msx::Frame* q) {
  const Scale e = scale_;
  if (margin80_ != marginTab_) {
    prepareMargin80(margin80_);
    force_ = true;
  }
  const int lines = q->lines;
  if (e != prevScale_ || q->text80 != prevText80_ || lines != prevLines_ || q->wide[lines / 2] != prevWide_) {
    // first and last column with a color other than the border (middle line)
    const int lm = lines / 2, width = q->wide[lm] ? 512 : 256;
    int p0 = -1, p1 = -1;
    for (int x = 0; x < width; x++)
      if (q->pix[lm][x] != q->border) { if (p0 < 0) p0 = x; p1 = x; }
    DBG(DBG_UI, "LCD: scale %s, %d lines, text80 %d, wide line %d, margin80 %d, content x=%d..%d",
        e == Scale::SHARP ? "sharp" : "scaled", lines, q->text80, q->wide[lm], marginTab_, p0, p1);
    prevWide_ = q->wide[lm];
  }
  bool all = force_ || q->border != prevBorder_ || lines != prevLines_ || q->text80 != prevText80_ ||
              e != prevScale_;
  force_ = false;

  if (all) {
    // Top and bottom margins in the border color
    int yTop, n;
    lcdLines(0, lines, e, yTop, n);
    int yEnd, nEnd;
    lcdLines(lines - 1, lines, e, yEnd, nEnd);
    yEnd += nEnd;
    const uint16_t border = swap16(q->border);
    if (yTop > 0) lcdFill(0, 0, LCD_WIDTH, yTop, border);
    if (yEnd < LCD_HEIGHT) lcdFill(0, yEnd, LCD_WIDTH, LCD_HEIGHT - yEnd, border);
    prevBorder_ = q->border;
    prevLines_ = lines;
    prevText80_ = q->text80;
    prevScale_ = e;
  }

  // Groups consecutive changed lines and sends each group at once
  int l = 0;
  while (l < lines) {
    int gx0 = 480, gx1 = -1, gFirst = l, gLcdLines = 0;
    int nGroup = 0;
    while (l < lines) {
      const uint16_t* a = q->pix[l];
      const uint16_t* b = prev_->pix[l];
      const bool wide = q->wide[l];
      const int width = wide ? 512 : 256;
      int p = 0, u = -1;
      if (all || wide != prev_->wide[l]) {
        p = 0;
        u = width - 1;
      } else {
        while (p < width && a[p] == b[p]) p++;
        if (p < width) {
          u = width - 1;
          while (a[u] == b[u]) u--;
        }
      }
      if (u < 0) break;   // unchanged line: closes the group
      int x0, x1;
      if (all || wide != prev_->wide[l]) { x0 = 0; x1 = 479; }
      else lcdSpan(p, u, wide, q->text80, e, x0, x1);
      int y, n;
      lcdLines(l, lines, e, y, n);
      if (gLcdLines + n > BATCH_LINES) break;
      if (x0 < gx0) gx0 = x0;
      if (x1 > gx1) gx1 = x1;
      gLcdLines += n;
      nGroup++;
      l++;
    }
    if (nGroup == 0) {   // line l did not change
      l++;
      continue;
    }
    // Builds the rectangle [gx0, gx1] x (group lines) and sends it
    const int w = gx1 - gx0 + 1;
    int yFirst, nTmp;
    lcdLines(gFirst, lines, e, yFirst, nTmp);
    int batchLine = 0;
    for (int i = 0; i < nGroup; i++) {
      const int ln = gFirst + i;
      convertLine(q->pix[ln], q->wide[ln], q->text80, e, q->border, tmpLine_);
      int y, n;
      lcdLines(ln, lines, e, y, n);
      for (int k = 0; k < n; k++) memcpy(batch_ + (size_t)(batchLine++) * w, tmpLine_ + gx0, w * sizeof(uint16_t));
      // keeps what was sent
      memcpy(prev_->pix[ln], q->pix[ln], (q->wide[ln] ? 512 : 256) * sizeof(uint16_t));
      prev_->wide[ln] = q->wide[ln];
    }
    lcdPush(gx0, yFirst, w, batchLine, batch_, w);
  }

  fpsCount_++;
  const uint32_t now = millis();
  if (now - fpsStart_ >= 1000) {
    fps_ = fpsCount_;
    fpsCount_ = 0;
    fpsStart_ = now;
  }
}

void taskFn(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (paused_) continue;
    portENTER_CRITICAL(&mux_);
    const int idx = pending_;
    pending_ = -1;
    inUse_ = idx;
    portEXIT_CRITICAL(&mux_);
    if (idx >= 0) send(q_[idx]);
    portENTER_CRITICAL(&mux_);
    inUse_ = -1;
    portEXIT_CRITICAL(&mux_);
  }
}

}  // namespace

bool begin() {
  for (auto& q : q_) {
    q = (msx::Frame*)heap_caps_calloc(1, sizeof(msx::Frame), MALLOC_CAP_SPIRAM);
    if (!q) return false;
  }
  prev_ = (msx::Frame*)heap_caps_calloc(1, sizeof(msx::Frame), MALLOC_CAP_SPIRAM);
  batch_ = (uint16_t*)heap_caps_malloc(LCD_WIDTH * BATCH_LINES * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!prev_ || !batch_) return false;
  return xTaskCreatePinnedToCore(taskFn, "lcd", 6144, nullptr, 3, &task_, 0) == pdPASS;
}

msx::Frame* frameToDraw() {
  msx::Frame* q = nullptr;
  portENTER_CRITICAL(&mux_);
  // Draws only if the LCD already took the previous frame (otherwise the work would be thrown away)
  if (pending_ < 0 && !paused_) {
    for (int i = 0; i < 3; i++) {
      if (i != inUse_ && i != pending_) {
        drawing_ = i;
        q = q_[i];
        break;
      }
    }
  }
  portEXIT_CRITICAL(&mux_);
  return q;
}

void frameReady(msx::Frame* q) {
  if (!q) return;
  portENTER_CRITICAL(&mux_);
  pending_ = drawing_;
  drawing_ = -1;
  portEXIT_CRITICAL(&mux_);
  xTaskNotifyGive(task_);
}

void pause(bool paused) {
  if (paused) {
    paused_ = true;
    for (;;) {
      portENTER_CRITICAL(&mux_);
      const bool idle = inUse_ < 0;
      pending_ = -1;
      portEXIT_CRITICAL(&mux_);
      if (idle) break;
      delay(2);
    }
  } else {
    force_ = true;
    paused_ = false;
  }
}

void redrawAll() { force_ = true; }
void setScale(Scale e) {
  scale_ = e;
  force_ = true;
  DBG(DBG_UI, "Screen: scale %s", e == Scale::SHARP ? "sharp 1:1" : "scaled 1.5x");
}
Scale scale() { return scale_; }
void setMargin80(int pixels) {
  if (pixels < 0) pixels = 0;
  if (pixels > 60) pixels = 60;
  margin80_ = pixels;
  force_ = true;
}
int margin80() { return margin80_; }
uint32_t lcdFramesPerSecond() { return fps_; }

#ifdef HOST_TEST
void sendNow(const msx::Frame* q) { send(q); }
#endif

}  // namespace display
