// The web console: page, API and over-the-air updates, over HTTPS. Plain HTTP
// only redirects there.
#pragma once

#include "nextion.h"
#include "txsim.h"
#include "view.h"

// False if the HTTPS server did not start. Requests are served by its own task.
bool startWeb(Nextion &display, View &view, txsim::Machine &transaction);
