#pragma once
#include <mutex>

// The display and the demo screens are used by the main loop and by the web
// server's task. Whoever touches them holds this.
inline std::mutex deviceLock;
