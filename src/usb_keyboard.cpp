// Teclado USB via USB Host do ESP32-S3, usando a biblioteca HID corrigida em
// lib/ESP32_USB_Host_HID (mesma do projeto ESP32S3-USB-HID-To-BLE, ver
// lib/ESP32_USB_Host_HID/PATCHES.md).
//
// Pontos herdados daquele projeto:
//  * enum_filter_cb: o core Arduino-ESP32 3.x vem com
//    CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK=y. Sem este callback o
//    ESP-IDF cancela a enumeração de TODO dispositivo, sem log nenhum.
//  * Fila de eventos criada ANTES de hid_host_install().
//  * Teclado em protocolo boot (relatório fixo de 8 bytes) + SET_IDLE(0).
//  * Teclado em protocolo boot. Mouse e teclas multimídia (Consumer Control) são
//    lidos em protocolo "report" e decodificados pelo report descriptor
//    (HIDReportParser, do mesmo projeto); mouse sem descritor útil cai no boot.
//  * Interfaces sem nada útil (vendor, etc.) não são abertas: o S3 tem só 8
//    canais de host. O descritor delas é impresso para análise.
//  * Modo ponte (app USB HID -> BLE): os relatórios vão crus para callbacks.

#include "usb_keyboard.h"

#include <string.h>

#include "debug.h"
#include "hid_host.h"
#include "usb/usb_host.h"

