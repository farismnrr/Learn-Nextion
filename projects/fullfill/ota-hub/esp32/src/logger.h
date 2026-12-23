// The firmware's log: printed on Serial and kept in RAM for the web console.
// Safe to call from any task. Never pass passwords or request headers to it.
#pragma once
#include <stdint.h>

#include "devlog.h"

namespace logger {

void info(const char *source, const char *format, ...) __attribute__((format(printf, 2, 3)));
void warn(const char *source, const char *format, ...) __attribute__((format(printf, 2, 3)));
void error(const char *source, const char *format, ...) __attribute__((format(printf, 2, 3)));

bool next(uint32_t from, devlog::Entry &out);
uint32_t first();
uint32_t end();
uint32_t bootId();  // random per boot, so a reader notices that the numbering restarted

}  // namespace logger
