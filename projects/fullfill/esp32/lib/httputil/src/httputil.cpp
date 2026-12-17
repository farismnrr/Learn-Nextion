#include "httputil.h"

#include <ctype.h>
#include <string.h>

namespace httputil {

namespace {
std::string base64(const std::string &in) {
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < in.size(); i += 3) {
    unsigned long bits = static_cast<unsigned char>(in[i]) << 16;
    if (i + 1 < in.size()) bits |= static_cast<unsigned char>(in[i + 1]) << 8;
    if (i + 2 < in.size()) bits |= static_cast<unsigned char>(in[i + 2]);
    out += table[bits >> 18 & 63];
    out += table[bits >> 12 & 63];
    out += i + 1 < in.size() ? table[bits >> 6 & 63] : '=';
    out += i + 2 < in.size() ? table[bits & 63] : '=';
  }
  return out;
}
}  // namespace

bool basicAuthMatches(const char *header, const char *user, const char *password) {
  const std::string expected = "Basic " + base64(std::string(user) + ":" + password);
  const size_t length = strlen(header);
  // Looks at every character, so the time taken says nothing about where it differs.
  unsigned difference = length == expected.size() ? 0 : 1;
  for (size_t i = 0; i < expected.size(); i++) {
    difference |= static_cast<unsigned char>(expected[i]) ^ static_cast<unsigned char>(i < length ? header[i] : 0);
  }
  return difference == 0;
}

std::string httpsLocation(const char *host, const char *fallback, const char *uri) {
  std::string name;
  for (const char *c = host; *c && *c != ':'; c++) {
    if (!isalnum(static_cast<unsigned char>(*c)) && *c != '.' && *c != '-') {
      name.clear();
      break;
    }
    name += *c;
  }
  if (name.empty()) name = fallback;
  return "https://" + name + (uri[0] == '/' ? uri : "/");
}

}  // namespace httputil
