#include "sd_card.h"

#include <FSImpl.h>
#include <SPI.h>
#include <time.h>

#include <SdFat.h>   // flags (SDFAT_FILE_TYPE=3, UTF-8, ...) in platformio.ini

#include "debug.h"

namespace sdcard {
namespace {

SdFs sd;
SemaphoreHandle_t sdMutex = nullptr;
bool isMounted = false;
uint64_t total = 0;
volatile uint64_t usedCache = 0;
TaskHandle_t ownerTask = nullptr;
char errorText[72] = "";
uint32_t usedFrequency = 0;
// To restart the card later (communication error, card removed and put back)
uint8_t savedCs = 0xFF;
SPIClass* savedSpi = nullptr;
uint32_t requestedFreq = 0;
cid_t currentCid;                  // identity of the mounted card (detects a card swap)

const char* describeError(uint8_t code) {
  switch (code) {
    case SD_CARD_ERROR_CMD8:  return "CMD8 interface";
    case SD_CARD_ERROR_CMD9:  return "CMD9 CSD read";
    case SD_CARD_ERROR_CMD17: return "CMD17 block read";
    case SD_CARD_ERROR_CMD18: return "CMD18 multiple block read";
    case SD_CARD_ERROR_CMD58: return "CMD58 OCR read";
    case SD_CARD_ERROR_ACMD41: return "ACMD41 initialization";
    default:                  return "see SdCardInfo.h in SdFat";
  }
}

struct Lock {
  Lock() { if (sdMutex) xSemaphoreTakeRecursive(sdMutex, portMAX_DELAY); }
  ~Lock() { if (sdMutex) xSemaphoreGiveRecursive(sdMutex); }
};

bool restartCard();

// An operation failed: logs the SdFat error code. If it was a communication error with the card
// (code != 0), restarts the card and returns true so the operation is retried.
bool failed(const char* op, const char* path) {
  const uint8_t code = sd.sdErrorCode();
  // A missing file (open for reading, exists) is normal: only real errors are logged
  if (code || (strcmp(op, "open") != 0 && strcmp(op, "exists") != 0))
    DBG(DBG_SYS, "SD: %s %s failed (error 0x%02X, data 0x%02X)", op, path ? path : "", code,
        (unsigned)sd.sdErrorData());
  if (!code) return false;          // a file system error, not a card error
  return restartCard();
}

// Retries an operation once after restarting the card, if the error was a communication error
template <typename F>
bool withRecovery(const char* op, const char* path, F f) {
  if (f()) return true;
  return failed(op, path) && f();
}

// fopen mode ("r", "w", "a", "r+", "w+", "a+"; "b" is ignored) -> SdFat flags
oflag_t modeFlags(const char* mode) {
  const bool plus = strchr(mode, '+') != nullptr;
  switch (mode[0]) {
    case 'w': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    case 'a': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    default:  return plus ? O_RDWR : O_RDONLY;
  }
}

String joinPath(const String& dir, const char* name) {
  String c = dir;
  if (!c.endsWith("/")) c += '/';
  c += name;
  return c;
}

// ---------------- File ----------------
class SdFile : public fs::FileImpl {
 public:
  explicit SdFile(const String& path) : _path(path) {}
  // Each object opens its own file (no FsFile copied between objects)
  bool open(oflag_t flags) {
    return withRecovery(flags & (O_WRONLY | O_RDWR) ? "write" : "open", _path.c_str(),
                        [&] { return _f.open(&sd, _path.c_str(), flags); });
  }
  bool openNext(FsFile& dir) {
    if (!_f.openNext(&dir, O_RDONLY)) return false;
    char name[256];
    _f.getName(name, sizeof(name));
    _path = joinPath(_path, name);
    return true;
  }
  ~SdFile() override { close(); }

