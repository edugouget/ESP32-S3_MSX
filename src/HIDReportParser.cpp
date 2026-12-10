#include "HIDReportParser.h"
#include <string.h>

namespace {

constexpr uint16_t PAGE_GENERIC_DESKTOP = 0x01;
constexpr uint16_t PAGE_BUTTON = 0x09;
constexpr uint16_t PAGE_CONSUMER = 0x0C;
constexpr uint16_t GD_X = 0x30;
constexpr uint16_t GD_Y = 0x31;
constexpr uint16_t GD_WHEEL = 0x38;
constexpr uint16_t CONSUMER_AC_PAN = 0x0238;

constexpr int MAX_USAGES = 32;
constexpr int STACK_DEPTH = 4;

struct GlobalState {
  uint16_t usagePage = 0;
  int32_t logicalMin = 0;
  uint32_t reportSize = 0;
  uint32_t reportCount = 0;
  uint8_t reportId = 0;
};

struct LocalState {
  uint32_t usages[MAX_USAGES]; // (page << 16) | id; page 0 = use global
  int usageCount = 0;
  uint32_t usageMin = 0;
  uint32_t usageMax = 0;
  bool hasRange = false;
};

uint32_t readUnsigned(const uint8_t *p, int size) {
  uint32_t v = 0;
  for (int i = 0; i < size; i++)
    v |= (uint32_t)p[i] << (8 * i);
  return v;
}

int32_t readSigned(const uint8_t *p, int size) {
  switch (size) {
  case 1:
    return (int8_t)p[0];
  case 2:
    return (int16_t)readUnsigned(p, 2);
  case 4:
    return (int32_t)readUnsigned(p, 4);
  default:
    return 0;
  }
}

// Full 32-bit usage (page << 16 | id) of field slot `i` of the current item.
uint32_t usageAt(const LocalState &local, const GlobalState &global, int i) {
  uint32_t u = 0;
  if (local.usageCount > 0) {
    u = local.usages[i < local.usageCount ? i : local.usageCount - 1];
  } else if (local.hasRange) {
    u = local.usageMin + (uint32_t)i;
    if (u > local.usageMax)
      u = local.usageMax;
  } else {
    return 0;
  }
  if ((u >> 16) == 0)
    u |= (uint32_t)global.usagePage << 16;
  return u;
}

void setField(HIDField &f, uint16_t offset, uint8_t size, bool isSigned) {
  if (f.valid)
    return; // keep the first match
  f.valid = true;
  f.bitOffset = offset;
  f.bitSize = size;
  f.isSigned = isSigned;
}

} // namespace

