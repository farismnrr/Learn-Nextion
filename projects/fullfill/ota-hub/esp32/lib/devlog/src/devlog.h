// The device log: a fixed ring of recent lines, numbered so a reader can ask for
// what is new. Plain C++, so it is tested on the computer (pio test -e native).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace devlog {

enum class Level : uint8_t { Info, Warn, Error };

const char *levelName(Level level);  // "INFO", "WARN", "ERROR"

struct Entry {
  uint32_t seq;  // counts up from 1
  uint32_t ms;   // uptime when it happened
  Level level;
  char source[8];
  char message[96];  // longer messages are cut, between characters
};

class Ring {
public:
  static constexpr size_t CAPACITY = 128;

  void add(uint32_t ms, Level level, const char *source, const char *message);
  // Copies the oldest line numbered `from` or later; false when there is none.
  bool next(uint32_t from, Entry &out) const;
  uint32_t first() const;            // oldest number still kept
  uint32_t end() const { return end_; }  // number the next line will get

private:
  Entry entries_[CAPACITY];
  uint32_t end_ = 1;
};

// `value` as a JSON string, quotes included. Control characters are dropped.
std::string jsonString(const char *value);

// The same, into `out` (`size` bytes, at least 3): never writes past it. A value that does not
// fit is cut (an escape is never split), and the string is still closed. Returns the length written.
size_t jsonQuote(const char *value, char *out, size_t size);

}  // namespace devlog