  size_t write(const uint8_t* buf, size_t n) override {
    Lock l;
    if (!_f.isOpen()) return 0;
    const size_t written = _f.write(buf, n);
    if (written != n) failed("write to", _path.c_str());
    return written;
  }
  size_t read(uint8_t* buf, size_t n) override {
    Lock l;
    if (!_f.isOpen()) return 0;
    const int got = _f.read(buf, n);
    return got < 0 ? 0 : (size_t)got;
  }
  void flush() override {
    Lock l;
    if (_f.isOpen() && !_f.sync()) failed("sync of", _path.c_str());
  }
  bool seek(uint32_t pos, fs::SeekMode mode) override {
    Lock l;
    if (!_f.isOpen()) return false;
    switch (mode) {
      case fs::SeekCur: return _f.seekCur((int32_t)pos);
      case fs::SeekEnd: return _f.seekEnd((int32_t)pos);
      default:          return _f.seekSet(pos);
    }
  }
  size_t position() const override { return (size_t)_f.curPosition(); }
  size_t size() const override { return (size_t)_f.fileSize(); }
  bool setBufferSize(size_t) override { return true; }
  void close() override {
    Lock l;
    if (_f.isOpen() && !_f.close()) failed("close", _path.c_str());
  }
  time_t getLastWrite() override {
    Lock l;
    uint16_t date = 0, time = 0;
    if (!_f.isOpen() || !_f.getModifyDateTime(&date, &time)) return 0;
    struct tm tm = {};
    tm.tm_year = FS_YEAR(date) - 1900;
    tm.tm_mon = FS_MONTH(date) - 1;
    tm.tm_mday = FS_DAY(date);
    tm.tm_hour = FS_HOUR(time);
    tm.tm_min = FS_MINUTE(time);
    tm.tm_sec = FS_SECOND(time);
    return mktime(&tm);
  }
  const char* path() const override { return _path.c_str(); }
  const char* name() const override {
    const int slash = _path.lastIndexOf('/');
    return _path.c_str() + (slash >= 0 ? slash + 1 : 0);
  }
  boolean isDirectory() override { return _f.isDir(); }

  fs::FileImplPtr openNextFile(const char*) override {
    Lock l;
    if (!_f.isDir()) return fs::FileImplPtr();
    auto child = std::make_shared<SdFile>(_path);   // openNext() completes the path
    if (!child->openNext(_f)) return fs::FileImplPtr();
    return child;
  }
  boolean seekDir(long pos) override {
    Lock l;
    return _f.isDir() && _f.seekSet((uint64_t)pos);
  }
  String getNextFileName() override { return getNextFileName(nullptr); }
  String getNextFileName(bool* isDir) override {
    Lock l;
    if (!_f.isDir()) return String();
    SdFile child(_path);
    if (!child.openNext(_f)) return String();
    if (isDir) *isDir = child.isDirectory();
    return String(child.path());   // the destructor closes the child
  }
  void rewindDirectory() override {
    Lock l;
    if (_f.isDir()) _f.rewind();
  }
  operator bool() override { return _f.isOpen(); }

