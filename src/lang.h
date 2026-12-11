#pragma once
/*
  lang.h - Language of the user interface (menu, messages and the LCD screens).
  English or Portuguese, chosen in the menu and saved in /openmsx/emulator.cfg.
  The Serial debug log is always in English.

  Use TR("English text", "Texto em portugues") wherever a text is shown to the user.
  The LCD font has no accents, so the Portuguese texts are written without them.
*/
#include <stdint.h>

namespace lang {

enum class Language : uint8_t { EN, PT };

void set(Language l);
Language get();
const char* code();                 // "en" or "pt" (the value saved in emulator.cfg)
Language fromCode(const char* c);   // "pt" -> PT, anything else -> EN

inline const char* tr(const char* en, const char* pt) { return get() == Language::PT ? pt : en; }

}  // namespace lang

#define TR(en, pt) lang::tr((en), (pt))
