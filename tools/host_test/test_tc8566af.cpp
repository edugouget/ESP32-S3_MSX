// Tests the TC8566AF (DiskInterface in TC8566AF style) through the addresses the disk ROM uses:
// 7FF8 control 0, 7FF9 control 1, 7FFA status, 7FFB data, 7FF0 bank. Creates a 720 KB .DSK
// image with known contents in a temporary folder.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/msx/Devices.h"
using namespace msx;
extern std::string g_sdRoot;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAILED: " __VA_ARGS__); printf("\n"); } } while (0)

static DiskInterface* fdc;
static uint8_t st() { return fdc->read(0x7FFA); }
static void cmd(std::initializer_list<uint8_t> bytes) {
  for (uint8_t b : bytes) {
    CHECK((st() & 0xC0) == 0x80, "RQM/DIO before writing 0x%02X: status %02X", b, st());
    fdc->write(0x7FFB, b);
  }
}
static void result(uint8_t* r, int n) {
  for (int i = 0; i < n; i++) {
    CHECK((st() & 0xC0) == 0xC0, "result phase (byte %d): status %02X", i, st());
    r[i] = fdc->read(0x7FFB);
  }
  CHECK((st() & 0xD0) == 0x80, "back to idle: status %02X", st());
}
static uint8_t pattern(int t, int l, int s, int i) { return (uint8_t)(t * 7 + l * 13 + s * 31 + i); }