 private:
  FsFile _f;
  String _path;
};

// ---------------- File system ----------------
class SdFs : public fs::FSImpl {
 public:
  fs::FileImplPtr open(const char* path, const char* mode, const bool) override {
    Lock l;
    if (!isMounted || !path || !mode) return fs::FileImplPtr();
    auto f = std::make_shared<SdFile>(String(path));
    if (!f->open(modeFlags(mode))) return fs::FileImplPtr();
    return f;
  }
  bool exists(const char* path) override {
    Lock l;
    return isMounted && withRecovery("exists", path, [&] { return sd.exists(path); });
  }
  bool rename(const char* from, const char* to) override {
    Lock l;
    return isMounted && withRecovery("rename", from, [&] { return sd.rename(from, to); });
  }
  bool remove(const char* path) override {
    Lock l;
    return isMounted && withRecovery("remove", path, [&] { return sd.remove(path); });
  }
  bool mkdir(const char* path) override {
    Lock l;
    return isMounted && withRecovery("mkdir", path, [&] { return sd.mkdir(path, true); });
  }
  bool rmdir(const char* path) override {
    Lock l;
    return isMounted && withRecovery("rmdir", path, [&] { return sd.rmdir(path); });
  }
};

fs::FS sdFs(std::make_shared<SdFs>());

void calculateUsed() {
  Lock l;
  const int32_t freeClusters = sd.freeClusterCount();
  if (freeClusters < 0) return;
  const uint64_t freeBytes = (uint64_t)freeClusters * sd.bytesPerCluster();
  usedCache = total > freeBytes ? total - freeBytes : 0;
}

// Is there a card in the reader? Sends a CMD0 (reset) at 400 kHz and waits for the 0x01 answer,
// in less than 1 ms. Without a card SdFat keeps sending CMD0 for 2 s (SD_INIT_TIMEOUT) holding
// the SPI bus, which freezes the LCD and the touch: that is why this test comes before any sd.begin().
bool cardAnswers() {
  if (!savedSpi) return false;
  pinMode(savedCs, OUTPUT);
  savedSpi->beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  digitalWrite(savedCs, HIGH);
  for (int i = 0; i < 10; i++) savedSpi->transfer(0xFF);   // >= 74 clocks with CS high
  digitalWrite(savedCs, LOW);
  const uint8_t cmd0[] = {0x40, 0, 0, 0, 0, 0x95};
  for (uint8_t b : cmd0) savedSpi->transfer(b);
  uint8_t r = 0xFF;
  for (int i = 0; i < 10 && r == 0xFF; i++) r = savedSpi->transfer(0xFF);
  digitalWrite(savedCs, HIGH);
  savedSpi->transfer(0xFF);
  savedSpi->endTransaction();
  return r == 0x01;
}

// Restarts the card and the volume (same CS, SPI and speed). false = the card is gone.
bool restartCard() {
  Lock l;
  if (!savedSpi) return false;
  const bool ok = cardAnswers() &&
                  sd.begin(SdSpiConfig(savedCs, SHARED_SPI, usedFrequency ? usedFrequency : requestedFreq, savedSpi));
  DBG(DBG_SYS, "SD: restarting the card... %s", ok ? "ok" : "FAILED (card removed?)");
  isMounted = ok;
  if (ok) sd.card()->readCID(&currentCid);
  return ok;
}

}  // namespace

bool mount(uint8_t csPin, SPIClass& spi, uint32_t frequencyHz) {
  if (!sdMutex) sdMutex = xSemaphoreCreateRecursiveMutex();
  Lock l;
  savedCs = csPin;
  savedSpi = &spi;
  requestedFreq = frequencyHz;
  isMounted = false;
  if (!cardAnswers()) {
    snprintf(errorText, sizeof(errorText), "no card (did not answer the reset)");
    return false;
  }
  // Wires shared with the LCD may not handle the requested speed: try again slower before
  // giving up
  const uint32_t attempts[] = {frequencyHz, 10000000, 4000000};
  for (size_t i = 0; i < sizeof(attempts) / sizeof(attempts[0]); i++) {
    const uint32_t hz = attempts[i];
    if (hz > frequencyHz || (i > 0 && hz == frequencyHz)) continue;   // do not repeat the requested one
    if (sd.begin(SdSpiConfig(csPin, SHARED_SPI, hz, &spi))) {
      isMounted = true;
      usedFrequency = hz;
      break;
    }
    // Do NOT call sd.end() on failure: it calls SPI.end() and turns off the LCD and touch bus
    const uint8_t code = sd.card() ? sd.card()->errorCode() : 0;
    if (code == SD_CARD_ERROR_CMD0) {   // answered the test, then stopped: badly seated, no use retrying
      snprintf(errorText, sizeof(errorText), "the card stopped answering the reset");
      return false;
    }
    if (code) snprintf(errorText, sizeof(errorText), "error 0x%02X (%s) at %lu MHz", code, describeError(code),
                       (unsigned long)(hz / 1000000));
    else snprintf(errorText, sizeof(errorText), "no FAT16/FAT32/exFAT partition");
  }
  if (!isMounted) return false;
  ownerTask = xTaskGetCurrentTaskHandle();
  sd.card()->readCID(&currentCid);
  total = (uint64_t)sd.clusterCount() * sd.bytesPerCluster();
  calculateUsed();
  errorText[0] = 0;
  return true;
}

int check() {
  if (!savedSpi) return 0;
  Lock l;
  if (isMounted) {
    cid_t cid;
    if (sd.card()->readCID(&cid)) {
      if (memcmp(&cid, &currentCid, sizeof(cid)) == 0) return 0;   // the same card, ok
      DBG(DBG_SYS, "SD: another card in the reader, remounting");
      return mount(savedCs, *savedSpi, requestedFreq) ? 1 : -1;
    }
    if (restartCard()) return 0;   // just a communication error: it is back
    DBG(DBG_SYS, "SD: card removed");
    isMounted = false;
    return -1;
  }
  // A card that answers the reset but does not mount (badly seated, faulty, unformatted) costs
  // up to 2 s per attempt holding the SPI bus: after a failure, wait 15 s
  static uint32_t failedAt = 0;
  if (failedAt && millis() - failedAt < 15000) return 0;
  if (!mount(savedCs, *savedSpi, requestedFreq)) {
    failedAt = errorText[0] && strncmp(errorText, "no card", 7) != 0 ? millis() : 0;
    if (failedAt) DBG(DBG_SYS, "SD: the card in the reader did not mount (%s); retrying in 15 s", errorText);
    return 0;
  }
  failedAt = 0;
  return 1;
}

uint32_t frequency() { return isMounted ? usedFrequency : 0; }

bool mounted() { return isMounted; }
fs::FS& fs() { return sdFs; }
const char* error() { return errorText; }

const char* fsType() {
  switch (sd.fatType()) {
    case FAT_TYPE_FAT16:  return "FAT16";
    case FAT_TYPE_FAT32:  return "FAT32";
    case FAT_TYPE_EXFAT:  return "exFAT";
    default:              return "?";
  }
}

uint64_t totalBytes() { return isMounted ? total : 0; }

uint64_t usedBytes() {
  if (!isMounted) return 0;
  if (xTaskGetCurrentTaskHandle() == ownerTask) calculateUsed();
  return usedCache;
}

}  // namespace sdcard
