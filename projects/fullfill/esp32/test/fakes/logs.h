#pragma once
#include <string>

#include "logger.h"

// Every log line numbered `from` or later, one per line: "LEVEL SOURCE message".
inline std::string logsSince(uint32_t from) {
  std::string all;
  devlog::Entry e;
  while (logger::next(from, e)) {
    all += std::string(devlog::levelName(e.level)) + " " + e.source + " " + e.message + "\n";
    from = e.seq + 1;
  }
  return all;
}

inline size_t count(const std::string &text, const std::string &part) {
  size_t n = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) n++;
  return n;
}

#define TEST_CONTAINS(part, text) TEST_ASSERT_TRUE_MESSAGE(std::string(text).find(part) != std::string::npos, std::string(part).c_str())
#define TEST_LACKS(part, text) TEST_ASSERT_TRUE_MESSAGE(std::string(text).find(part) == std::string::npos, std::string(part).c_str())
