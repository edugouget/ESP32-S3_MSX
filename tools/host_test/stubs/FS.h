#pragma once
// Minimal fs::FS over a PC folder (simulates the SD card in the tests)
#include "Arduino.h"
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
extern std::string g_sdRoot;   // folder that plays the card ("" = real paths)
namespace fs {
class File {
 public:
  FILE* f = nullptr;
  DIR* d = nullptr;
  std::string path;
  explicit operator bool() const { return f != nullptr || d != nullptr; }
  String getNextFileName(bool* isDir) {
    if (!d) return String();
    for (struct dirent* e; (e = readdir(d));) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      struct stat st; std::string c = path + "/" + e->d_name;
      *isDir = stat(c.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
      return String(e->d_name);
    }
    return String();
  }
  size_t size() { long p = ftell(f); fseek(f, 0, SEEK_END); long t = ftell(f); fseek(f, p, SEEK_SET); return t; }
  size_t position() { return ftell(f); }
  int available() { return (int)(size() - position()); }
  int read() { return fgetc(f); }
  bool seek(long o) { return fseek(f, o, SEEK_SET) == 0; }
  size_t read(uint8_t* b, size_t n) { return fread(b, 1, n, f); }
  size_t write(const uint8_t* b, size_t n) { return fwrite(b, 1, n, f); }
  String readString() { std::string s; int c; while ((c = fgetc(f)) != EOF) s += (char)c; return String(s); }
  void flush() { fflush(f); }
  void close() { if (f) fclose(f); f = nullptr; if (d) closedir(d); d = nullptr; }
  bool isDirectory() { return d != nullptr; }
};
class FS {
  static std::string c(const String& p) { return g_sdRoot + p.s; }
 public:
  File open(const String& p, const char* m) {
    File r; struct stat st;
    if (stat(c(p).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) { r.d = opendir(c(p).c_str()); r.path = c(p); return r; }
    r.f = fopen(c(p).c_str(), !strcmp(m, "r+") ? "rb+" : !strcmp(m, "w") ? "wb" : "rb"); return r;
  }
  bool exists(const String& p) { struct stat st; return stat(c(p).c_str(), &st) == 0; }
  bool mkdir(const String& p) { return ::mkdir(c(p).c_str(), 0755) == 0; }
  bool remove(const String& p) { return ::unlink(c(p).c_str()) == 0; }
  bool rename(const String& a, const String& b) { return ::rename(c(a).c_str(), c(b).c_str()) == 0; }
};
}
