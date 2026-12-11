// Tests storage.cpp in a folder that simulates the SD card (with files that already existed)
#include <stdio.h>
#include "../../src/storage.h"
extern std::string g_sdRoot;
int main(int argc, char** argv) {
  g_sdRoot = argv[1];
  printf("prepare: %d\n", storage::prepare());
  storage::loadSettings();
  printf("machine before: %s\n", storage::setting("machine", "-").c_str());
  storage::setSetting("machine", "02_msx2_cbios.txt");
  storage::setSetting("screen", "sharp");
  printf("save: %d\n", storage::saveSettings());
  uint16_t cal[5] = {300, 3500, 280, 3600, 7}, got[5] = {};
  const bool wrote = storage::writeCalibration(cal);
  const bool read = storage::readCalibration(got);
  printf("calibration: write %d read %d -> %u %u %u %u %u\n", wrote, read, got[0], got[1], got[2], got[3], got[4]);
  storage::loadSettings();
  printf("machine after: %s screen=%s\n", storage::setting("machine").c_str(), storage::setting("screen").c_str());
  return 0;
}
