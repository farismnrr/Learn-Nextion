// Real figures about the board, for the console's "Informasi perangkat".
#pragma once
#include <Arduino.h>

void beginTelemetry();      // measures what never changes; call once at boot
String deviceJson();        // the "device" object of /status
const char *resetReason();  // why the board last started
size_t otaCapacity();       // size of the partition a new firmware goes into
