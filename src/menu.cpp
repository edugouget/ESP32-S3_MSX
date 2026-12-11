// menu.cpp - the emulator menu (see menu.h)
#include "menu.h"

#include <TFT_eSPI.h>

#include <algorithm>
#include <vector>

#include "Display.h"
#include "config.h"
#include "emulator.h"
#include "hd_image.h"
#include "lang.h"
#include "lcd.h"
#include "msx_keyboard.h"
#include "sd_card.h"
#include "storage.h"
#include "usb_keyboard.h"

namespace menu {

namespace {

// Colors (RGB565)
constexpr uint16_t COL_BG = 0x0010;      // dark blue (MSX screen)
constexpr uint16_t COL_TITLE = 0x2A7F;
constexpr uint16_t COL_TEXT = TFT_WHITE;
constexpr uint16_t COL_SEL = 0x05FF;
constexpr uint16_t COL_TEXT_SEL = TFT_BLACK;
constexpr uint16_t COL_HINT = 0xBDF7;
constexpr uint16_t COL_BUTTON = 0x18E3;

constexpr int TOP = 40;
constexpr int ITEM_H = 30;
constexpr int N_VISIBLE = 8;
constexpr int FOOTER_Y = TOP + ITEM_H * N_VISIBLE + 4;   // 284

enum Key { NONE, UP, DOWN, OK, BACK, PAGE_UP, PAGE_DOWN, TOUCH, NUMBER };
struct Input {
  Key t = NONE;
  int x = 0, y = 0;
  int num = 0;   // NUMBER: 1..8 = visible row
};

bool prevTouch = true;   // the touch that opened the menu counts only after release

Input readInput() {
  Input e;
  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {
    if (!ev.pressed) continue;
    switch (ev.keycode) {
      // Arrows, or W/S, K/J and Tab (compact keyboards like the Corne have the arrows on a layer)
      case 0x52: case 0x1A: case 0x0E: e.t = UP; return e;          // up, W, K
      case 0x51: case 0x16: case 0x0D: case 0x2B: e.t = DOWN; return e;  // down, S, J, Tab
      case 0x1E: case 0x1F: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
        e.t = NUMBER;                                                  // 1..8: picks the row
        e.num = ev.keycode - 0x1E + 1;
        return e;
      case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: case 0x60:
        e.t = NUMBER;                                                  // 1..8 of the numeric keypad
        e.num = ev.keycode - 0x59 + 1;
        return e;
      case 0x28: case 0x58: case 0x2C: e.t = OK; return e;           // Enter, keypad Enter, space
      case 0x29: case 0x45: case 0x2A: e.t = BACK; return e;       // Esc, F12, Backspace
      case 0x4B: case 0x50: e.t = PAGE_UP; return e;                // PgUp, left
      case 0x4E: case 0x4F: e.t = PAGE_DOWN; return e;               // PgDn, right
      default: break;
    }
  }
  int x, y;
  const bool t = lcdTouch(x, y);
  if (t && !prevTouch) {
    e.t = TOUCH;
    e.x = x;
    e.y = y;
  }
  prevTouch = t;
  return e;
}

Input waitInput() {
  for (;;) {
    const Input e = readInput();
    if (e.t != NONE) return e;
    delay(20);
  }
}

String clip(TFT_eSPI& tft, const String& s, int width, int font) {
  if (tft.textWidth(s, font) <= width) return s;
  String r = s;
  while (r.length() > 1 && tft.textWidth(r + "...", font) > width) r.remove(r.length() - 1);
  return r + "...";
}

void drawTitle(const char* title) {
  TFT_eSPI& tft = lcdTft();
  tft.fillRect(0, 0, LCD_WIDTH, TOP - 4, COL_TITLE);
  tft.setTextColor(COL_TEXT, COL_TITLE);
  tft.setTextDatum(ML_DATUM);
  tft.drawString(clip(tft, title, LCD_WIDTH - 20, 4), 10, (TOP - 4) / 2, 4);
}

void drawFooter(const char* left, const char* mid, const char* right) {
  TFT_eSPI& tft = lcdTft();
  tft.fillRect(0, FOOTER_Y, LCD_WIDTH, LCD_HEIGHT - FOOTER_Y, COL_BG);
  const char* labels[3] = {left, mid, right};
  for (int i = 0; i < 3; i++) {
    if (!labels[i]) continue;
    const int x = 4 + i * 159;
    tft.fillRoundRect(x, FOOTER_Y + 2, 152, LCD_HEIGHT - FOOTER_Y - 4, 6, COL_BUTTON);
    tft.setTextColor(COL_TEXT, COL_BUTTON);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(labels[i], x + 76, FOOTER_Y + (LCD_HEIGHT - FOOTER_Y) / 2, 2);
  }
}

void drawItem(const String& text, int row, bool selected) {
  TFT_eSPI& tft = lcdTft();
  const int y = TOP + row * ITEM_H;
  const uint16_t bg = selected ? COL_SEL : COL_BG;
  tft.fillRect(0, y, LCD_WIDTH, ITEM_H, bg);
  tft.setTextDatum(ML_DATUM);
  // Row number: pressing the number on the keyboard picks the item
  tft.setTextColor(selected ? COL_TEXT_SEL : COL_HINT, bg);
  tft.drawString(String(row + 1), 10, y + ITEM_H / 2, 2);
  tft.setTextColor(selected ? COL_TEXT_SEL : COL_TEXT, bg);
  tft.drawString(clip(tft, text, LCD_WIDTH - 50, 2), 34, y + ITEM_H / 2, 2);
}

// List with selection. Returns the chosen index or -1 (back).
int list(const char* title, const std::vector<String>& items, int sel) {
  TFT_eSPI& tft = lcdTft();
  const int n = items.size();
  if (sel < 0 || sel >= n) sel = 0;
  int first = -1;
  bool redraw = true;
  for (;;) {
    int newFirst = first;
    if (sel < newFirst || newFirst < 0) newFirst = sel;
    if (sel >= newFirst + N_VISIBLE) newFirst = sel - N_VISIBLE + 1;
    if (redraw || newFirst != first) {
      LcdLock lock;
      first = newFirst;
      tft.fillScreen(COL_BG);
      drawTitle(title);
      for (int i = 0; i < N_VISIBLE && first + i < n; i++) drawItem(items[first + i], i, first + i == sel);
      if (n > N_VISIBLE) {
        // scroll bar
        const int h = ITEM_H * N_VISIBLE;
        const int bh = h * N_VISIBLE / n;
        const int by = TOP + (h - bh) * first / (n - N_VISIBLE);
        tft.fillRect(LCD_WIDTH - 6, TOP, 6, h, COL_BUTTON);
        tft.fillRect(LCD_WIDTH - 6, by, 6, bh, COL_HINT);
      }
      drawFooter(n > N_VISIBLE ? TR("Page up", "Pag. acima") : nullptr, TR("Back", "Voltar"),
                 n > N_VISIBLE ? TR("Page down", "Pag. abaixo") : nullptr);
      redraw = false;
    }
    const Input e = waitInput();
    int next = sel;
    switch (e.t) {
      case UP: next = sel > 0 ? sel - 1 : n - 1; break;
      case DOWN: next = sel < n - 1 ? sel + 1 : 0; break;
      case PAGE_UP: next = sel - N_VISIBLE < 0 ? 0 : sel - N_VISIBLE; break;
      case PAGE_DOWN: next = sel + N_VISIBLE >= n ? n - 1 : sel + N_VISIBLE; break;
      case OK: return sel;
      case BACK: return -1;
      case NUMBER: {
        const int i = first + e.num - 1;
        if (i < n) {
          LcdLock lock;
          if (sel >= first && sel < first + N_VISIBLE) drawItem(items[sel], sel - first, false);
          drawItem(items[i], i - first, true);
          delay(120);
          return i;
        }
        break;
      }
      case TOUCH:
        if (e.y >= FOOTER_Y) {
          const int b = e.x / 160;
          if (b == 1) return -1;
          if (n > N_VISIBLE) {
            if (b == 0) next = sel - N_VISIBLE < 0 ? 0 : sel - N_VISIBLE;
            else next = sel + N_VISIBLE >= n ? n - 1 : sel + N_VISIBLE;
          }
        } else if (e.y >= TOP) {
          const int i = first + (e.y - TOP) / ITEM_H;
          if (i < n) {
            if (i != sel) {   // shows the selection before running it
              LcdLock lock;
              if (sel >= first && sel < first + N_VISIBLE) drawItem(items[sel], sel - first, false);
              drawItem(items[i], i - first, true);
            }
            delay(120);
            return i;
          }
        }
        break;
      default: break;
    }
    if (next != sel) {
      if (next >= first && next < first + N_VISIBLE) {
        LcdLock lock;
        drawItem(items[sel], sel - first, false);
        drawItem(items[next], next - first, true);
      }
      sel = next;
    }
  }
}

bool hasExtension(const String& name, const char* const* exts) {
  String n = name;
  n.toLowerCase();
  for (int i = 0; exts[i]; i++)
    if (n.endsWith(exts[i])) return true;
  return false;
}

// File browser. Returns the chosen path, or "" if the user went back.
String chooseFile(const char* title, const char* startDir, const char* const* exts) {
  if (!sdcard::mounted()) {
    message(TR("No SD card", "Sem cartao SD"), TR("Insert the SD card (folder /openmsx).", "Coloque o cartao SD (pasta /openmsx)."), true);
    return "";
  }
  String folder = startDir;
  {
    LcdLock lock;
    if (!sdcard::fs().exists(folder)) folder = "/";
  }
  for (;;) {
    std::vector<String> folders, files;
    {
      LcdLock lock;
      fs::File dir = sdcard::fs().open(folder, "r");
      if (dir && dir.isDirectory()) {
        bool isDir = false;
        for (int count = 0; count < 1000; count++) {
          String c = dir.getNextFileName(&isDir);
          if (!c.length()) break;
          const int b = c.lastIndexOf('/');
          String name = b >= 0 ? c.substring(b + 1) : c;
          if (!name.length() || name[0] == '.') continue;
          if (isDir) folders.push_back(name);
          else if (hasExtension(name, exts)) files.push_back(name);
        }
        dir.close();
      }
    }
    auto order = [](const String& a, const String& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; };
    std::sort(folders.begin(), folders.end(), order);
    std::sort(files.begin(), files.end(), order);
    std::vector<String> items;
    if (folder != "/") items.push_back(TR("[..] (folder up)", "[..] (pasta acima)"));
    for (auto& p : folders) items.push_back("[" + p + "]");
    for (auto& a : files) items.push_back(a);
    if (items.empty()) items.push_back(TR("(no files here)", "(nenhum arquivo aqui)"));

    const String t = String(title) + ": " + folder;
    const int i = list(t.c_str(), items, folder != "/" && items.size() > 1 ? 1 : 0);
    if (i < 0) return "";
    const String& it = items[i];
    if (it.startsWith("(")) continue;
    if (it.startsWith("[..]")) {
      const int b = folder.lastIndexOf('/');
      folder = b > 0 ? folder.substring(0, b) : "/";
      continue;
    }
    if (it.startsWith("[")) {
      folder = (folder == "/" ? "" : folder) + "/" + it.substring(1, it.length() - 1);
      continue;
    }
    return (folder == "/" ? "" : folder) + "/" + it;
  }
}

const char* const EXT_ROM[] = {".rom", ".mx1", ".mx2", ".bin", ".ri", nullptr};
const char* const EXT_DSK[] = {".dsk", ".di1", ".di2", nullptr};
const char* const EXT_HD[] = {".dsk", ".hdd", ".img", ".ide", ".vhd", nullptr};

void cartridgeMenu(int n) {
  std::vector<String> opts = {TR("Choose a ROM on the SD card", "Escolher ROM no cartao SD"), TR("Eject cartridge", "Ejetar cartucho")};
  const String t = String(TR("Cartridge ", "Cartucho ")) + (n + 1);
  const int r = list(t.c_str(), opts, 0);
  if (r == 0) {
    const String c = chooseFile(t.c_str(), DIR_ROMS, EXT_ROM);
    if (!c.length()) return;
    message(TR("Loading...", "Carregando..."), c.c_str(), false);
    String error;
    if (emulator::loadCartridge(n, c.c_str(), error)) emulator::reset();
    else message(TR("Error", "Erro"), error.c_str(), true);
  } else if (r == 1) {
    emulator::ejectCartridge(n);
    emulator::reset();
  }
}

void diskMenu(int d) {
  if (!emulator::hasDiskInterface()) {
    message(TR("No disk drive", "Sem drive de disco"),
            TR("This machine has no disk interface ROM in /openmsx/bios.",
               "Esta maquina nao tem a ROM da interface de disco em /openmsx/bios."),
            true);
    return;
  }
  std::vector<String> opts = {TR("Choose a .DSK image", "Escolher imagem .DSK"), TR("Eject disk", "Ejetar disco")};
  const String t = String(TR("Disk ", "Disco ")) + (char)('A' + d) + ":";
  const int r = list(t.c_str(), opts, 0);
  if (r == 0) {
    const String c = chooseFile(t.c_str(), storage::disksDir().c_str(), EXT_DSK);
    if (c.length() && !emulator::insertDisk(d, c.c_str()))
      message(TR("Error", "Erro"), TR("Could not open the disk.", "Nao foi possivel abrir o disco."), true);
  } else if (r == 1) {
    emulator::ejectDisk(d);
  }
}

// Creates a new hard disk image in /openmsx/hds: one FAT16 partition, already formatted and empty
// (hd_image), so Nextor mounts it at boot without FDISK.
String createHd(uint32_t mb) {
  String path;
  for (int n = 1; n < 100; n++) {
    char name[48];
    snprintf(name, sizeof(name), "%s/hd%02d_%umb.dsk", DIR_HDS, n, (unsigned)mb);
    LcdLock lock;
    if (!sdcard::fs().exists(name)) {
      path = name;
      break;
    }
  }
  if (!path.length()) return "";
  const size_t BLOCK = 16384;
  uint8_t* zeros = (uint8_t*)calloc(1, BLOCK);
  if (!zeros) return "";
  fs::File f;
  {
    LcdLock lock;
    f = sdcard::fs().open(path, "w");
  }
  bool ok = (bool)f;
  const uint32_t total = mb * 1024u * 1024u;
  const hd_image::Layout layout = hd_image::layout(total / 512);
  for (uint32_t done = 0; ok && done < total; done += BLOCK) {
    const uint32_t first = done / 512;
    if (first < layout.dataStart) {   // MBR, boot sector, FATs and root directory
      for (uint32_t i = 0; i < BLOCK / 512; i++) hd_image::sector(layout, first + i, zeros + i * 512);
    } else if (first < layout.dataStart + BLOCK / 512) {
      memset(zeros, 0, BLOCK);         // the rest of the image is zeros
    }
    if ((done & 0xFFFFF) == 0) {   // every 1 MB
      const String t = path + " - " + String(done >> 20) + TR(" of ", " de ") + String(mb) + " MB";
      message(TR("Creating hard disk...", "Criando HD..."), t.c_str(), false);
    }
    LcdLock lock;
    ok = f.write(zeros, BLOCK) == BLOCK;
  }
  {
    LcdLock lock;
    if (f) f.close();
    if (!ok) sdcard::fs().remove(path);
  }
  free(zeros);
  return ok ? path : String();
}

void hdMenu() {
  if (!emulator::hasIde()) {
    const String m = String(TR("This machine has no Sunrise IDE interface. Add to its file, in ",
                               "Esta maquina nao tem a interface IDE da Sunrise. Acrescente no arquivo dela, em ")) +
                     storage::machinesDir() + TR(", a line like:  ide = 3-3 sunrise/nextor.rom",
                                                 ", uma linha como:  ide = 3-3 sunrise/nextor.rom");
    message(TR("No IDE interface", "Sem interface IDE"), m.c_str(), true);
    return;
  }
  std::vector<String> opts = {TR("Choose a hard disk image", "Escolher imagem do HD"), TR("Disconnect the hard disk", "Desligar o HD"),
                            TR("Create a formatted 32 MB hard disk", "Criar HD formatado de 32 MB"),
                            TR("Create a formatted 128 MB hard disk", "Criar HD formatado de 128 MB")};
  const int r = list(TR("Hard disk (IDE)", "HD (IDE)"), opts, 0);
  String c;
  if (r == 0) {
    c = chooseFile(TR("Hard disk (IDE)", "HD (IDE)"), DIR_HDS, EXT_HD);
  } else if (r == 1) {
    emulator::ejectHd();
    emulator::reset();
    return;
  } else if (r == 2 || r == 3) {
    c = createHd(r == 2 ? 32 : 128);
    if (!c.length()) {
      message(TR("Error", "Erro"), TR("Could not create the image (card full?).", "Nao foi possivel criar a imagem (cartao cheio?)."), true);
      return;
    }
  }
  if (!c.length()) return;
  if (emulator::insertHd(c.c_str())) emulator::reset();   // the MSX restarts to find the hard disk
  else message(TR("Error", "Erro"), TR("Could not open the hard disk image.", "Nao foi possivel abrir a imagem do HD."), true);
}

void machineMenu() {
  emulator::reloadMachines();   // new or edited files in the machines folder
  std::vector<String> items;
  for (int i = 0; i < emulator::numMachines(); i++) {
    String s = emulator::machine(i).name;
    if (i == emulator::currentMachine()) s += TR("  (current)", "  (atual)");
    if (emulator::machine(i).error.length()) s += TR("  - ERROR in the file", "  - ERRO no arquivo");
    else if (!emulator::machineAvailable(i)) s += TR("  - files missing", "  - faltam arquivos");
    items.push_back(s);
  }
  const int current = emulator::currentMachine();
  const int r = list(TR("Machine", "Maquina"), items, current < 0 ? 0 : current);
  if (r < 0) return;
  if (emulator::machine(r).error.length()) {
    const String m = emulator::machine(r).file + " (" + storage::machinesDir() + "): " + emulator::machine(r).error;
    message(TR("Error in the machine file", "Erro no arquivo da maquina"), m.c_str(), true);
    return;
  }
  message(TR("Loading...", "Carregando..."), emulator::machine(r).name.c_str(), false);
  String error;
  if (!emulator::switchMachine(r, error)) message(TR("Error", "Erro"), error.c_str(), true);
}

}  // namespace

void message(const char* title, const char* text, bool wait) {
  TFT_eSPI& tft = lcdTft();
  {
    LcdLock lock;
    tft.fillScreen(COL_BG);
    drawTitle(title);
    // Wraps the text into lines
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setTextDatum(TL_DATUM);
    String rest = text;
    int y = TOP + 16;
    while (rest.length() && y < FOOTER_Y - 20) {
      int cut = rest.length();
      while (cut > 0 && tft.textWidth(rest.substring(0, cut), 2) > LCD_WIDTH - 24) {
        const int sp = rest.lastIndexOf(' ', cut - 1);
        cut = sp > 0 ? sp : cut - 1;
      }
      tft.drawString(rest.substring(0, cut), 12, y, 2);
      rest = rest.substring(cut);
      rest.trim();
      y += 22;
    }
    if (wait) drawFooter(nullptr, "OK", nullptr);
  }
  if (wait) {
    prevTouch = true;
    for (;;) {
      const Input e = waitInput();
      if (e.t == OK || e.t == BACK || e.t == TOUCH) break;
    }
  }
}

void open() {
  display::pause(true);
  prevTouch = true;
  {
    KeyEvent ev;
    while (UsbKeyboard::poll(ev)) {}
  }
  int sel = 1;   // starts at "Cartridge 1" (an immediate Enter does not close the menu)
  for (bool quit = false; !quit;) {
    const String empty = TR("(empty)", "(vazio)");
    std::vector<String> items;
    items.push_back(TR("Back to the MSX", "Voltar ao MSX"));
    String c1 = emulator::cartridgeName(0), c2 = emulator::cartridgeName(1);
    items.push_back(TR("Cartridge 1: ", "Cartucho 1: ") + (c1.length() ? c1 : empty));
    items.push_back(TR("Cartridge 2: ", "Cartucho 2: ") + (c2.length() ? c2 : empty));
    String da = emulator::diskName(0), db = emulator::diskName(1);
    items.push_back(TR("Disk A: ", "Disco A: ") + (da.length() ? da : empty));
    items.push_back(TR("Disk B: ", "Disco B: ") + (db.length() ? db : empty));
    String hd = emulator::hdName();
    items.push_back(TR("Hard disk (IDE): ", "HD (IDE): ") +
                    (!emulator::hasIde() ? String(TR("(no interface)", "(sem interface)"))
                     : hd.length()       ? hd
                                         : String(TR("(off)", "(desligado)"))));
    items.push_back(TR("Machine: ", "Maquina: ") + (emulator::currentMachine() >= 0
                                                       ? emulator::machine(emulator::currentMachine()).name
                                                       : String(TR("(file removed)", "(arquivo removido)"))));
    items.push_back(TR("Screen: ", "Tela: ") + String(display::scale() == display::Scale::SCALED
                                                         ? TR("scaled 1.5x (480x320)", "ampliada 1,5x (480x320)")
                                                         : TR("sharp 1:1", "nitida 1:1")));
    items.push_back(TR("Arrows as joystick: ", "Setas como joystick: ") +
                    String(msx_keyboard::joystick() ? TR("yes", "sim") : TR("no", "nao")));
    items.push_back(TR("Restart the MSX (reset)", "Reiniciar o MSX (reset)"));
    items.push_back(TR("Calibrate the touch screen", "Calibrar o touch"));
    items.push_back(TR("Language: English", "Idioma: Portugues"));

    const int r = list(TR("MSX Emulator - ESP32-S3", "Emulador MSX - ESP32-S3"), items, sel);
    if (r >= 0) sel = r;
    switch (r) {
      case -1: case 0: quit = true; break;
      case 1: cartridgeMenu(0); break;
      case 2: cartridgeMenu(1); break;
      case 3: diskMenu(0); break;
      case 4: diskMenu(1); break;
      case 5: hdMenu(); break;
      case 6: machineMenu(); break;
      case 7:
        display::setScale(display::scale() == display::Scale::SCALED ? display::Scale::SHARP : display::Scale::SCALED);
        emulator::saveSettings();
        quit = true;   // back to the MSX so the new scale shows at once (nothing changes in the menu)
        break;
      case 8:
        msx_keyboard::setJoystick(!msx_keyboard::joystick());
        emulator::saveSettings();
        break;
      case 9: emulator::reset(); quit = true; break;
      case 10: lcdCalibrateTouch(); break;
      case 11:
        lang::set(lang::get() == lang::Language::EN ? lang::Language::PT : lang::Language::EN);
        emulator::saveSettings();
        break;
      default: break;
    }
  }
  {
    LcdLock lock;
    lcdTft().fillScreen(TFT_BLACK);
  }
  // Waits for the screen to be released, so the touch does not reopen the menu
  int x, y;
  while (lcdTouch(x, y)) delay(20);
  display::pause(false);
}

}  // namespace menu
