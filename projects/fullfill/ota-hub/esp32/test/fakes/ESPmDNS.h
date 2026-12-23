#pragma once
#include <string>

struct MdnsClass {
  std::string name, service;
  int port = 0;
  bool begin(const char *host) { name = host; return true; }
  void addService(const char *type, const char *, int number) { service = type; port = number; }
};
inline MdnsClass MDNS;
