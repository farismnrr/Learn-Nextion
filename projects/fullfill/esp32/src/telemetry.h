// Real figures about the board, for the console's "Informasi perangkat".
#pragma once
#include <Arduino.h>

void beginTelemetry();      // measures what never changes; call once at boot
// The "device" object of /status, into `out` (never past `size`); false if it did not fit. No heap.
bool deviceJson(char *out, size_t size);
const char *resetReason();  // why the board last started
size_t otaCapacity();       // size of the partition a new firmware goes into
