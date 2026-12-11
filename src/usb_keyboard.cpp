// USB keyboard through the ESP32-S3 USB Host, using the fixed HID library in
// lib/ESP32_USB_Host_HID (the same as the ESP32S3-USB-HID-To-BLE project, see
// lib/ESP32_USB_Host_HID/PATCHES.md).
//
// Points inherited from that project:
//  * enum_filter_cb: Arduino-ESP32 core 3.x comes with
//    CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK=y. Without this callback
//    ESP-IDF cancels the enumeration of EVERY device, without any log.
//  * The event queue is created BEFORE hid_host_install().
//  * Keyboard in boot protocol (fixed 8 byte report) + SET_IDLE(0).
//  * Mouse and multimedia keys (Consumer Control) are read in "report"
//    protocol and decoded through the report descriptor (HIDReportParser,
//    from the same project); a mouse without a useful descriptor falls back to boot.
//  * Interfaces with nothing useful (vendor, etc.) are not opened: the S3 has only 8
//    host channels. Their descriptor is printed for analysis.
//  * Bridge mode (USB HID -> BLE app): the reports go raw to callbacks.

#include "usb_keyboard.h"

#include <string.h>

#include "debug.h"
#include "hid_host.h"
#include "usb/usb_host.h"

namespace {

// --- state -----------------------------------------------------------------
struct HidEvent {
  hid_host_device_handle_t handle;
  hid_host_driver_event_t event;
};

QueueHandle_t s_hidEvents = nullptr;  // CONNECTED events from the driver
QueueHandle_t s_keyQueue = nullptr;   // KeyEvent for the app
TaskHandle_t s_hidTask = nullptr;

volatile hid_host_device_handle_t s_kbd = nullptr;  // keyboard in use
volatile bool s_ledsDirty = false;
volatile bool s_otherDev = false;  // non-keyboard HID interface present

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
KeyboardStatus s_status = {};
uint8_t s_prevReport[8] = {};

// Last device seen in enum_filter_cb (VID/PID do not come in the HID API).
volatile uint16_t s_lastVid = 0, s_lastPid = 0;

// --- open interfaces and devices ------------------------------------------
enum class IfaceType : uint8_t { KEYBOARD, MOUSE_BOOT, REPORT };
struct Iface {
  hid_host_device_handle_t h;
  uint8_t addr;
  IfaceType type;
  HIDLayout layout;   // only IfaceType::REPORT
};
constexpr int MAX_IFACES = 8;
constexpr int MAX_DEV = 6;
Iface s_ifaces[MAX_IFACES] = {};
UsbDevice s_dev[MAX_DEV] = {};
int s_nDev = 0;

// Bridge mode
volatile UsbKeyboard::KeyboardCb s_cbKeyboard = nullptr;
volatile UsbKeyboard::MouseCb s_cbMouse = nullptr;
volatile UsbKeyboard::MediaCb s_cbMedia = nullptr;

Iface *findIface(hid_host_device_handle_t h) {
  for (auto &i : s_ifaces)
    if (i.h == h) return &i;
  return nullptr;
}

// UTF-16 string descriptor -> ASCII (non-ASCII becomes '?')
void usbString(const usb_str_desc_t *d, char *out, size_t n) {
  out[0] = 0;
  if (!d || d->bLength < 4) return;
  size_t k = 0;
  for (int i = 0; i < (d->bLength - 2) / 2 && k + 1 < n; i++) {
    const uint16_t c = d->wData[i];
    out[k++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
  }
  out[k] = 0;
  while (k && out[k - 1] == ' ') out[--k] = 0;
}

// Registers the open interface and the device that owns it (VID/PID and USB name)
void registerIface(hid_host_device_handle_t h, uint8_t addr, IfaceType type, const HIDLayout *layout) {
  UsbDevice found = {};
  found.addr = addr;
  usb_device_handle_t udev = hid_host_device_get_usb_handle(h);
  const usb_device_desc_t *dd = nullptr;
  if (udev && usb_host_get_device_descriptor(udev, &dd) == ESP_OK && dd) {
    found.vid = dd->idVendor;
    found.pid = dd->idProduct;
  }
  usb_device_info_t uinfo;
  if (udev && usb_host_device_info(udev, &uinfo) == ESP_OK) {
    usbString(uinfo.str_desc_product, found.name, sizeof(found.name));
    if (!found.name[0]) usbString(uinfo.str_desc_manufacturer, found.name, sizeof(found.name));
  }
  if (!found.name[0]) snprintf(found.name, sizeof(found.name), "%04X:%04X", found.vid, found.pid);

  portENTER_CRITICAL(&s_mux);
  for (auto &i : s_ifaces)
    if (!i.h) {
      i.h = h;
      i.addr = addr;
      i.type = type;
      if (layout) i.layout = *layout;
      break;
    }
  UsbDevice *d = nullptr;
  for (int k = 0; k < s_nDev; k++)
    if (s_dev[k].addr == addr) d = &s_dev[k];
  if (!d && s_nDev < MAX_DEV) {
    d = &s_dev[s_nDev++];
    *d = found;
  }
  if (d) {
    if (type == IfaceType::KEYBOARD) d->keyboard = true;
    if (type == IfaceType::MOUSE_BOOT || (layout && layout->mouse.valid)) d->mouse = true;
    if (layout && layout->consumer.valid) d->media = true;
  }
  portEXIT_CRITICAL(&s_mux);
  DBG(DBG_USB, "  device addr %u: \"%s\" %04X:%04X", addr, found.name, found.vid, found.pid);
}

void removeIface(hid_host_device_handle_t h) {
  portENTER_CRITICAL(&s_mux);
  uint8_t addr = 0;
  for (auto &i : s_ifaces)
    if (i.h == h) {
      addr = i.addr;
      i = Iface{};
    }
  bool restam = false;
  for (auto &i : s_ifaces) restam |= (i.h && i.addr == addr);
  if (addr && !restam) {
    for (int k = 0; k < s_nDev; k++)
      if (s_dev[k].addr == addr) {
        s_dev[k] = s_dev[--s_nDev];
        break;
      }
  }
  portEXIT_CRITICAL(&s_mux);
}

// Mouse/media reports in "report" protocol (with or without report ID)
void dispatchReport(const Iface &f, const uint8_t *data, size_t len) {
  uint8_t id = 0;
  if (f.layout.usesReportIds) {
    if (len < 1) return;
    id = data[0];
    data++;
    len--;
  }
  const UsbKeyboard::MouseCb cbm = s_cbMouse;
  const UsbKeyboard::MediaCb cbc = s_cbMedia;
  if (f.layout.mouse.valid && id == f.layout.mouse.reportId) {
    if (cbm) cbm(HIDReportParser::decodeMouse(f.layout.mouse, data, len));
  } else if (f.layout.consumer.valid && id == f.layout.consumer.reportId) {
    if (cbc) {
      uint16_t usages[4] = {0};
      const size_t n = HIDReportParser::decodeConsumer(f.layout.consumer, data, len, usages, 4);
      cbc(usages, n);
    }
  }
}

// Boot mouse: [buttons, X, Y] + optional wheel
void dispatchBootMouse(const uint8_t *data, size_t len) {
  const UsbKeyboard::MouseCb cbm = s_cbMouse;
  if (len < 3 || !cbm) return;
  MouseInput m;
  m.buttons = data[0];
  m.x = (int8_t)data[1];
  m.y = (int8_t)data[2];
  m.wheel = len >= 4 ? (int8_t)data[3] : 0;
  m.pan = 0;
  cbm(m);
}

uint32_t s_reportCount = 0;
uint32_t s_errorCount = 0;

const char *protoName(uint8_t p) {
  switch (p) {
    case HID_PROTOCOL_NONE: return "NONE";
    case HID_PROTOCOL_KEYBOARD: return "KEYBOARD";
    case HID_PROTOCOL_MOUSE: return "MOUSE";
    default: return "?";
  }
}

// --- HID -> ASCII (layout US) ----------------------------------------------
const char kNormal[] = "abcdefghijklmnopqrstuvwxyz1234567890\n\x1b\b\t -=[]\\#;'`,./";
const char kShift[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\x1b\b\t _+{}|~:\"~<>?";

char toAscii(uint8_t code, uint8_t mods, bool caps) {
  if (code < 0x04 || code > 0x38) return 0;
  bool shift = mods & 0x22;
  if (code <= 0x1D && caps) shift = !shift;  // letters
  return (shift ? kShift : kNormal)[code - 0x04];
}

bool contains(const uint8_t *keys, uint8_t code) {
  for (int i = 0; i < 6; i++)
    if (keys[i] == code) return true;
  return false;
}

void pushEvent(uint8_t code, uint8_t mods, bool pressed) {
  KeyEvent ev{code, mods, pressed, 0};
  if (pressed) {
    bool lockChanged = true;
    portENTER_CRITICAL(&s_mux);
    switch (code) {
      case 0x39: s_status.capsLock = !s_status.capsLock; break;
      case 0x53: s_status.numLock = !s_status.numLock; break;
      case 0x47: s_status.scrollLock = !s_status.scrollLock; break;
      default: lockChanged = false;
    }
    const bool caps = s_status.capsLock;
    portEXIT_CRITICAL(&s_mux);
    if (lockChanged) {
      s_ledsDirty = true;
      if (s_hidTask) xTaskNotifyGive(s_hidTask);  // LEDs are sent by hid_task
    }
    ev.ascii = toAscii(code, mods, caps);
  }
  // The queue is ALWAYS fed, outside DBG: with the key log off the DBG arguments are not
  // evaluated (xQueueSend used to be in there, and no key arrived).
  const bool naFila = xQueueSend(s_keyQueue, &ev, 0) == pdTRUE;
  if (!naFila) DBG(DBG_SYS, "USB: key queue full, event 0x%02X lost", code);
  const char *name = UsbKeyboard::keyName(code);
  DBG(DBG_KEY, "%s 0x%02X mods=0x%02X %s%c", pressed ? "DOWN" : "UP  ", code, mods,
      name ? name : "", (!name && ev.ascii >= 0x20 && ev.ascii < 0x7F) ? ev.ascii : ' ');
}

// Boot report: [mods][reserved][k1..k6]
void handleBootReport(const uint8_t *r, size_t len) {
  if (len < 8) {
    DBG(DBG_USB, "Report too short (%u bytes), ignored", (unsigned)len);
    return;
  }
  if (len > 8) DBG(DBG_USB, "Report with %u bytes (8 expected in boot mode) - using the first 8", (unsigned)len);

  const uint8_t mods = r[0];
  const uint8_t *keys = r + 2;
  const uint8_t *prev = s_prevReport + 2;

  if (keys[0] == 0x01) {  // ErrorRollOver: too many keys at once
    DBG(DBG_KEY, "ErrorRollOver (ghosting) - report ignored");
    return;
  }
  if (mods != s_prevReport[0]) DBG(DBG_KEY, "Modifiers 0x%02X -> 0x%02X", s_prevReport[0], mods);

  for (int i = 0; i < 6; i++)
    if (prev[i] > 0x01 && !contains(keys, prev[i])) pushEvent(prev[i], mods, false);
  for (int i = 0; i < 6; i++)
    if (keys[i] > 0x01 && !contains(prev, keys[i])) pushEvent(keys[i], mods, true);

  memcpy(s_prevReport, r, 8);
  portENTER_CRITICAL(&s_mux);
  s_status.modifiers = mods;
  memcpy(s_status.keys, keys, 6);
  portEXIT_CRITICAL(&s_mux);
}

void resetKeyboardState() {
  memset(s_prevReport, 0, sizeof(s_prevReport));
  portENTER_CRITICAL(&s_mux);
  s_status.connected = false;
  s_status.vid = s_status.pid = 0;
  s_status.modifiers = 0;
  memset(s_status.keys, 0, 6);
  portEXIT_CRITICAL(&s_mux);
}

void logErr(const char *what, esp_err_t err) {
  if (err == ESP_OK) DBG(DBG_USB, "  %s: OK", what);
  else DBG(DBG_USB, "  %s: FAILED (%s)", what, esp_err_to_name(err));
}

// --- USB Host lib ----------------------------------------------------------
#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
bool enumFilterCb(const usb_device_desc_t *d, uint8_t *bConfigurationValue) {
  s_lastVid = d->idVendor;
  s_lastPid = d->idProduct;
  // Runs inside the USB Host task: direct printf, without blocking much.
  DBG(DBG_USB, "ENUM %04X:%04X  USB %X.%02X  class %02X/%02X/%02X  EP0 %u  configs %u",
      d->idVendor, d->idProduct, d->bcdUSB >> 8, d->bcdUSB & 0xFF, d->bDeviceClass,
      d->bDeviceSubClass, d->bDeviceProtocol, d->bMaxPacketSize0, d->bNumConfigurations);
  if (d->bDeviceClass == 0x09) DBG(DBG_USB, "  -> it is a USB HUB");
  *bConfigurationValue = 1;
  return true;
}
#endif

void usbLibTask(void *arg) {
  usb_host_config_t cfg = {};
  cfg.skip_phy_setup = false;
  cfg.intr_flags = ESP_INTR_FLAG_LEVEL1;
#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
  cfg.enum_filter_cb = enumFilterCb;
#endif
  const esp_err_t err = usb_host_install(&cfg);
  if (err != ESP_OK) {
    DBG(DBG_USB, "usb_host_install FAILED: %s", esp_err_to_name(err));
    vTaskDelete(nullptr);
  }
  xTaskNotifyGive(static_cast<TaskHandle_t>(arg));

  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
      DBG(DBG_USB, "Host lib: no clients, freeing devices");
      usb_host_device_free_all();
    }
    if (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE) DBG(DBG_USB, "Host lib: all devices freed");
  }
}

// --- HID library callbacks (they run in the driver background task) --------
void interfaceCb(hid_host_device_handle_t h, const hid_host_interface_event_t event, void *) {
  hid_host_dev_params_t p;
  if (hid_host_device_get_params(h, &p) != ESP_OK) return;

  switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
      uint8_t data[64];
      size_t len = 0;
      if (hid_host_device_get_raw_input_report_data(h, data, sizeof(data), &len) != ESP_OK) {
        DBG(DBG_USB, "Failed to read report (addr %u if %u)", p.addr, p.iface_num);
        break;
      }
      s_reportCount++;
      if (g_debugMask & DBG_RAW) {
        char hex[64 * 3 + 1];
        size_t n = 0;
        for (size_t i = 0; i < len && n + 4 < sizeof(hex); i++) n += snprintf(hex + n, sizeof(hex) - n, "%02X ", data[i]);
        DBG(DBG_RAW, "a%u i%u #%lu [%u] %s", p.addr, p.iface_num, (unsigned long)s_reportCount, (unsigned)len, hex);
      }
      if (h == s_kbd) {
        const UsbKeyboard::KeyboardCb cbt = s_cbKeyboard;
        if (cbt) {
          // Bridge: raw report to BLE; here only the state for the screen/@ST
          if (len >= 8) {
            memcpy(s_prevReport, data, 8);
            portENTER_CRITICAL(&s_mux);
            s_status.modifiers = data[0];
            memcpy(s_status.keys, data + 2, 6);
            portEXIT_CRITICAL(&s_mux);
            cbt(data);
          }
        } else {
          handleBootReport(data, len);
        }
        break;
      }
      if (const Iface *f = findIface(h)) {
        if (f->type == IfaceType::MOUSE_BOOT) dispatchBootMouse(data, len);
        else if (f->type == IfaceType::REPORT) dispatchReport(*f, data, len);
      }
      break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
      s_otherDev = false;
      DBG(DBG_USB, "DISCONNECTED addr %u iface %u (%s)", p.addr, p.iface_num, protoName(p.proto));
      if (h == s_kbd) {
        s_kbd = nullptr;
        resetKeyboardState();
        DBG(DBG_USB, "Keyboard removed. Reports received: %lu, errors: %lu", (unsigned long)s_reportCount,
            (unsigned long)s_errorCount);
      }
      removeIface(h);
      logErr("hid_host_device_close", hid_host_device_close(h));
      break;

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
      s_errorCount++;
      DBG(DBG_USB, "Transfer ERROR addr %u iface %u (total %lu)", p.addr, p.iface_num,
          (unsigned long)s_errorCount);
      break;

    default:
      DBG(DBG_USB, "Unknown interface event %d", (int)event);
      break;
  }
}