namespace {

// --- estado ----------------------------------------------------------------
struct HidEvent {
  hid_host_device_handle_t handle;
  hid_host_driver_event_t event;
};

QueueHandle_t s_hidEvents = nullptr;  // CONNECTED vindos do driver
QueueHandle_t s_keyQueue = nullptr;   // KeyEvent para o app
TaskHandle_t s_hidTask = nullptr;

volatile hid_host_device_handle_t s_kbd = nullptr;  // teclado em uso
volatile bool s_ledsDirty = false;
volatile bool s_otherDev = false;  // interface HID não-teclado presente

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
KeyboardStatus s_status = {};
uint8_t s_prevReport[8] = {};

// Último dispositivo visto no enum_filter_cb (VID/PID não vêm na API HID).
volatile uint16_t s_lastVid = 0, s_lastPid = 0;

// --- interfaces abertas e dispositivos -------------------------------------
enum class TipoIface : uint8_t { TECLADO, MOUSE_BOOT, RELATORIO };
struct Iface {
  hid_host_device_handle_t h;
  uint8_t addr;
  TipoIface tipo;
  HIDLayout layout;   // só TipoIface::RELATORIO
};
constexpr int MAX_IFACES = 8;
constexpr int MAX_DISP = 6;
Iface s_ifaces[MAX_IFACES] = {};
DispositivoUsb s_disp[MAX_DISP] = {};
int s_nDisp = 0;

// Modo ponte
volatile UsbKeyboard::CbTeclado s_cbTeclado = nullptr;
volatile UsbKeyboard::CbMouse s_cbMouse = nullptr;
volatile UsbKeyboard::CbMidia s_cbMidia = nullptr;

Iface *acharIface(hid_host_device_handle_t h) {
  for (auto &i : s_ifaces)
    if (i.h == h) return &i;
  return nullptr;
}

// UTF-16 do string descriptor -> ASCII (o que não for ASCII vira '?')
void stringUsb(const usb_str_desc_t *d, char *out, size_t n) {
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

// Registra a interface aberta e o dispositivo dono dela (VID/PID e nome do USB)
void registrarIface(hid_host_device_handle_t h, uint8_t addr, TipoIface tipo, const HIDLayout *layout) {
  DispositivoUsb novo = {};
  novo.addr = addr;
  usb_device_handle_t dev = hid_host_device_get_usb_handle(h);
  const usb_device_desc_t *dd = nullptr;
  if (dev && usb_host_get_device_descriptor(dev, &dd) == ESP_OK && dd) {
    novo.vid = dd->idVendor;
    novo.pid = dd->idProduct;
  }
  usb_device_info_t info;
  if (dev && usb_host_device_info(dev, &info) == ESP_OK) {
    stringUsb(info.str_desc_product, novo.nome, sizeof(novo.nome));
    if (!novo.nome[0]) stringUsb(info.str_desc_manufacturer, novo.nome, sizeof(novo.nome));
  }
  if (!novo.nome[0]) snprintf(novo.nome, sizeof(novo.nome), "%04X:%04X", novo.vid, novo.pid);

  portENTER_CRITICAL(&s_mux);
  for (auto &i : s_ifaces)
    if (!i.h) {
      i.h = h;
      i.addr = addr;
      i.tipo = tipo;
      if (layout) i.layout = *layout;
      break;
    }
  DispositivoUsb *d = nullptr;
  for (int k = 0; k < s_nDisp; k++)
    if (s_disp[k].addr == addr) d = &s_disp[k];
  if (!d && s_nDisp < MAX_DISP) {
    d = &s_disp[s_nDisp++];
    *d = novo;
  }
  if (d) {
    if (tipo == TipoIface::TECLADO) d->teclado = true;
    if (tipo == TipoIface::MOUSE_BOOT || (layout && layout->mouse.valid)) d->mouse = true;
    if (layout && layout->consumer.valid) d->midia = true;
  }
  portEXIT_CRITICAL(&s_mux);
  DBG(DBG_USB, "  dispositivo addr %u: \"%s\" %04X:%04X", addr, novo.nome, novo.vid, novo.pid);
}

void removerIface(hid_host_device_handle_t h) {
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
    for (int k = 0; k < s_nDisp; k++)
      if (s_disp[k].addr == addr) {
        s_disp[k] = s_disp[--s_nDisp];
        break;
      }
  }
  portEXIT_CRITICAL(&s_mux);
}

// Relatórios de mouse/mídia em protocolo "report" (com ou sem report ID)
void despacharRelatorio(const Iface &f, const uint8_t *data, size_t len) {
  uint8_t id = 0;
  if (f.layout.usesReportIds) {
    if (len < 1) return;
    id = data[0];
    data++;
    len--;
  }
  const UsbKeyboard::CbMouse cbm = s_cbMouse;
  const UsbKeyboard::CbMidia cbc = s_cbMidia;
  if (f.layout.mouse.valid && id == f.layout.mouse.reportId) {
    if (cbm) cbm(HIDReportParser::decodeMouse(f.layout.mouse, data, len));
  } else if (f.layout.consumer.valid && id == f.layout.consumer.reportId) {
    if (cbc) {
      uint16_t usos[4] = {0};
      const size_t n = HIDReportParser::decodeConsumer(f.layout.consumer, data, len, usos, 4);
      cbc(usos, n);
    }
  }
}

// Mouse boot: [botões, X, Y] + roda opcional
void despacharMouseBoot(const uint8_t *data, size_t len) {
  const UsbKeyboard::CbMouse cbm = s_cbMouse;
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
  if (code <= 0x1D && caps) shift = !shift;  // letras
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
      if (s_hidTask) xTaskNotifyGive(s_hidTask);  // LEDs são enviados pela hid_task
    }
    ev.ascii = toAscii(code, mods, caps);
  }
  // A fila é alimentada SEMPRE, fora do DBG: com o log de teclas desligado os argumentos do
  // DBG não são avaliados (antes o xQueueSend ficava lá dentro e nenhuma tecla chegava).
  const bool naFila = xQueueSend(s_keyQueue, &ev, 0) == pdTRUE;
  if (!naFila) DBG(DBG_SYS, "USB: fila de teclas cheia, evento 0x%02X perdido", code);
  const char *name = UsbKeyboard::keyName(code);
  DBG(DBG_KEY, "%s 0x%02X mods=0x%02X %s%c", pressed ? "DOWN" : "UP  ", code, mods,
      name ? name : "", (!name && ev.ascii >= 0x20 && ev.ascii < 0x7F) ? ev.ascii : ' ');
}

