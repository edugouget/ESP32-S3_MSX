// Writes a new hard disk image (MBR + empty FAT16 partition) with hd_image, like the menu does.
// Usage: test_hd_image <out.dsk> <MB>. Check it with: fsck.fat -n (on the partition) or test_host.
#include <stdio.h>
#include <stdlib.h>
#include "../../src/hd_image.h"
int main(int argc, char** argv) {
  if (argc < 3) { printf("usage: test_hd_image <out.dsk> <MB>\n"); return 1; }
  const uint32_t total = (uint32_t)atoi(argv[2]) * 2048u;
  const hd_image::Layout l = hd_image::layout(total);
  printf("sectors %u, partition %u+%u, cluster %u sectors, FAT %u sectors, data at %u\n", (unsigned)l.total,
         (unsigned)l.partStart, (unsigned)l.partSectors, l.clusterSectors, l.fatSectors, (unsigned)l.dataStart);
  FILE* f = fopen(argv[1], "wb");
  if (!f) return 1;
  uint8_t s[512];
  for (uint32_t i = 0; i < total; i++) { hd_image::sector(l, i, s); fwrite(s, 1, 512, f); }
  fclose(f);
  return 0;
}
