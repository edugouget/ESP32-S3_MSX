// Test of the emulator core on the PC: builds a machine from a file in /openmsx/machines
// (like the firmware), boots it and saves the screen as PPM.
// Usage: test_host <machine.txt> <frames> <out.ppm> [rom] [disk.dsk] [text to type]
//   <machine.txt>: name of a file in <root>/openmsx/machines (root = ../../sd_example, or $SD_ROOT)
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "../../src/machines.h"
#include "../../src/msx/MSXMotherBoard.h"
using namespace msx;
extern std::string g_sdRoot;
static RomImage read(const char* c) {
  RomImage r; FILE* f = fopen(c, "rb"); if (!f) { printf("missing %s\n", c); return r; }
  fseek(f, 0, SEEK_END); r.size = ftell(f); fseek(f, 0, SEEK_SET);
  r.data = (uint8_t*)malloc((r.size + 0x1FFF) & ~0x1FFF); memset(r.data, 0xFF, (r.size + 0x1FFF) & ~0x1FFF);
  fread(r.data, 1, r.size, f); fclose(f); return r;
}
int main(int argc, char** argv) {
  g_sdRoot = getenv("SD_ROOT") ? getenv("SD_ROOT") : "../../sd_example";
  const char* machineFile = argc > 1 ? argv[1] : "02_msx2_cbios.txt";
  int frames = argc > 2 ? atoi(argv[2]) : 300;
  const char* out = argc > 3 ? argv[3] : "screen.ppm";
  machines::load();
  const int im = machines::find(machineFile);
  if (im < 0) { printf("machine %s not found\n", machineFile); return 1; }
  const machines::Def& d = machines::get(im);
  if (d.error.length()) { printf("error: %s\n", d.error.c_str()); return 1; }
  printf("machine: %s (%d parts)\n", d.name.c_str(), (int)d.parts.size());
  MachineConfig cfg; cfg.model = d.model;
  memcpy(cfg.expanded, d.expanded, 4); memcpy(cfg.cartSlot, d.cartSlot, 4);
  for (const auto& p : d.parts) {
    Part& q = cfg.parts[cfg.nParts];
    q.type = p.type; q.ps = p.ps; q.ss = p.ss; q.base = p.base; q.fdc = p.fdc; q.ramKb = p.ramKb;
    if (p.type != PartType::RAM) {
      q.rom = read((g_sdRoot + p.file.c_str()).c_str());
      if (!q.rom.valid()) { if (p.optional) continue; return 1; }
    }
    printf("  part %d slot %d-%d base %04X %s\n", (int)p.type, p.ps, p.ss, p.base, p.file.c_str());
    cfg.nParts++;
  }
  MSXMotherBoard mb(cfg);
  if (!mb.ok()) { printf("board not ok\n"); return 1; }
  // rom: "2:file" puts it in cartridge 2
  if (argc > 4 && argv[4][0] && strcmp(argv[4], "-")) {
    const bool c2 = !strncmp(argv[4], "2:", 2);
    mb.insertCartridge(c2 ? 1 : 0, read(argv[4] + (c2 ? 2 : 0)), RomType::AUTO);
  }
  if (argc > 5 && argv[5][0] && strcmp(argv[5], "-")) printf("disk: %d\n", mb.insertDisk(0, argv[5]));
  // CMOS=<file>: RTC memory loaded before the boot (if it exists) and saved at the end
  const char* cmos = getenv("CMOS");
  if (cmos) {
    uint8_t d[MSXMotherBoard::RTC_BYTES];
    FILE* c = fopen(cmos, "rb");
    if (c) { if (fread(d, 1, sizeof(d), c) == sizeof(d)) { mb.setRtc(d); printf("cmos loaded\n"); } fclose(c); }
  }
  if (getenv("HD")) printf("hd: %d\n", mb.insertHd(0, getenv("HD")));
  mb.reset();
  Frame* q = (Frame*)calloc(1, sizeof(Frame));
  int16_t audio[400];
  uint8_t mat[11]; memset(mat, 0xFF, 11);
  const char* text = argc > 6 ? argv[6] : "";
  auto keyOf = [](char c, int& l, int& b) {
    if (c >= '0' && c <= '7') { l = 0; b = c - '0'; } else if (c == '8' || c == '9') { l = 1; b = c - '8'; }
    else if (c == '-') { l = 1; b = 2; } else if (c == '\n') { l = 7; b = 7; } else if (c == ' ') { l = 8; b = 0; }
    else if (c >= 'a' && c <= 'z') { int i = c - 'a' + 6; l = 2 + i / 8; b = i % 8; } else l = -1;
  };
  size_t pos = 0;
  for (int i = 0; i < frames; i++) {
    memset(mat, 0xFF, 11);
    if (i >= frames / 2 && pos < strlen(text)) {
      int phase = (i - frames / 2) % 6, l, b;
      const char ch = text[pos];
      const bool shift = ch == '"' || ch == ':';   // SHIFT+2 and SHIFT+; in the international layout
      if (ch == ':') { l = 1; b = 7; } else keyOf(shift ? '2' : ch, l, b);
      if (phase < 3 && l >= 0) mat[l] &= ~(1 << b);
      if (phase < 3 && shift) mat[6] &= ~1;
      if (phase == 5) pos++;
    }
    mb.setMatrix(mat); mb.runFrame(q, true, audio, 367, 22050);
  }
  if (cmos) {
    uint8_t d[MSXMotherBoard::RTC_BYTES];
    mb.getRtc(d);
    FILE* c = fopen(cmos, "wb"); fwrite(d, 1, sizeof(d), c); fclose(c);
    printf("cmos saved (changed %d)\n", (int)mb.rtcChanged());
  }
  FILE* f = fopen(out, "wb");
  fprintf(f, "P6 512 %d 255\n", q->lines);
  for (int y = 0; y < q->lines; y++) for (int x = 0; x < 512; x++) {
    uint16_t c = q->wide[y] ? q->pix[y][x] : q->pix[y][x / 2]; c = (c << 8) | (c >> 8);
    uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
  printf("st: ok %d lines\n", q->lines);
  return 0;
}