void driverCb(hid_host_device_handle_t h, const hid_host_driver_event_t event, void *) {
  const HidEvent ev{h, event};
  if (xQueueSend(s_hidEvents, &ev, 0) != pdTRUE) DBG(DBG_USB, "HID event queue full!");
}

// --- app task: opens interfaces and sends LEDs -----------------------------
// Control requests (SET_PROTOCOL, SET_REPORT...) block until the
// answer, so they CANNOT run inside the driver callbacks.
void onConnected(hid_host_device_handle_t h) {
  hid_host_dev_params_t p;
  if (hid_host_device_get_params(h, &p) != ESP_OK) {
    DBG(DBG_USB, "CONNECTED without valid parameters");
    return;
  }
  DBG(DBG_USB, "INTERFACE HID addr %u iface %u subclass %u (%s) protocol %u (%s)", p.addr, p.iface_num,
      p.sub_class, p.sub_class == HID_SUBCLASS_BOOT_INTERFACE ? "boot" : "no boot", p.proto, protoName(p.proto));

  size_t descLen = 0;
  const uint8_t *desc = hid_host_get_report_descriptor(h, &descLen);
  if (desc && descLen) {
    char label[48];
    snprintf(label, sizeof(label), "Report descriptor addr %u iface %u", p.addr, p.iface_num);
    DBG_HEX(DBG_DESC, label, desc, descLen);
  } else {
    DBG(DBG_DESC, "  report descriptor unavailable");
  }

  const hid_host_device_config_t setupIface = {.callback = interfaceCb, .callback_arg = nullptr};

  if (p.proto != HID_PROTOCOL_KEYBOARD || p.sub_class != HID_SUBCLASS_BOOT_INTERFACE) {
    // Mouse / multimedia: read through the report descriptor ("report" protocol)
    const HIDLayout layout = HIDReportParser::parse(desc, descLen);
    const bool reportProto = layout.mouse.valid || layout.consumer.valid;
    const bool mouseBoot = !reportProto && p.proto == HID_PROTOCOL_MOUSE;
    if (!reportProto && !mouseBoot) {
      DBG(DBG_USB, "  -> nothing useful (no keyboard, mouse or media): interface NOT opened");
      s_otherDev = true;
      return;
    }
    DBG(DBG_USB, "  -> %s: mouse=%s(id %u) media=%s(id %u)", reportProto ? "report protocol" : "mouse boot",
        layout.mouse.valid ? "yes" : "no", layout.mouse.reportId, layout.consumer.valid ? "yes" : "no",
        layout.consumer.reportId);
    esp_err_t e = hid_host_device_open(h, &setupIface);
    logErr("hid_host_device_open", e);
    if (e != ESP_OK) {
      DBG(DBG_USB, "  (no free host channels? the S3 has 8, counting hub and EP0)");
      return;
    }
    if (p.sub_class == HID_SUBCLASS_BOOT_INTERFACE)
      logErr(reportProto ? "SET_PROTOCOL(report)" : "SET_PROTOCOL(boot)",
             hid_class_request_set_protocol(h, reportProto ? HID_REPORT_PROTOCOL_REPORT : HID_REPORT_PROTOCOL_BOOT));
    registerIface(h, p.addr, reportProto ? IfaceType::REPORT : IfaceType::MOUSE_BOOT, reportProto ? &layout : nullptr);
    e = hid_host_device_start(h);
    logErr("hid_host_device_start", e);
    if (e != ESP_OK) removeIface(h);
    return;
  }
  if (s_kbd != nullptr) {
    DBG(DBG_USB, "  -> a keyboard is already in use, this one will be ignored");
    return;
  }

  esp_err_t err = hid_host_device_open(h, &setupIface);
  logErr("hid_host_device_open", err);
  if (err != ESP_OK) {
    DBG(DBG_USB, "  (no free host channels? the S3 has 8, counting hub and EP0)");
    return;
  }
  logErr("SET_PROTOCOL(boot)", hid_class_request_set_protocol(h, HID_REPORT_PROTOCOL_BOOT));
  logErr("SET_IDLE(0)", hid_class_request_set_idle(h, 0, 0));

  memset(s_prevReport, 0, sizeof(s_prevReport));
  registerIface(h, p.addr, IfaceType::KEYBOARD, nullptr);
  uint16_t vid = s_lastVid, pid = s_lastPid;
  for (int k = 0; k < s_nDev; k++)
    if (s_dev[k].addr == p.addr) {
      vid = s_dev[k].vid;
      pid = s_dev[k].pid;
    }
  s_kbd = h;
  portENTER_CRITICAL(&s_mux);
  s_status.connected = true;
  s_status.vid = vid;
  s_status.pid = pid;
  portEXIT_CRITICAL(&s_mux);

  err = hid_host_device_start(h);
  logErr("hid_host_device_start", err);
  if (err != ESP_OK) {
    s_kbd = nullptr;
    removeIface(h);
    resetKeyboardState();
    return;
  }
  s_otherDev = false;
  DBG(DBG_USB, "KEYBOARD READY %04X:%04X (addr %u iface %u)", vid, pid, p.addr, p.iface_num);
  s_ledsDirty = true;  // syncs the LEDs with the internal state
}

