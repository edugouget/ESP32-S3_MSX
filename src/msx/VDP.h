#pragma once
/*
  VDP.h - The MSX video processor (equivalent to openMSX's VDP/VDPCmdEngine/SpriteChecker,
  simplified for the ESP32-S3).

  - TMS9918 (MSX1), V9938 (MSX2) and V9958 (MSX2+, YJK modes of SCREEN 10/11/12).
  - All modes: TEXT1, TEXT2 (80 columns, with blinking), MULTICOLOR, GRAPHIC1..7.
  - Sprite modes 1 and 2 (8 per line, color per line, CC/IC), collision and 5th/9th sprite.
  - Command engine (HMMC, YMMM, HMMM, HMMV, LMMC, LMCM, LMMM, LMMV, LINE, SRCH, PSET,
    POINT) executed at once (without the real VDP timing).
  - Draws line by line into a Frame at the MSX resolution (256 or 512 pixels per line,
    up to 212 lines). The adaptation to the 480x320 LCD is done later (Display.h).
*/
#include <stdint.h>

namespace msx {

class MSXMotherBoard;

enum class VdpVersion : uint8_t { TMS9918, V9938, V9958 };

// A frame at the MSX resolution. Pixels in RGB565 with the bytes already swapped (the format
// the LCD takes).
struct Frame {
  static constexpr int MAX_LINES = 212;
  static constexpr int MAX_WIDTH = 512;
  uint16_t pix[MAX_LINES][MAX_WIDTH];
  uint8_t wide[MAX_LINES];    // 1 = 512 pixel line, 0 = 256
  uint16_t lines;              // 192 or 212
  uint16_t border;               // border color (swapped RGB565)
  bool text80;                 // TEXT2 mode: the middle 480 pixels are the text
};

class VDP {
 public:
  VDP(MSXMotherBoard& mb, VdpVersion version);
  ~VDP();
  bool ok() const { return vram_ != nullptr; }
  void reset();
  VdpVersion version() const { return version_; }

  // Ports 0x98..0x9B
  uint8_t readPort(uint8_t port);
  void writePort(uint8_t port, uint8_t v);

  // Timing (called by the motherboard on every line)
  int linesPerFrame() const { return (regs_[9] & 0x02) ? 313 : 262; }
  int activeLines() const { return (version_ != VdpVersion::TMS9918 && (regs_[9] & 0x80)) ? 212 : 192; }
  void beginFrame(Frame* q, bool draw);
  void line(int l);            // draws line l of the active area (and checks the line interrupt)
  void startVblank();          // end of the active area: VBLANK interrupt
  void endFrame();

 private:
  MSXMotherBoard& mb_;
  VdpVersion version_;
  uint8_t* vram_ = nullptr;
  uint32_t vramMask_;
  uint8_t regs_[64];
  uint8_t status_[10];
  uint16_t palette_[16];         // 9 bits: GGG RRR BBB (0x0GRB)
  uint16_t rgbPalette_[16];      // swapped RGB565
  uint32_t address_ = 0;       // VRAM pointer (17 bits)
  uint8_t latch_ = 0;
  bool secondByte_ = false;
  uint8_t readBuffer_ = 0;
  bool paletteLatch_ = false;
  uint8_t paletteByte_ = 0;

  Frame* frame_ = nullptr;
  bool draw_ = true;
  int blinkCount_ = 0;
  bool blinkOn_ = false;

  // Sprites of the current line
  uint8_t sprColor_[256];          // 0 = no sprite; else color + 1 (G5: raw color + 1)
  bool sprLine_ = false;

  void updateIRQ();
  void writeRegister(int r, uint8_t v);
  void computePalette(int i);
  int mode() const;              // see the enum in VDP.cpp
  bool isBitmapMode() const;
  uint32_t cpuAddress(uint32_t a) const;   // G6/G7: interleaved address
  uint8_t readVram();
  void writeVram(uint8_t v);

  // Drawing
  uint16_t backdropColor() const;
  void drawLine(int l, uint16_t* out, bool& wide);
  void sprites(int l);
  void spritesMode1(int l);
  void spritesMode2(int l);
  uint16_t yjk(int y, int j, int k) const;

  // Command engine (VDPCmd.cpp)
  struct Cmd {
    bool active = false;
    uint8_t op = 0, logop = 0;
    int sx, sy, dx, dy, nx, ny, x, y, cx, cy, n;
    int dix, diy;
    int width, ppb;
  } cmd_;
  void startCommand(uint8_t v);
  void endCommand();
  void cmdWriteColor();         // CPU wrote R44 (HMMC/LMMC)
  void cmdReadColor();              // CPU read S7 (LMCM)
  uint32_t pixelAddress(int x, int y) const;
  uint8_t readPixel(int x, int y) const;
  void writePixel(int x, int y, uint8_t c, uint8_t logop);
  uint8_t readByte(int x, int y) const;
  void writeByte(int x, int y, uint8_t v);
  void advanceBlock();           // next pixel/byte of HMMC/LMMC/LMCM

  friend class MSXMotherBoard;
};

}  // namespace msx