int main() {
  g_sdRoot = "/tmp/msx_host_test_tc";
  if (system(("mkdir -p " + g_sdRoot).c_str()) != 0) return 1;
  FILE* f = fopen((g_sdRoot + "/t.dsk").c_str(), "wb");
  for (int t = 0; t < 80; t++) for (int l = 0; l < 2; l++) for (int s = 1; s <= 9; s++)
    for (int i = 0; i < 512; i++) fputc(pattern(t, l, s, i), f);
  fclose(f);

  // 32 KB ROM: bank 0 with 0x11, bank 1 with 0x22
  RomImage rom;
  rom.size = 0x8000;
  rom.data = (uint8_t*)malloc(rom.size);
  memset(rom.data, 0x11, 0x4000);
  memset(rom.data + 0x4000, 0x22, 0x4000);
  fdc = new DiskInterface(rom, FdcStyle::TC8566AF, nullptr);
  CHECK(fdc->read(0x4100) == 0x11, "bank 0");
  fdc->write(0x7FF0, 1);
  CHECK(fdc->read(0x4100) == 0x22 && fdc->read(0x7FF0) == 1, "bank 1");
  fdc->write(0x7FF0, 0);
  CHECK(fdc->read(0x8100) == 0xFF, "outside 4000..7FFF");

  CHECK(fdc->insert(0, "/t.dsk"), "insert");
  CHECK((fdc->read(0x7FF1) & 0x10) == 0, "disk changed (1st read)");
  CHECK((fdc->read(0x7FF1) & 0x10) != 0, "disk changed clears afterwards");
  fdc->write(0x7FF8, 0x10);   // motor A, drive 0

  uint8_t r[7];
  cmd({0x03, 0xDF, 0x03});                 // SPECIFY (non-DMA)
  cmd({0x07, 0x00});                       // RECALIBRATE drive 0
  cmd({0x08}); result(r, 2);            // SENSE INTERRUPT STATUS
  CHECK(r[0] == 0x20 && r[1] == 0, "recalibrate: ST0 %02X PCN %d", r[0], r[1]);
  cmd({0x04, 0x00}); result(r, 1);      // SENSE DEVICE STATUS
  CHECK((r[0] & 0x30) == 0x30, "ST3 track 0 + ready: %02X", r[0]);

  cmd({0x0F, 0x04, 5});                    // SEEK side 1, track 5
  cmd({0x08}); result(r, 2);
  CHECK(r[0] == 0x20 && r[1] == 5, "seek: ST0 %02X PCN %d", r[0], r[1]);

  // READ DATA: track 5, side 1, sectors 3..4 (MT/MFM), reads 1024 bytes
  cmd({0x46, 0x04, 5, 1, 3, 2, 4, 0x1B, 0xFF});
  CHECK((st() & 0xF0) == 0xD0 || (st() & 0xF0) == 0xF0, "data: status %02X", st());
  int errors = 0;
  for (int s = 3; s <= 4; s++) for (int i = 0; i < 512; i++) if (fdc->read(0x7FFB) != pattern(5, 1, s, i)) errors++;
  CHECK(errors == 0, "READ DATA: %d wrong bytes", errors);
  result(r, 7);
  CHECK((r[0] & 0xC0) == 0 && r[1] == 0 && r[3] == 5 && r[4] == 1 && r[5] == 5, "READ result: %02X %02X %02X C%d H%d R%d N%d", r[0], r[1], r[2], r[3], r[4], r[5], r[6]);

  // READ DATA with Terminal Count in the middle (sectors 1..9, stops after the 1st)
  cmd({0x46, 0x04, 5, 1, 1, 2, 9, 0x1B, 0xFF});
  for (int i = 0; i < 512; i++) fdc->read(0x7FFB);
  fdc->write(0x7FF9, 1);                   // TC
  result(r, 7);
  CHECK((r[0] & 0xC0) == 0 && r[5] == 2, "TC: ST0 %02X R%d", r[0], r[5]);

  // Missing sector: missing address mark
  cmd({0x46, 0x04, 5, 1, 12, 2, 12, 0x1B, 0xFF});
  result(r, 7);
  CHECK((r[0] & 0xC0) == 0x40 && (r[1] & 0x01), "sector 12: ST0 %02X ST1 %02X", r[0], r[1]);

  // WRITE DATA: track 5 side 1 sector 7, then reads it back
  cmd({0x45, 0x04, 5, 1, 7, 2, 7, 0x1B, 0xFF});
  CHECK((st() & 0xC0) == 0x80, "write: status %02X", st());
  for (int i = 0; i < 512; i++) fdc->write(0x7FFB, (uint8_t)(0xA5 ^ i));
  result(r, 7);
  CHECK((r[0] & 0xC0) == 0, "WRITE: ST0 %02X ST1 %02X", r[0], r[1]);
  cmd({0x46, 0x04, 5, 1, 7, 2, 7, 0x1B, 0xFF});
  errors = 0;
  for (int i = 0; i < 512; i++) if (fdc->read(0x7FFB) != (uint8_t)(0xA5 ^ i)) errors++;
  result(r, 7);
  CHECK(errors == 0, "read after write: %d wrong", errors);

  // READ ID
  cmd({0x4A, 0x04}); result(r, 7);
  CHECK((r[0] & 0xC0) == 0 && r[3] == 5 && r[4] == 1 && r[6] == 2, "READ ID: C%d H%d R%d N%d", r[3], r[4], r[5], r[6]);

  // FORMAT track 5 side 0 (seek with side 0), 9 sectors with 0xE5
  cmd({0x0F, 0x00, 5}); cmd({0x08}); result(r, 2);
  cmd({0x4D, 0x00, 2, 9, 0x50, 0xE5});
  for (int s = 1; s <= 9; s++) { fdc->write(0x7FFB, 5); fdc->write(0x7FFB, 0); fdc->write(0x7FFB, s); fdc->write(0x7FFB, 2); }
  result(r, 7);
  CHECK((r[0] & 0xC0) == 0, "FORMAT: ST0 %02X ST1 %02X", r[0], r[1]);
  cmd({0x46, 0x00, 5, 0, 9, 2, 9, 0x1B, 0xFF});
  errors = 0;
  for (int i = 0; i < 512; i++) if (fdc->read(0x7FFB) != 0xE5) errors++;
  result(r, 7);
  CHECK(errors == 0, "formatted sector: %d wrong", errors);
  // side 1 of the same track was not touched
  cmd({0x46, 0x04, 5, 1, 9, 2, 9, 0x1B, 0xFF});
  errors = 0;
  for (int i = 0; i < 512; i++) if (fdc->read(0x7FFB) != pattern(5, 1, 9, i)) errors++;
  result(r, 7);
  CHECK(errors == 0, "side 1 intact: %d wrong", errors);

  // Drive 2 (does not exist): RECALIBRATE gives Equipment Check
  cmd({0x07, 0x02}); cmd({0x08}); result(r, 2);
  CHECK((r[0] & 0xD8) == 0x58, "drive 2: ST0 %02X (expected SE+EC+NR+IC0)", r[0]);

  // Drive B without a disk: READ DATA -> missing address mark
  fdc->write(0x7FF8, 0x21);
  cmd({0x46, 0x01, 0, 0, 1, 2, 1, 0x1B, 0xFF}); result(r, 7);
  CHECK((r[0] & 0xC0) == 0x40 && (r[1] & 1), "drive B empty: ST0 %02X ST1 %02X", r[0], r[1]);

  delete fdc;
  printf(failures ? "%d FAILURE(S)\n" : "TC8566AF: all OK\n", failures);
  return failures != 0;
}