void sendLeds() {
  hid_host_device_handle_t h = s_kbd;
  if (!h) return;
  // Boot output report: bit0 Num, bit1 Caps, bit2 Scroll
  uint8_t leds = (s_status.numLock ? 1 : 0) | (s_status.capsLock ? 2 : 0) | (s_status.scrollLock ? 4 : 0);
  const esp_err_t err = hid_class_request_set_report(h, HID_REPORT_TYPE_OUTPUT, 0, &leds, 1);
  DBG(DBG_USB, "LEDs Num=%u Caps=%u Scroll=%u -> %s", leds & 1, (leds >> 1) & 1, (leds >> 2) & 1,
      err == ESP_OK ? "OK" : esp_err_to_name(err));
}

void hidTask(void *) {
  for (;;) {
    HidEvent ev;
    if (xQueueReceive(s_hidEvents, &ev, pdMS_TO_TICKS(20)) == pdTRUE) {
      if (ev.event == HID_HOST_DRIVER_EVENT_CONNECTED) onConnected(ev.handle);
      else DBG(DBG_USB, "Unknown driver event %d", (int)ev.event);
    }
    ulTaskNotifyTake(pdTRUE, 0);
    if (s_ledsDirty) {
      s_ledsDirty = false;
      sendLeds();
    }
  }
}