// Relatório boot: [mods][reservado][k1..k6]
void handleBootReport(const uint8_t *r, size_t len) {
  if (len < 8) {
    DBG(DBG_USB, "Relatório curto demais (%u bytes), ignorado", (unsigned)len);
    return;
  }
  if (len > 8) DBG(DBG_USB, "Relatório com %u bytes (esperado 8 no modo boot) - usando os 8 primeiros", (unsigned)len);

  const uint8_t mods = r[0];
  const uint8_t *keys = r + 2;
  const uint8_t *prev = s_prevReport + 2;

  if (keys[0] == 0x01) {  // ErrorRollOver: teclas demais ao mesmo tempo
    DBG(DBG_KEY, "ErrorRollOver (fantasma) - relatório ignorado");
    return;
  }
  if (mods != s_prevReport[0]) DBG(DBG_KEY, "Modificadores 0x%02X -> 0x%02X", s_prevReport[0], mods);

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
  else DBG(DBG_USB, "  %s: FALHOU (%s)", what, esp_err_to_name(err));
}

// --- USB Host lib ----------------------------------------------------------
#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
bool enumFilterCb(const usb_device_desc_t *d, uint8_t *bConfigurationValue) {
  s_lastVid = d->idVendor;
  s_lastPid = d->idProduct;
  // Roda dentro da task do USB Host: printf direto, sem bloquear muito.
  DBG(DBG_USB, "ENUM %04X:%04X  USB %X.%02X  classe %02X/%02X/%02X  EP0 %u  configs %u",
      d->idVendor, d->idProduct, d->bcdUSB >> 8, d->bcdUSB & 0xFF, d->bDeviceClass,
      d->bDeviceSubClass, d->bDeviceProtocol, d->bMaxPacketSize0, d->bNumConfigurations);
  if (d->bDeviceClass == 0x09) DBG(DBG_USB, "  -> é um HUB USB");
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
    DBG(DBG_USB, "usb_host_install FALHOU: %s", esp_err_to_name(err));
    vTaskDelete(nullptr);
  }
  xTaskNotifyGive(static_cast<TaskHandle_t>(arg));

  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
      DBG(DBG_USB, "Host lib: sem clientes, liberando dispositivos");
      usb_host_device_free_all();
    }
    if (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE) DBG(DBG_USB, "Host lib: todos os dispositivos liberados");
  }
}