namespace HIDReportParser {

HIDLayout parse(const uint8_t *desc, size_t len) {
  HIDLayout layout;
  if (desc == nullptr)
    return layout;

  GlobalState global;
  GlobalState stack[STACK_DEPTH];
  int stackTop = 0;
  LocalState local;
  // Input bit offset per report ID (payload only, without the ID byte).
  static uint16_t inputOffset[256];
  memset(inputOffset, 0, sizeof(inputOffset));

  // Mouse fields are collected per report ID; the mouse report is the one
  // where X is found, and only fields of that same report are kept.
  HIDMouseLayout mouseById[4]; // small cache: indexes by first-seen order
  uint8_t mouseIds[4] = {0};
  int mouseIdCount = 0;
  auto mouseFor = [&](uint8_t id) -> HIDMouseLayout * {
    for (int k = 0; k < mouseIdCount; k++)
      if (mouseIds[k] == id)
        return &mouseById[k];
    if (mouseIdCount >= 4)
      return nullptr;
    mouseIds[mouseIdCount] = id;
    mouseById[mouseIdCount].reportId = id;
    return &mouseById[mouseIdCount++];
  };

  size_t i = 0;
  while (i < len) {
    const uint8_t prefix = desc[i];
    if (prefix == 0xFE) { // long item: skip
      if (i + 1 >= len)
        break;
      i += 3 + desc[i + 1];
      continue;
    }
    int size = prefix & 0x03;
    if (size == 3)
      size = 4;
    const uint8_t type = (prefix >> 2) & 0x03;
    const uint8_t tag = (prefix >> 4) & 0x0F;
    if (i + 1 + size > len)
      break;
    const uint8_t *data = &desc[i + 1];
    const uint32_t uval = readUnsigned(data, size);

    if (type == 0) { // Main
      if (tag == 0x08) { // Input
        const bool isConst = uval & 0x01;
        const bool isVariable = uval & 0x02;
        const uint8_t id = global.reportId;
        const uint16_t start = inputOffset[id];
        const uint32_t fieldSize = global.reportSize;
        const uint32_t count = global.reportCount;
        const bool isSigned = global.logicalMin < 0;

        if (!isConst && fieldSize > 0 && fieldSize <= 32) {
          if (isVariable) {
            for (uint32_t n = 0; n < count && n < MAX_USAGES; n++) {
              const uint32_t u = usageAt(local, global, (int)n);
              const uint16_t page = u >> 16;
              const uint16_t uid = u & 0xFFFF;
              const uint16_t off = start + n * fieldSize;
              HIDMouseLayout *m = nullptr;
              if (page == PAGE_BUTTON && uid == 1 && fieldSize == 1) {
                if ((m = mouseFor(id)) != nullptr) {
                  // Buttons are consecutive 1-bit fields starting here.
                  uint32_t buttons = count - n;
                  setField(m->buttons, off, buttons > 16 ? 16 : buttons,
                           false);
                }
              } else if (page == PAGE_GENERIC_DESKTOP && uid == GD_X) {
                if ((m = mouseFor(id)) != nullptr)
                  setField(m->x, off, fieldSize, isSigned);
              } else if (page == PAGE_GENERIC_DESKTOP && uid == GD_Y) {
                if ((m = mouseFor(id)) != nullptr)
                  setField(m->y, off, fieldSize, isSigned);
              } else if (page == PAGE_GENERIC_DESKTOP && uid == GD_WHEEL) {
                if ((m = mouseFor(id)) != nullptr)
                  setField(m->wheel, off, fieldSize, isSigned);
              } else if (page == PAGE_CONSUMER && uid == CONSUMER_AC_PAN) {
                if ((m = mouseFor(id)) != nullptr)
                  setField(m->pan, off, fieldSize, isSigned);
              }
            }
          } else {
            // Array: a consumer control array holds the pressed usages.
            const uint32_t u = usageAt(local, global, 0);
            if ((u >> 16) == PAGE_CONSUMER && !layout.consumer.valid &&
                fieldSize <= 16) {
              layout.consumer.valid = true;
              layout.consumer.reportId = id;
              layout.consumer.bitOffset = start;
              layout.consumer.bitSize = fieldSize;
              layout.consumer.count = count > 255 ? 255 : count;
            }
          }
        }
        inputOffset[id] = start + fieldSize * count;
      }
      local = LocalState(); // locals reset after every main item
    } else if (type == 1) { // Global
      switch (tag) {
      case 0x0:
        global.usagePage = uval;
        break;
      case 0x1:
        global.logicalMin = readSigned(data, size);
        break;
      case 0x7:
        global.reportSize = uval;
        break;
      case 0x8:
        global.reportId = uval;
        layout.usesReportIds = true;
        break;
      case 0x9:
        global.reportCount = uval;
        break;
      case 0xA:
        if (stackTop < STACK_DEPTH)
          stack[stackTop++] = global;
        break;
      case 0xB:
        if (stackTop > 0)
          global = stack[--stackTop];
        break;
      default:
        break;
      }
    } else if (type == 2) { // Local
      // A 4-byte usage carries its own page in the high 16 bits.
      const uint32_t u = (size == 4) ? uval : (uval & 0xFFFF);
      switch (tag) {
      case 0x0:
        if (local.usageCount < MAX_USAGES)
          local.usages[local.usageCount++] = u;
        break;
      case 0x1:
        local.usageMin = u;
        local.hasRange = true;
        break;
      case 0x2:
        local.usageMax = u;
        local.hasRange = true;
        break;
      default:
        break;
      }
    }
    i += 1 + size;
  }

  for (int k = 0; k < mouseIdCount; k++) {
    if (mouseById[k].x.valid && mouseById[k].y.valid) {
      layout.mouse = mouseById[k];
      layout.mouse.valid = true;
      break;
    }
  }
  return layout;
}

int32_t readField(const uint8_t *payload, size_t len, uint16_t bitOffset,
                  uint8_t bitSize, bool isSigned) {
  if (bitSize == 0 || bitSize > 32 ||
      (size_t)(bitOffset + bitSize + 7) / 8 > len)
    return 0;
  uint32_t v = 0;
  for (uint8_t b = 0; b < bitSize; b++) {
    const uint16_t bit = bitOffset + b;
    if (payload[bit / 8] & (1u << (bit % 8)))
      v |= (1u << b);
  }
  if (isSigned && bitSize < 32 && (v & (1u << (bitSize - 1))))
    v |= ~((1u << bitSize) - 1); // sign-extend
  return (int32_t)v;
}

static int32_t readF(const HIDField &f, const uint8_t *p, size_t len) {
  return f.valid ? readField(p, len, f.bitOffset, f.bitSize, f.isSigned) : 0;
}

static int32_t clamp(int32_t v, int32_t lo, int32_t hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

MouseInput decodeMouse(const HIDMouseLayout &layout, const uint8_t *payload,
                       size_t len) {
  MouseInput in;
  in.buttons = (uint16_t)readF(layout.buttons, payload, len);
  in.x = (int16_t)clamp(readF(layout.x, payload, len), -32767, 32767);
  in.y = (int16_t)clamp(readF(layout.y, payload, len), -32767, 32767);
  in.wheel = (int8_t)clamp(readF(layout.wheel, payload, len), -127, 127);
  in.pan = (int8_t)clamp(readF(layout.pan, payload, len), -127, 127);
  return in;
}

size_t decodeConsumer(const HIDConsumerLayout &layout, const uint8_t *payload,
                      size_t len, uint16_t *usages, size_t maxUsages) {
  size_t n = 0;
  for (uint8_t k = 0; k < layout.count && n < maxUsages; k++) {
    usages[n++] = (uint16_t)readField(
        payload, len, layout.bitOffset + k * layout.bitSize, layout.bitSize,
        false);
  }
  return n;
}

} // namespace HIDReportParser
