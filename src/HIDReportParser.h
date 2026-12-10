/**
 * @file HIDReportParser.h
 * @brief Minimal HID report descriptor parser.
 *
 * Finds where the fields the bridge cares about live inside the input reports
 * of a report-protocol interface:
 * - mouse: buttons, X, Y, vertical wheel, horizontal wheel (AC Pan);
 * - consumer control (multimedia keys): array of 16-bit usages.
 * Everything else (vendor reports, system control, outputs, features) is
 * ignored.
 */

#ifndef HID_REPORT_PARSER_H
#define HID_REPORT_PARSER_H

#include <stddef.h>
#include <stdint.h>

/** @brief Location of one field inside an input report (payload, no ID). */
struct HIDField {
  bool valid = false;
  uint16_t bitOffset = 0;
  uint8_t bitSize = 0;
  bool isSigned = false;
};

struct HIDMouseLayout {
  bool valid = false; // X and Y were found
  uint8_t reportId = 0;
  HIDField buttons; // bitSize = number of 1-bit buttons (up to 16)
  HIDField x, y, wheel, pan;
};

struct HIDConsumerLayout {
  bool valid = false;
  uint8_t reportId = 0;
  uint16_t bitOffset = 0;
  uint8_t bitSize = 0; // size of one usage slot
  uint8_t count = 0;   // number of usage slots
};

struct HIDLayout {
  bool usesReportIds = false;
  HIDMouseLayout mouse;
  HIDConsumerLayout consumer;
};

/** @brief Decoded mouse movement, ready to forward. */
struct MouseInput {
  uint16_t buttons;
  int16_t x;
  int16_t y;
  int8_t wheel;
  int8_t pan;
};

namespace HIDReportParser {

/** @brief Parses a report descriptor. Returns the layout found. */
HIDLayout parse(const uint8_t *desc, size_t len);

/**
 * @brief Reads a field from a report payload (bytes after the report ID).
 * Returns 0 if the field is invalid or does not fit in the payload.
 */
int32_t readField(const uint8_t *payload, size_t len, uint16_t bitOffset,
                  uint8_t bitSize, bool isSigned);

/** @brief Decodes a mouse report payload using the layout. */
MouseInput decodeMouse(const HIDMouseLayout &layout, const uint8_t *payload,
                       size_t len);

/**
 * @brief Decodes a consumer report payload into usages (0 = none).
 * @return Number of slots written to @p usages (at most @p maxUsages).
 */
size_t decodeConsumer(const HIDConsumerLayout &layout, const uint8_t *payload,
                      size_t len, uint16_t *usages, size_t maxUsages);

} // namespace HIDReportParser

#endif // HID_REPORT_PARSER_H
