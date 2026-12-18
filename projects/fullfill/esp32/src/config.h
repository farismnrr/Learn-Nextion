// Settings shared by the firmware modules.
#pragma once
#include <WiFi.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.example.h to include/secrets.h and set ADMIN_PASSWORD"
#endif

// The payment server (the Go backend of this repository). Without them, or with an empty
// BACKEND_URL, the transaction stays a simulation that pays itself.
#ifndef BACKEND_URL
#define BACKEND_URL ""
#endif
#ifndef QR_AS_URL
#define QR_AS_URL 0  // 1: sandbox testing, the QR holds the address of Midtrans' picture (no wallet can pay it)
#endif
#ifndef DEVICE_KEY
#define DEVICE_KEY ""
#endif

static_assert(sizeof(ADMIN_PASSWORD) > 8, "ADMIN_PASSWORD needs at least 8 characters");

inline bool online() { return WiFi.status() == WL_CONNECTED; }
