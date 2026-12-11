#include "lang.h"

#include <strings.h>

namespace lang {

namespace {
volatile Language current = Language::EN;
}  // namespace

void set(Language l) { current = l; }
Language get() { return current; }
const char* code() { return current == Language::PT ? "pt" : "en"; }
Language fromCode(const char* c) { return c && !strcasecmp(c, "pt") ? Language::PT : Language::EN; }

}  // namespace lang
