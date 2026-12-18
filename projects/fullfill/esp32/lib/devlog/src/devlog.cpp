#include "devlog.h"

#include <string.h>

namespace devlog {

namespace {
// Copies as much as fits without splitting a UTF-8 character.
void copyText(char *to, size_t size, const char *from) {
  size_t n = strlen(from);
  if (n >= size) {
    n = size - 1;
    while (n > 0 && (static_cast<unsigned char>(from[n]) & 0xC0) == 0x80) n--;
  }
  memcpy(to, from, n);
  to[n] = '\0';
}
}  // namespace

const char *levelName(Level level) {
  switch (level) {
    case Level::Warn: return "WARN";
    case Level::Error: return "ERROR";
    default: return "INFO";
  }
}

void Ring::add(uint32_t ms, Level level, const char *source, const char *message) {
  Entry &e = entries_[end_ % CAPACITY];
  e.seq = end_++;
  e.ms = ms;
  e.level = level;
  copyText(e.source, sizeof(e.source), source);
  copyText(e.message, sizeof(e.message), message);
}

uint32_t Ring::first() const { return end_ > CAPACITY ? end_ - CAPACITY : 1; }

bool Ring::next(uint32_t from, Entry &out) const {
  if (from < first()) from = first();
  if (from >= end_) return false;
  out = entries_[from % CAPACITY];
  return true;
}

std::string jsonString(const char *value) {
  std::string out = "\"";
  for (; *value; value++) {
    const unsigned char c = static_cast<unsigned char>(*value);
    if (c == '"' || c == '\\') out += '\\';
    if (c >= 0x20) out += static_cast<char>(c);
  }
  return out + "\"";
}

size_t jsonQuote(const char *value, char *out, size_t size) {
  size_t n = 0;
  out[n++] = '"';
  for (; *value; value++) {
    const unsigned char c = static_cast<unsigned char>(*value);
    const bool escape = c == '"' || c == '\\';
    if (c < 0x20) continue;
    if (n + (escape ? 2 : 1) + 2 > size) break;   // room for the closing quote and the terminator
    if (escape) out[n++] = '\\';
    out[n++] = static_cast<char>(c);
  }
  out[n++] = '"';
  out[n] = 0;
  return n;
}

}  // namespace devlog