// --- callbacks da biblioteca HID (rodam na task de fundo do driver) --------
void interfaceCb(hid_host_device_handle_t h, const hid_host_interface_event_t event, void *) {
  hid_host_dev_params_t p;
  if (hid_host_device_get_params(h, &p) != ESP_OK) return;

  switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
      uint8_t data[64];
      size_t len = 0;
      if (hid_host_device_get_raw_input_report_data(h, data, sizeof(data), &len) != ESP_OK) {
        DBG(DBG_USB, "Falha ao ler relatório (addr %u if %u)", p.addr, p.iface_num);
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
        const UsbKeyboard::CbTeclado cbt = s_cbTeclado;
        if (cbt) {
          // Ponte: relatório cru para o BLE; aqui só o estado para a tela/@ST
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
      if (const Iface *f = acharIface(h)) {
        if (f->tipo == TipoIface::MOUSE_BOOT) despacharMouseBoot(data, len);
        else if (f->tipo == TipoIface::RELATORIO) despacharRelatorio(*f, data, len);
      }
      break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
      s_otherDev = false;
      DBG(DBG_USB, "DESCONECTADO addr %u iface %u (%s)", p.addr, p.iface_num, protoName(p.proto));
      if (h == s_kbd) {
        s_kbd = nullptr;
        resetKeyboardState();
        DBG(DBG_USB, "Teclado removido. Relatórios recebidos: %lu, erros: %lu", (unsigned long)s_reportCount,
            (unsigned long)s_errorCount);
      }
      removerIface(h);
      logErr("hid_host_device_close", hid_host_device_close(h));
      break;

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
      s_errorCount++;
      DBG(DBG_USB, "ERRO de transferência addr %u iface %u (total %lu)", p.addr, p.iface_num,
          (unsigned long)s_errorCount);
      break;

    default:
      DBG(DBG_USB, "Evento de interface desconhecido %d", (int)event);
      break;
  }
}

void driverCb(hid_host_device_handle_t h, const hid_host_driver_event_t event, void *) {
  const HidEvent ev{h, event};
  if (xQueueSend(s_hidEvents, &ev, 0) != pdTRUE) DBG(DBG_USB, "Fila de eventos HID cheia!");
}

// --- task do app: abre interfaces e envia LEDs -----------------------------
// Requisições de controle (SET_PROTOCOL, SET_REPORT...) bloqueiam até a
// resposta, então NÃO podem rodar dentro dos callbacks do driver.
void onConnected(hid_host_device_handle_t h) {
  hid_host_dev_params_t p;
  if (hid_host_device_get_params(h, &p) != ESP_OK) {
    DBG(DBG_USB, "CONNECTED sem parâmetros válidos");
    return;
  }
  DBG(DBG_USB, "INTERFACE HID addr %u iface %u subclasse %u (%s) protocolo %u (%s)", p.addr, p.iface_num,
      p.sub_class, p.sub_class == HID_SUBCLASS_BOOT_INTERFACE ? "boot" : "sem boot", p.proto, protoName(p.proto));

  size_t descLen = 0;
  const uint8_t *desc = hid_host_get_report_descriptor(h, &descLen);
  if (desc && descLen) {
    char label[48];
    snprintf(label, sizeof(label), "Report descriptor addr %u iface %u", p.addr, p.iface_num);
    DBG_HEX(DBG_DESC, label, desc, descLen);
  } else {
    DBG(DBG_DESC, "  report descriptor indisponível");
  }

  const hid_host_device_config_t cfgIface = {.callback = interfaceCb, .callback_arg = nullptr};

  if (p.proto != HID_PROTOCOL_KEYBOARD || p.sub_class != HID_SUBCLASS_BOOT_INTERFACE) {
    // Mouse / multimídia: lidos pelo report descriptor (protocolo "report")
    const HIDLayout layout = HIDReportParser::parse(desc, descLen);
    const bool relatorio = layout.mouse.valid || layout.consumer.valid;
    const bool mouseBoot = !relatorio && p.proto == HID_PROTOCOL_MOUSE;
    if (!relatorio && !mouseBoot) {
      DBG(DBG_USB, "  -> nada util (nem teclado, mouse ou midia): interface NAO aberta");
      s_otherDev = true;
      return;
    }
    DBG(DBG_USB, "  -> %s: mouse=%s(id %u) midia=%s(id %u)", relatorio ? "protocolo report" : "mouse boot",
        layout.mouse.valid ? "sim" : "nao", layout.mouse.reportId, layout.consumer.valid ? "sim" : "nao",
        layout.consumer.reportId);
    esp_err_t e = hid_host_device_open(h, &cfgIface);
    logErr("hid_host_device_open", e);
    if (e != ESP_OK) {
      DBG(DBG_USB, "  (sem canais de host livres? o S3 tem 8, contando hub e EP0)");
      return;
    }
    if (p.sub_class == HID_SUBCLASS_BOOT_INTERFACE)
      logErr(relatorio ? "SET_PROTOCOL(report)" : "SET_PROTOCOL(boot)",
             hid_class_request_set_protocol(h, relatorio ? HID_REPORT_PROTOCOL_REPORT : HID_REPORT_PROTOCOL_BOOT));
    registrarIface(h, p.addr, relatorio ? TipoIface::RELATORIO : TipoIface::MOUSE_BOOT, relatorio ? &layout : nullptr);
    e = hid_host_device_start(h);
    logErr("hid_host_device_start", e);
    if (e != ESP_OK) removerIface(h);
    return;
  }
  if (s_kbd != nullptr) {
    DBG(DBG_USB, "  -> já existe um teclado em uso, este será ignorado");
    return;
  }

  esp_err_t err = hid_host_device_open(h, &cfgIface);
  logErr("hid_host_device_open", err);
  if (err != ESP_OK) {
    DBG(DBG_USB, "  (sem canais de host livres? o S3 tem 8, contando hub e EP0)");
    return;
  }
  logErr("SET_PROTOCOL(boot)", hid_class_request_set_protocol(h, HID_REPORT_PROTOCOL_BOOT));
  logErr("SET_IDLE(0)", hid_class_request_set_idle(h, 0, 0));

  memset(s_prevReport, 0, sizeof(s_prevReport));
  registrarIface(h, p.addr, TipoIface::TECLADO, nullptr);
  uint16_t vid = s_lastVid, pid = s_lastPid;
  for (int k = 0; k < s_nDisp; k++)
    if (s_disp[k].addr == p.addr) {
      vid = s_disp[k].vid;
      pid = s_disp[k].pid;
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
    removerIface(h);
    resetKeyboardState();
    return;
  }
  s_otherDev = false;
  DBG(DBG_USB, "TECLADO PRONTO %04X:%04X (addr %u iface %u)", vid, pid, p.addr, p.iface_num);
  s_ledsDirty = true;  // sincroniza LEDs com o estado interno
}

void sendLeds() {
  hid_host_device_handle_t h = s_kbd;
  if (!h) return;
  // Relatório de saída boot: bit0 Num, bit1 Caps, bit2 Scroll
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
      else DBG(DBG_USB, "Evento de driver desconhecido %d", (int)ev.event);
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
  DBG(DBG_USB, "Instalando USB Host (enum filter %s)...",
#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
      "ATIVO"
#else
      "não exigido"
#endif
  );
  s_keyQueue = xQueueCreate(64, sizeof(KeyEvent));
  // A fila precisa existir ANTES de hid_host_install: o driver pode chamar
  // driverCb assim que é instalado.
  s_hidEvents = xQueueCreate(10, sizeof(HidEvent));
  if (!s_keyQueue || !s_hidEvents) {
    DBG(DBG_USB, "Sem memória para as filas");
    return false;
  }

  if (xTaskCreatePinnedToCore(usbLibTask, "usb_lib", 4096, xTaskGetCurrentTaskHandle(), 2, nullptr, 0) != pdPASS) {
    DBG(DBG_USB, "Falha ao criar task usb_lib");
    return false;
  }
  if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 0) {
    DBG(DBG_USB, "USB Host não respondeu em 1 s");
    return false;
  }
  DBG(DBG_USB, "USB Host instalado");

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
    DBG(DBG_USB, "hid_host_install FALHOU: %s", esp_err_to_name(err));
    return false;
  }
  if (xTaskCreatePinnedToCore(hidTask, "hid_app", 4096, nullptr, 2, &s_hidTask, 0) != pdPASS) {
    DBG(DBG_USB, "Falha ao criar task hid_app");
    return false;
  }
  DBG(DBG_USB, "Driver HID pronto - conecte o teclado na porta USB (OTG)");
  return true;
}