const char *const kFKeys[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};

}  // namespace

namespace UsbKeyboard {

bool begin() {
  DBG(DBG_USB, "Installing USB Host (enum filter %s)...",
#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
      "ACTIVE"
#else
      "not required"
#endif
  );
  s_keyQueue = xQueueCreate(64, sizeof(KeyEvent));
  // The queue must exist BEFORE hid_host_install: the driver may call
  // driverCb as soon as it is installed.
  s_hidEvents = xQueueCreate(10, sizeof(HidEvent));
  if (!s_keyQueue || !s_hidEvents) {
    DBG(DBG_USB, "Out of memory for the queues");
    return false;
  }

  if (xTaskCreatePinnedToCore(usbLibTask, "usb_lib", 4096, xTaskGetCurrentTaskHandle(), 2, nullptr, 0) != pdPASS) {
    DBG(DBG_USB, "Failed to create task usb_lib");
    return false;
  }
  if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 0) {
    DBG(DBG_USB, "USB Host did not answer within 1 s");
    return false;
  }
  DBG(DBG_USB, "USB Host installed");

  const hid_host_driver_config_t cfg = {
      .create_background_task = true,
      .task_priority = 5,
      .stack_size = 4096,
      .core_id = 0,
      .callback = driverCb,
      .callback_arg = nullptr,
  };
  const esp_err_t err = hid_host_install(&cfg);
  if (err != ESP_OK) {
    DBG(DBG_USB, "hid_host_install FAILED: %s", esp_err_to_name(err));
    return false;
  }
  if (xTaskCreatePinnedToCore(hidTask, "hid_app", 4096, nullptr, 2, &s_hidTask, 0) != pdPASS) {
    DBG(DBG_USB, "Failed to create task hid_app");
    return false;
  }
  DBG(DBG_USB, "HID driver ready - connect the keyboard to the USB (OTG) port");
  return true;
}

