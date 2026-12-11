// Tests the Sunrise IDE interface (SunriseIde + IdeDisk) through the motherboard, with the
// addresses the firmware uses: control at 4104, data at 7C00/7C01, registers at 7E00..7E0F.
// The interface is in slot 1; the hard disk image is created in a temporary folder.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/msx/MSXMotherBoard.h"
using namespace msx;
extern std::string g_sdRoot;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAILED: " __VA_ARGS__); printf("\n"); } } while (0)

static MSXMotherBoard* mb;
static uint8_t rd(uint16_t a) { return mb->memRead(a); }
static void wr(uint16_t a, uint8_t v) { mb->memWrite(a, v); }
static uint8_t st() { return rd(0x7E07); }
static void lba(uint32_t s, uint8_t n) {
  wr(0x7E02, n);
  wr(0x7E03, s & 0xFF);
  wr(0x7E04, (s >> 8) & 0xFF);
  wr(0x7E05, (s >> 16) & 0xFF);
  wr(0x7E06, 0xE0 | ((s >> 24) & 0x0F));
}
static uint16_t readWord() { const uint8_t l = rd(0x7C00); return l | (rd(0x7C01) << 8); }
static uint8_t pattern(uint32_t s, int i) { return (uint8_t)(s * 13 + i * 7 + (i >> 8)); }
static RomImage newRom(uint32_t size, uint8_t fill) {
  RomImage r;
  r.size = size;
  r.data = (uint8_t*)malloc(size);
  memset(r.data, fill, size);
  return r;
}