bool outroDispositivo() { return s_otherDev && s_kbd == nullptr; }

void modoPonte(CbTeclado teclado, CbMouse mouse, CbMidia midia) {
  s_cbTeclado = teclado;
  s_cbMouse = mouse;
  s_cbMidia = midia;
  DBG(DBG_USB, "Modo ponte %s", teclado ? "LIGADO (relatorios vao para o BLE)" : "desligado");
}

void definirLeds(uint8_t leds) {
  portENTER_CRITICAL(&s_mux);
  s_status.numLock = leds & 1;
  s_status.capsLock = leds & 2;
  s_status.scrollLock = leds & 4;
  portEXIT_CRITICAL(&s_mux);
  s_ledsDirty = true;
  if (s_hidTask) xTaskNotifyGive(s_hidTask);
}

int dispositivos(DispositivoUsb *out, int max) {
  portENTER_CRITICAL(&s_mux);
  const int n = s_nDisp < max ? s_nDisp : max;
  for (int k = 0; k < n; k++) out[k] = s_disp[k];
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
  DBG(DBG_SYS, "USB: teclado %s %04X:%04X | relatórios %lu | erros %lu | mods 0x%02X | Caps %u Num %u Scroll %u",
      st.connected ? "CONECTADO" : "ausente", st.vid, st.pid, (unsigned long)s_reportCount,
      (unsigned long)s_errorCount, st.modifiers, st.capsLock, st.numLock, st.scrollLock);
}

const char *keyName(uint8_t c) {
  switch (c) {
    case 0x28: return "Enter";
    case 0x29: return "Esc";
    case 0x2A: return "Bksp";
    case 0x2B: return "Tab";
    case 0x2C: return "Espaco";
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
    case 0x4F: return "Dir";
    case 0x50: return "Esq";
    case 0x51: return "Baixo";
    case 0x52: return "Cima";
    case 0x53: return "NumLk";
    default: break;
  }
  if (c >= 0x3A && c <= 0x45) return kFKeys[c - 0x3A];
  return nullptr;
}

}  // namespace UsbKeyboard