bool otherDevice() { return s_otherDev && s_kbd == nullptr; }

void bridgeMode(KeyboardCb keyboard, MouseCb mouse, MediaCb media) {
  s_cbKeyboard = keyboard;
  s_cbMouse = mouse;
  s_cbMedia = media;
  DBG(DBG_USB, "Bridge mode %s", keyboard ? "ON (reports go to BLE)" : "off");
}

void setLeds(uint8_t leds) {
  portENTER_CRITICAL(&s_mux);
  s_status.numLock = leds & 1;
  s_status.capsLock = leds & 2;
  s_status.scrollLock = leds & 4;
  portEXIT_CRITICAL(&s_mux);
  s_ledsDirty = true;
  if (s_hidTask) xTaskNotifyGive(s_hidTask);
}

int devices(UsbDevice *out, int max) {
  portENTER_CRITICAL(&s_mux);
  const int n = s_nDev < max ? s_nDev : max;
  for (int k = 0; k < n; k++) out[k] = s_dev[k];
  portEXIT_CRITICAL(&s_mux);
  return n;
}

bool poll(KeyEvent &ev) { return s_keyQueue && xQueueReceive(s_keyQueue, &ev, 0) == pdTRUE; }

KeyboardStatus status() {
  KeyboardStatus st;
  portENTER_CRITICAL(&s_mux);
  st = s_status;
  portEXIT_CRITICAL(&s_mux);
  st.reports = s_reportCount;
  st.errors = s_errorCount;
  return st;
}

