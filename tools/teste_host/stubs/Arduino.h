#pragma once
// Arduino mínimo para testar o núcleo do emulador no PC
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <string>
#include <algorithm>
class String {
 public:
  std::string s;
  String() {}
  String(const char* c) : s(c ? c : "") {}
  String(const std::string& x) : s(x) {}
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
  void toUpperCase() { for (auto& ch : s) ch = toupper(ch); }
  int indexOf(const char* t) const { auto p = s.find(t); return p == std::string::npos ? -1 : (int)p; }
  String operator+(const String& o) const { return String(s + o.s); }
  String(int v) : s(std::to_string(v)) {}
  bool operator==(const char* o) const { return s == o; }
  bool operator==(const String& o) const { return s == o.s; }
  bool operator!=(const String& o) const { return s != o.s; }
  String& operator+=(char ch) { s += ch; return *this; }
  String& operator+=(const String& o) { s += o.s; return *this; }
  char operator[](size_t i) const { return s[i]; }
  void trim() { size_t a = s.find_first_not_of(" \t\r\n"); if (a == std::string::npos) { s.clear(); return; } s = s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1); }
  int indexOf(char ch) const { auto p = s.find(ch); return p == std::string::npos ? -1 : (int)p; }
  String substring(size_t a) const { return String(s.substr(a)); }
  String substring(size_t a, size_t b) const { return String(s.substr(a, b - a)); }
  long toInt() const { return atol(s.c_str()); }
};
inline unsigned long millis() { return 0; }
inline String operator+(const char* a, const String& b) { return String(std::string(a) + b.s); }
typedef bool boolean;
#include "freertos_host.h"
