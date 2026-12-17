// Settings shared by the firmware modules.
#pragma once
#include <WiFi.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.example.h to include/secrets.h and set ADMIN_PASSWORD"
#endif

static_assert(sizeof(ADMIN_PASSWORD) > 8, "ADMIN_PASSWORD needs at least 8 characters");

inline bool online() { return WiFi.status() == WL_CONNECTED; }
