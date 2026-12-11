// machines.cpp - see machines.h
#include "machines.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include "config.h"
#include "debug.h"
#include "lang.h"
#include "lcd.h"
#include "sd_card.h"
#include "storage.h"

namespace machines {

namespace {

// ---------------------------------------------------------------- default machines
// Written to the machines folder if missing (the user can edit, delete or add others).
const DefaultFile DEFAULTS[] = {
    {"01_msx2p_cbios.txt",
     "# MSX2+ with C-BIOS (free, already on the card). No BASIC: runs cartridges and disks.\n"
     "name       = MSX2+ (C-BIOS)\n"
     "model      = MSX2+\n"
     "rom        = 0   0000 cbios/cbios_main_msx2+.rom\n"
     "rom        = 0   8000 cbios/cbios_logo_msx2+.rom  optional\n"
     "rom        = 3-0 0000 cbios/cbios_sub.rom\n"
     "disk       = 3-1 cbios/cbios_disk.rom national\n"
     "ram        = 3-2 256\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
    {"02_msx2_cbios.txt",
     "# MSX2 with C-BIOS (free, already on the card). No BASIC: runs cartridges and disks.\n"
     "name       = MSX2 (C-BIOS)\n"
     "model      = MSX2\n"
     "rom        = 0   0000 cbios/cbios_main_msx2.rom\n"
     "rom        = 0   8000 cbios/cbios_logo_msx2.rom  optional\n"
     "rom        = 3-0 0000 cbios/cbios_sub.rom\n"
     "disk       = 3-1 cbios/cbios_disk.rom national\n"
     "ram        = 3-2 256\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
    {"03_msx1_cbios.txt",
     "# MSX1 with C-BIOS (free, already on the card). No BASIC: runs cartridges and disks.\n"
     "name       = MSX1 (C-BIOS)\n"
     "model      = MSX1\n"
     "rom        = 0   0000 cbios/cbios_main_msx1.rom\n"
     "rom        = 0   8000 cbios/cbios_logo_msx1.rom  optional\n"
     "disk       = 3-1 cbios/cbios_disk.rom national\n"
     "ram        = 3-2 64\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
    {"11_msx2p_original.txt",
     "# Generic MSX2+ with the original BIOS: copy msx2p.rom (32 KB), msx2pext.rom (16 KB) and,\n"
     "# for floppy disks, disk.rom (16 KB, Philips/WD2793 style interface) to /openmsx/bios.\n"
     "name       = MSX2+ (original BIOS)\n"
     "model      = MSX2+\n"
     "rom        = 0   0000 msx2p.rom\n"
     "rom        = 3-0 0000 msx2pext.rom\n"
     "disk       = 3-1 disk.rom philips  optional\n"
     "ram        = 3-2 256\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
    {"12_msx2_original.txt",
     "# Generic MSX2 with the original BIOS: copy msx2.rom (32 KB), msx2ext.rom (16 KB) and,\n"
     "# for floppy disks, disk.rom (16 KB, Philips/WD2793 style interface) to /openmsx/bios.\n"
     "name       = MSX2 (original BIOS)\n"
     "model      = MSX2\n"
     "rom        = 0   0000 msx2.rom\n"
     "rom        = 3-0 0000 msx2ext.rom\n"
     "disk       = 3-1 disk.rom philips  optional\n"
     "ram        = 3-2 256\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
    {"13_msx1_original.txt",
     "# Generic MSX1 with the original BIOS: copy msx.rom (32 KB) and, for floppy disks, disk.rom\n"
     "# (16 KB, Philips/WD2793 style interface) to /openmsx/bios.\n"
     "name       = MSX1 (original BIOS)\n"
     "model      = MSX1\n"
     "rom        = 0   0000 msx.rom\n"
     "disk       = 3-1 disk.rom philips  optional\n"
     "ram        = 3-2 64\n"
     "cartridge1 = 1\n"
     "cartridge2 = 2\n"},
};
constexpr int NUM_DEFAULTS = sizeof(DEFAULTS) / sizeof(DEFAULTS[0]);

std::vector<Def> list_;

// ---------------------------------------------------------------- reading the text
void trim(char*& start, char*& end) {   // [start, end)
  while (start < end && isspace((unsigned char)*start)) start++;
  while (end > start && isspace((unsigned char)end[-1])) end--;
}

// Reads the next field separated by spaces; returns false at the end
bool field(char*& p, char* end, String& out) {
  while (p < end && isspace((unsigned char)*p)) p++;
  if (p >= end) return false;
  char* i = p;
  while (p < end && !isspace((unsigned char)*p)) p++;
  out = String(std::string(i, p).c_str());
  return true;
}

bool readSlot(const String& s, Def& d, uint8_t& ps, uint8_t& ss) {
  const char* c = s.c_str();
  if (c[0] < '0' || c[0] > '3') return false;
  ps = c[0] - '0';
  ss = 0;
  if (c[1] == 0) return true;
  if (c[1] != '-' || c[2] < '0' || c[2] > '3' || c[3] != 0) return false;
  ss = c[2] - '0';
  d.expanded[ps] = true;
  return true;
}

String romPath(const String& name) {
  if (name.c_str()[0] == '/') return name;
  return String(DIR_BIOS) + "/" + name;
}

// Removes a word (e.g. "optional") from the end of the rest of the line
bool takeLastWord(char* start, char*& end, const char* word) {
  trim(start, end);
  const size_t n = strlen(word);
  if ((size_t)(end - start) > n && strncasecmp(end - n, word, n) == 0 && isspace((unsigned char)end[-(long)n - 1])) {
    end -= n;
    trim(start, end);
    return true;
  }
  return false;
}

bool takeOptional(char* start, char*& end) {
  return takeLastWord(start, end, "optional") || takeLastWord(start, end, "opcional");
}

bool lineError(Def& d, int line, const char* msg) {
  d.error = String(TR("line ", "linha ")) + String(line) + ": " + msg;
  return false;
}

}  // namespace

bool parse(const String& text, Def& d) {
  d.parts.clear();
  d.error = "";
  std::string buf(text.c_str());
  int lineNo = 0;
  size_t pos = 0;
  bool hasModel = false;
  while (pos <= buf.size()) {
    size_t nl = buf.find('\n', pos);
    if (nl == std::string::npos) nl = buf.size();
    std::string line = buf.substr(pos, nl - pos);
    pos = nl + 1;
    lineNo++;
    const size_t h = line.find('#');
    if (h != std::string::npos) line.resize(h);
    char* start = &line[0];
    char* end = start + line.size();
    trim(start, end);
    if (start == end) continue;
    char* eq = (char*)memchr(start, '=', end - start);
    if (!eq) return lineError(d, lineNo, TR("missing '='", "falta o '='"));
    char *ks = start, *ke = eq, *vs = eq + 1, *ve = end;
    trim(ks, ke);
    trim(vs, ve);
    const std::string key(ks, ke);
    auto is = [&](const char* k) { return strcasecmp(key.c_str(), k) == 0; };

    if (is("name") || is("nome")) {
      d.name = String(std::string(vs, ve).c_str());
    } else if (is("model") || is("modelo")) {
      const std::string v(vs, ve);
      if (!strcasecmp(v.c_str(), "MSX1") || !strcasecmp(v.c_str(), "MSX")) d.model = msx::Model::MSX1;
      else if (!strcasecmp(v.c_str(), "MSX2")) d.model = msx::Model::MSX2;
      else if (!strcasecmp(v.c_str(), "MSX2+") || !strcasecmp(v.c_str(), "MSX2P")) d.model = msx::Model::MSX2P;
      else return lineError(d, lineNo, TR("model must be MSX1, MSX2 or MSX2+", "modelo deve ser MSX1, MSX2 ou MSX2+"));
      hasModel = true;
    } else if (is("rom") || is("disk") || is("disco") || is("ram") || is("ide")) {
      PartDef p;
      char* q = vs;
      String slot;
      if (!field(q, ve, slot) || !readSlot(slot, d, p.ps, p.ss))
        return lineError(d, lineNo, TR("invalid slot (use 0..3 or p-s, e.g. 3-2)", "slot invalido (use 0..3 ou p-s, ex.: 3-2)"));
      if (is("ram")) {
        String kb;
        p.type = msx::PartType::RAM;
        p.ramKb = field(q, ve, kb) ? (uint32_t)atoi(kb.c_str()) : 64;
        if (p.ramKb < 16 || p.ramKb > 4096)
          return lineError(d, lineNo, TR("RAM must be 16 to 4096 KB", "RAM deve ter de 16 a 4096 KB"));
      } else {
        if (is("rom")) {
          String addr;
          p.type = msx::PartType::ROM;
          if (!field(q, ve, addr))
            return lineError(d, lineNo, TR("missing the address (0000, 4000, 8000 or C000)",
                                           "falta o endereco (0000, 4000, 8000 ou C000)"));
          char* e = nullptr;
          const long b = strtol(addr.c_str(), &e, 16);
          if (*e || b < 0 || b > 0xE000 || (b & 0x1FFF))
            return lineError(d, lineNo, TR("invalid address (0000, 4000, 8000 or C000)",
                                           "endereco invalido (0000, 4000, 8000 ou C000)"));
          p.base = (uint16_t)b;
        } else if (is("ide")) {
          p.type = msx::PartType::IDE;
        } else {
          p.type = msx::PartType::DISK;
        }
        char* re = ve;
        p.optional = takeOptional(q, re);
        if (p.type == msx::PartType::DISK) {
          if (takeLastWord(q, re, "national")) p.fdc = msx::FdcStyle::NATIONAL;
          else if (takeLastWord(q, re, "philips")) p.fdc = msx::FdcStyle::PHILIPS;
          else if (takeLastWord(q, re, "tc8566af")) p.fdc = msx::FdcStyle::TC8566AF;
          else if (takeLastWord(q, re, "microsol")) p.fdc = msx::FdcStyle::MICROSOL;
          if (!p.optional) p.optional = takeOptional(q, re);
        }
        trim(q, re);
        if (q == re) return lineError(d, lineNo, TR("missing the ROM file", "falta o arquivo da ROM"));
        p.file = romPath(String(std::string(q, re).c_str()));
      }
      if (d.parts.size() >= (size_t)msx::MachineConfig::MAX_PARTS)
        return lineError(d, lineNo, TR("too many parts", "pecas demais"));
      d.parts.push_back(p);
    } else if (is("cartridge1") || is("cartridge2") || is("cartucho1") || is("cartucho2")) {
      const int n = key.back() == '1' ? 0 : 1;
      uint8_t ps, ss;
      const String v(std::string(vs, ve).c_str());
      if (!strcasecmp(v.c_str(), "none") || !strcasecmp(v.c_str(), "nenhum")) {   // no such cartridge
        d.cartSlot[n][0] = 0xFF;
        d.cartSlot[n][1] = 0;
        continue;
      }
      if (!readSlot(v, d, ps, ss))
        return lineError(d, lineNo, TR("invalid cartridge slot (0..3, p-s or none)",
                                       "slot do cartucho invalido (0..3, p-s ou nenhum)"));
      d.cartSlot[n][0] = ps;
      d.cartSlot[n][1] = ss;
    } else {
      return lineError(d, lineNo, (std::string(TR("unknown key: ", "chave desconhecida: ")) + key).c_str());
    }
  }
  if (!hasModel) return lineError(d, lineNo, TR("missing 'model ='", "falta 'model ='"));
  bool hasRam = false, hasRom = false;
  for (const auto& p : d.parts) {
    hasRam |= p.type == msx::PartType::RAM;
    hasRom |= p.type == msx::PartType::ROM && !p.optional;
  }
  if (!hasRom) return lineError(d, lineNo, TR("missing a required 'rom =' (the BIOS)", "falta uma 'rom =' obrigatoria (a BIOS)"));
  if (!hasRam) return lineError(d, lineNo, TR("missing 'ram ='", "falta 'ram ='"));
  // Parts in the same slot as a part of another type do not work
  for (size_t i = 0; i < d.parts.size(); i++)
    for (size_t j = i + 1; j < d.parts.size(); j++) {
      const auto &a = d.parts[i], &b = d.parts[j];
      if (a.ps == b.ps && a.ss == b.ss && (a.type != b.type || a.type != msx::PartType::ROM))
        return lineError(d, lineNo, TR("two different parts in the same slot", "duas pecas diferentes no mesmo slot"));
    }
  // A cartridge in the slot of a part would take its place
  for (int n = 0; n < 2; n++) {
    if (d.cartSlot[n][0] == 0xFF) continue;
    for (const auto& p : d.parts)
      if (p.ps == d.cartSlot[n][0] && (!d.expanded[p.ps] || p.ss == d.cartSlot[n][1]))
        return lineError(d, lineNo,
                         n == 0 ? TR("cartridge1 in the slot of a part (use another slot or 'cartridge1 = none')",
                                     "cartucho1 no slot de uma peca (use outro slot ou 'cartridge1 = none')")
                                : TR("cartridge2 in the slot of a part (use another slot or 'cartridge2 = none')",
                                     "cartucho2 no slot de uma peca (use outro slot ou 'cartridge2 = none')"));
  }
  if (!d.name.length()) d.name = d.file.length() ? d.file : String(TR("No name", "Sem nome"));
  return true;
}

void load() {
  list_.clear();
  if (sdcard::mounted()) {
    const String dir = storage::machinesDir();
    std::vector<String> names;
    {
      LcdLock lock;
      fs::File f = sdcard::fs().open(dir, "r");
      if (f && f.isDirectory()) {
        bool isDir = false;
        for (int count = 0; count < 200; count++) {
          String c = f.getNextFileName(&isDir);
          if (!c.length()) break;
          const int b = c.lastIndexOf('/');
          String name = b >= 0 ? c.substring(b + 1) : c;
          const size_t n = name.length();
          if (isDir || !n || name.c_str()[0] == '.' || n < 5 || strcasecmp(name.c_str() + n - 4, ".txt")) continue;
          names.push_back(name);
        }
        f.close();
      }
    }
    std::sort(names.begin(), names.end(),
              [](const String& a, const String& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
    for (const auto& name : names) {
      String text;
      {
        LcdLock lock;
        fs::File f = sdcard::fs().open(dir + "/" + name, "r");
        if (!f) continue;
        if (f.size() > 8192) {
          f.close();
          continue;
        }
        text = f.readString();
        f.close();
      }
      Def d;
      d.file = name;
      if (!parse(text, d)) DBG(DBG_SYS, "Machine %s: %s", name.c_str(), d.error.c_str());
      if (!d.name.length()) d.name = name;
      list_.push_back(d);
    }
    if (!list_.empty()) DBG(DBG_SYS, "Machines: %d in %s", (int)list_.size(), dir.c_str());
  }
  if (list_.empty()) {
    // No card or no files: the default machines built into the firmware
    for (const auto& p : DEFAULTS) {
      Def d;
      d.file = p.name;
      parse(p.text, d);
      list_.push_back(d);
    }
    DBG(DBG_SYS, "Machines: %d built-in defaults", (int)list_.size());
  }
}

int count() { return (int)list_.size(); }
const Def& get(int i) { return list_[i]; }

int find(const String& file) {
  for (size_t i = 0; i < list_.size(); i++)
    if (strcasecmp(list_[i].file.c_str(), file.c_str()) == 0) return (int)i;
  return -1;
}

int numDefaults() { return NUM_DEFAULTS; }
const DefaultFile& defaultFile(int i) { return DEFAULTS[i]; }

}  // namespace machines
