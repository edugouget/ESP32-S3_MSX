/*
  hd_image.h - Contents of a new hard disk image for the Sunrise IDE interface: an MBR with
  one primary FAT16 partition that fills the disk, already formatted (empty). Nextor mounts it
  at boot without FDISK. Pure functions (no file access), so the PC tests can check them.
*/
#pragma once
#include <stdint.h>

namespace hd_image {

struct Layout {
  uint32_t total = 0;         // sectors of the image
  uint32_t partStart = 0;     // first sector of the partition (LBA)
  uint32_t partSectors = 0;   // sectors of the partition
  uint16_t fatSectors = 0;    // sectors of each FAT
  uint8_t clusterSectors = 0; // sectors per cluster
  uint32_t dataStart = 0;     // first data sector (LBA): from here on the image is all zeros
};

Layout layout(uint32_t totalSectors);
// Fills out (512 bytes) with sector lba of the image (zeros past the root directory).
void sector(const Layout& l, uint32_t lba, uint8_t* out);

}  // namespace hd_image
