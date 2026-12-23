// The small parts of the console's HTTP handling, plain C++ so they are tested on
// the computer (pio test -e native).
#pragma once
#include <string>

namespace httputil {

// Whether an Authorization header carries this user and password (HTTP Basic).
bool basicAuthMatches(const char *header, const char *user, const char *password);

// Where a plain-HTTP request is sent: the same host and path over HTTPS. A Host
// header that is missing or odd is replaced by `fallback`.
std::string httpsLocation(const char *host, const char *fallback, const char *uri);

}  // namespace httputil