void printStats() {
  const KeyboardStatus st = status();
  DBG(DBG_SYS, "USB: keyboard %s %04X:%04X | reports %lu | errors %lu | mods 0x%02X | Caps %u Num %u Scroll %u",
      st.connected ? "CONNECTED" : "absent", st.vid, st.pid, (unsigned long)s_reportCount,
      (unsigned long)s_errorCount, st.modifiers, st.capsLock, st.numLock, st.scrollLock);
}

const char *keyName(uint8_t c) {
  switch (c) {
    case 0x28: return "Enter";
    case 0x29: return "Esc";
    case 0x2A: return "Bksp";
    case 0x2B: return "Tab";
    case 0x2C: return "Space";
    case 0x39: return "Caps";
    case 0x46: return "PrtSc";
    case 0x47: return "ScrLk";
    case 0x48: return "Pause";
    case 0x49: return "Ins";
    case 0x4A: return "Home";
    case 0x4B: return "PgUp";
    case 0x4C: return "Del";
    case 0x4D: return "End";
    case 0x4E: return "PgDn";
    case 0x4F: return "Right";
    case 0x50: return "Left";
    case 0x51: return "Down";
    case 0x52: return "Up";
    case 0x53: return "NumLk";
    default: break;
  }
  if (c >= 0x3A && c <= 0x45) return kFKeys[c - 0x3A];
  return nullptr;
}

}  // namespace UsbKeyboard
