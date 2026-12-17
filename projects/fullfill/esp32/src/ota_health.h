// A new firmware is on probation: if it restarts before it is confirmed, the
// bootloader goes back to the one before.
#pragma once

void confirmFirmware();  // keep the running firmware; does nothing if already kept