int main() {
  g_sdRoot = "/tmp/msx_host_test_ide";
  if (system(("rm -rf " + g_sdRoot + " && mkdir -p " + g_sdRoot).c_str()) != 0) return 1;
  const uint32_t SECTORS = 4096;   // 2 MB
  FILE* f = fopen((g_sdRoot + "/hd.dsk").c_str(), "wb");
  for (uint32_t s = 0; s < SECTORS; s++)
    for (int i = 0; i < 512; i++) fputc(pattern(s, i), f);
  fclose(f);

  // IDE ROM with 6 banks (96 KB, becomes 128 KB): each bank starts with its number
  RomImage rom = newRom(6 * 0x4000, 0xAA);
  for (int b = 0; b < 6; b++) rom.data[b * 0x4000] = (uint8_t)b;

  MachineConfig cfg;
  cfg.model = Model::MSX2;
  cfg.parts[0].type = PartType::ROM; cfg.parts[0].ps = 0; cfg.parts[0].rom = newRom(0x8000, 0xC9);
  cfg.parts[1].type = PartType::RAM; cfg.parts[1].ps = 3; cfg.parts[1].ramKb = 128;
  cfg.parts[2].type = PartType::IDE; cfg.parts[2].ps = 1; cfg.parts[2].rom = rom;
  cfg.nParts = 3;
  cfg.cartSlot[0][0] = 0xFF;   // no cartridge 1 (slot 1 belongs to the IDE)
  mb = new MSXMotherBoard(cfg);
  CHECK(mb->ok() && mb->hasIde(), "board with IDE");
  mb->ioWrite(0xA8, 0xD4);   // page 0 slot 0, 1 slot 1, 2 slot 1, 3 slot 3

  // Control FF at power-on: bank 31 & 7 = 7 (empty, FF), registers on
  CHECK(rd(0x4000) == 0xFF, "initial bank 7 (empty): %02X", rd(0x4000));
  wr(0x4104, 0x41);            // bank 2 (bit 6 = bit 1 of the bank) + registers
  CHECK(rd(0x4000) == 2 && rd(0x4001) == 0xAA, "bank 2: %02X", rd(0x4000));
  wr(0x4104, 0xA1);            // bank 5 (bits 7 and 5)
  CHECK(rd(0x4000) == 5, "bank 5: %02X", rd(0x4000));
  wr(0x8104, 0x01);            // A15 = 1: not the control register
  CHECK(rd(0x4000) == 5, "8104 does not switch the bank");

  // No hard disk: behaves like DummyIDEDevice
  CHECK(st() == 0x7F, "no HD: status %02X", st());
  CHECK(mb->insertHd(0, "/hd.dsk"), "insert HD");
  mb->reset();
  mb->ioWrite(0xA8, 0xD4);     // reset puts everything back in slot 0
  wr(0x4104, 0x01);            // bank 0 + registers
  CHECK(rd(0x4000) == 0, "bank 0");
  CHECK(st() == 0x50, "status after reset: %02X", st());
  CHECK(rd(0x7E01) == 0x01 && rd(0x7E02) == 1 && rd(0x7E03) == 1, "signature ATA");

  // IDENTIFY
  wr(0x7E06, 0xE0);
  wr(0x7E07, 0xEC);
  CHECK(st() & 0x08, "IDENTIFY: DRQ");
  uint16_t id[256];
  for (int i = 0; i < 256; i++) id[i] = readWord();
  CHECK(!(st() & 0x08), "IDENTIFY: end of DRQ");
  CHECK((id[60] | (id[61] << 16)) == SECTORS, "sectors %u", id[60] | (id[61] << 16));
  CHECK(id[1] == SECTORS / 512 && id[3] == 16 && id[6] == 32, "CHS %u/%u/%u", id[1], id[3], id[6]);
  char model[41];
  for (int i = 0; i < 20; i++) { model[2 * i] = id[27 + i] >> 8; model[2 * i + 1] = id[27 + i] & 0xFF; }
  model[40] = 0;
  CHECK(!strncmp(model, "ESP32-S3 MSX hard disk", 22), "model '%s'", model);

  // Read 3 sectors from 1000
  lba(1000, 3);
  wr(0x7E07, 0x20);
  CHECK((st() & 0x89) == 0x08, "PH_READ: status %02X", st());
  bool same = true;
  for (int s = 0; s < 3; s++)
    for (int i = 0; i < 512; i += 2) {
      const uint16_t w = readWord();
      same &= (w & 0xFF) == pattern(1000 + s, i) && (w >> 8) == pattern(1000 + s, i + 1);
    }
  CHECK(same, "contents of sectors 1000..1002");
  CHECK(st() == 0x50, "PH_READ: end, status %02X", st());
  CHECK(rd(0x7C00) == 0x7F, "no transfer: 7F");

  // Read through register 0 (7E00), low byte only
  lba(7, 1);
  wr(0x7E07, 0x21);
  CHECK(rd(0x7E00) == pattern(7, 0) && rd(0x7E00) == pattern(7, 2), "data through register 0");
  for (int i = 2; i < 256; i++) rd(0x7E00);
  CHECK(!(st() & 0x08), "register 0: end");

  // Write 2 sectors (20, 21)
  lba(20, 2);
  wr(0x7E07, 0x30);
  CHECK(st() & 0x08, "WRITE: DRQ");
  for (int i = 0; i < 1024; i += 2) { wr(0x7C00, (uint8_t)(i ^ 0x5A)); wr(0x7C01, (uint8_t)(i * 3)); }
  CHECK(st() == 0x50, "WRITE: end, status %02X", st());
  f = fopen((g_sdRoot + "/hd.dsk").c_str(), "rb");
  fseek(f, 20 * 512, SEEK_SET);
  uint8_t b[1024];
  CHECK(fread(b, 1, 1024, f) == 1024, "read file");
  fclose(f);
  same = true;
  for (int i = 0; i < 1024; i += 2) same &= b[i] == (uint8_t)(i ^ 0x5A) && b[i + 1] == (uint8_t)(i * 3);
  CHECK(same, "sectors 20 and 21 written to the file");

  // Outside the disk: IDNF
  lba(SECTORS - 1, 2);
  wr(0x7E07, 0x20);
  CHECK((st() & 0x09) == 0x01 && rd(0x7E01) == 0x10, "outside the disk: status %02X err %02X", st(), rd(0x7E01));

  // Unknown command: ABORT
  wr(0x7E07, 0xC8);
  CHECK((st() & 0x01) && rd(0x7E01) == 0x04, "unknown command: err %02X", rd(0x7E01));

  // Slave absent: 7F, with the DEV bit in register 6
  wr(0x7E06, 0xF0);
  CHECK(st() == 0x7F && (rd(0x7E06) & 0x10), "slave absent");
  wr(0x7E06, 0xE0);
  CHECK(st() & 0x40, "master again");

  // Software reset (SRST)
  wr(0x7E0E, 0x04);
  CHECK(st() == 0xFF && rd(0x7E0E) == 0xFF, "SRST: busy");
  wr(0x7E0E, 0x00);
  CHECK(st() == 0x50, "SRST: ready, %02X", st());

  // Registers off: 7C00..7EFF shows the ROM
  wr(0x4104, 0x00);
  CHECK(rd(0x7E07) == 0xAA && rd(0x4000) == 0, "registers off");
  // Mirror in another page (BE07), with the registers on
  wr(0x4104, 0x01);
  CHECK(rd(0xBE07) == 0x50, "mirror at BE07: %02X", rd(0xBE07));

  delete mb;
  printf(failures ? "IDE: %d failure(s)\n" : "IDE: all OK\n", failures);
  return failures != 0;
}
