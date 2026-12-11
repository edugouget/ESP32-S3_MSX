#include "hd_image.h"

#include <string.h>

namespace hd_image {
namespace {
constexpr uint16_t RESERVED = 1, ROOT_ENTRIES = 512, ROOT_SECTORS = ROOT_ENTRIES * 32 / 512;
constexpr uint8_t FATS = 2, MEDIA = 0xF8, HEADS = 16, SPT = 32;

inline void w16(uint8_t* p, uint32_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
inline void w32(uint8_t* p, uint32_t v) { w16(p, v); w16(p + 2, v >> 16); }

// CHS of an LBA in the MBR (FF FF FF when it does not fit)
void chs(uint8_t* p, uint32_t lba) {
  const uint32_t c = lba / (HEADS * SPT);
  if (c > 1023) { p[0] = p[1] = p[2] = 0xFF; return; }
  const uint32_t h = (lba / SPT) % HEADS, s = lba % SPT + 1;
  p[0] = (uint8_t)h;
  p[1] = (uint8_t)(s | ((c >> 2) & 0xC0));
  p[2] = (uint8_t)c;
}
}  // namespace

Layout layout(uint32_t totalSectors) {
  Layout l;
  l.total = totalSectors;
  l.partStart = 1;   // like Nextor's FDISK: the partition starts right after the MBR
  l.partSectors = totalSectors - 1;
  // Smallest cluster (at least 2 KB) that keeps the number of clusters within FAT16
  l.clusterSectors = 4;
  while (l.clusterSectors < 128 && l.partSectors / l.clusterSectors > 65000) l.clusterSectors <<= 1;
  // FAT size: start from the worst case and shrink while it is still enough
  uint32_t fat = 1;
  for (;;) {
    const uint32_t data = l.partSectors - RESERVED - FATS * fat - ROOT_SECTORS;
    const uint32_t clusters = data / l.clusterSectors;
    const uint32_t need = ((clusters + 2) * 2 + 511) / 512;
    if (need <= fat) break;
    fat = need;
  }
  l.fatSectors = (uint16_t)fat;
  l.dataStart = l.partStart + RESERVED + FATS * fat + ROOT_SECTORS;
  return l;
}

void sector(const Layout& l, uint32_t lba, uint8_t* out) {
  memset(out, 0, 512);
  if (lba == 0) {   // MBR: one primary partition, not bootable
    uint8_t* e = out + 446;
    chs(e + 1, l.partStart);
    e[4] = l.partSectors < 65536 ? 0x04 : 0x06;   // FAT16 (< 32 MB) or FAT16B
    chs(e + 5, l.partStart + l.partSectors - 1);
    w32(e + 8, l.partStart);
    w32(e + 12, l.partSectors);
    out[510] = 0x55;
    out[511] = 0xAA;
    return;
  }
  if (lba == l.partStart) {   // boot sector with the FAT16 BPB
    out[0] = 0xEB; out[1] = 0x3C; out[2] = 0x90;
    memcpy(out + 3, "MSXEMU  ", 8);
    w16(out + 11, 512);
    out[13] = l.clusterSectors;
    w16(out + 14, RESERVED);
    out[16] = FATS;
    w16(out + 17, ROOT_ENTRIES);
    w16(out + 19, l.partSectors < 65536 ? l.partSectors : 0);
    out[21] = MEDIA;
    w16(out + 22, l.fatSectors);
    w16(out + 24, SPT);
    w16(out + 26, HEADS);
    w32(out + 28, l.partStart);   // hidden sectors
    w32(out + 32, l.partSectors < 65536 ? 0 : l.partSectors);
    out[36] = 0x80;               // drive number
    out[38] = 0x29;               // extended boot signature
    w32(out + 39, 0x4D535848);    // volume serial
    memcpy(out + 43, "MSX HD     ", 11);
    memcpy(out + 54, "FAT16   ", 8);
    out[62] = 0xC9;               // boot code: RET (not bootable)
    out[510] = 0x55;
    out[511] = 0xAA;
    return;
  }
  const uint32_t fat0 = l.partStart + RESERVED;
  for (int i = 0; i < FATS; i++) {
    if (lba == fat0 + (uint32_t)i * l.fatSectors) {   // first sector of each FAT: clusters 0 and 1
      out[0] = MEDIA; out[1] = 0xFF; out[2] = 0xFF; out[3] = 0xFF;
      return;
    }
  }
}

}  // namespace hd_image
