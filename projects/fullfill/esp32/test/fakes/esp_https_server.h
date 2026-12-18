// Stand-in for ESP-IDF's HTTP and HTTPS servers: routes are recorded and a test
// plays the browser with fake::request().
#pragma once
#include <stddef.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "Arduino.h"
#include "esp_err.h"

#define HTTPD_SOCK_ERR_TIMEOUT (-3)

enum httpd_method_t { HTTP_GET, HTTP_HEAD, HTTP_POST };

namespace fake {
// One thing the socket does next: deliver bytes, or return an error after a wait.
struct Step {
  std::string data;
  int error = 0;
  uint32_t wait_ms = 0;
};
struct Exchange {
  std::map<std::string, std::string> headers;
  std::string query;
  std::deque<Step> body;
  std::string status = "200 OK", type = "text/html", response;
  std::map<std::string, std::string> responseHeaders;
  bool answered = false;
  esp_err_t result = ESP_OK;
};
}  // namespace fake

struct httpd_req_t {
  const char *uri;
  size_t content_len;
  fake::Exchange *x;
};

struct httpd_uri_t {
  const char *uri;
  httpd_method_t method;
  esp_err_t (*handler)(httpd_req_t *);
};

typedef bool (*httpd_uri_match_func_t)(const char *, const char *, size_t);
inline bool httpd_uri_match_wildcard(const char *, const char *, size_t) { return true; }

struct httpd_config_t {
  size_t stack_size = 4096;
  int max_open_sockets = 7;
  bool lru_purge_enable = false;
  size_t max_req_hdr_len = 1024;
  int recv_wait_timeout = 5, send_wait_timeout = 5;
  httpd_uri_match_func_t uri_match_fn = nullptr;
};
struct httpd_ssl_config_t {
  httpd_config_t httpd;
  const uint8_t *servercert = nullptr, *prvtkey_pem = nullptr;
  size_t servercert_len = 0, prvtkey_len = 0;
};
#define HTTPD_DEFAULT_CONFIG() httpd_config_t()
#define HTTPD_SSL_CONFIG_DEFAULT() httpd_ssl_config_t()

typedef void *httpd_handle_t;

namespace fake {
struct Server {
  bool secure = false, running = false;
  httpd_config_t config;
  std::string certificate, key;
  std::vector<httpd_uri_t> routes;
};
inline Server https, http;
inline bool httpsStarts = true, httpStarts = true;
}  // namespace fake

inline esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config) {
  if (!fake::httpStarts) return ESP_FAIL;
  fake::http = {false, true, *config, "", "", {}};
  *handle = &fake::http;
  return ESP_OK;
}
inline esp_err_t httpd_ssl_start(httpd_handle_t *handle, const httpd_ssl_config_t *config) {
  if (!fake::httpsStarts) return ESP_FAIL;
  fake::https = {true, true, config->httpd,
                 std::string(reinterpret_cast<const char *>(config->servercert), config->servercert_len),
                 std::string(reinterpret_cast<const char *>(config->prvtkey_pem), config->prvtkey_len), {}};
  *handle = &fake::https;
  return ESP_OK;
}
inline esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *route) {
  static_cast<fake::Server *>(handle)->routes.push_back(*route);
  return ESP_OK;
}

// Copies like ESP-IDF: an error, not a cut value, when the buffer is too small.
inline esp_err_t fakeCopy(const std::string &value, char *out, size_t size) {
  if (value.size() >= size) return ESP_FAIL;
  memcpy(out, value.c_str(), value.size() + 1);
  return ESP_OK;
}
inline esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *out, size_t size) {
  const auto found = req->x->headers.find(name);
  return found == req->x->headers.end() ? ESP_FAIL : fakeCopy(found->second, out, size);
}
inline esp_err_t httpd_req_get_url_query_str(httpd_req_t *req, char *out, size_t size) {
  return req->x->query.empty() ? ESP_FAIL : fakeCopy(req->x->query, out, size);
}
inline esp_err_t httpd_query_key_value(const char *query, const char *key, char *out, size_t size) {
  const std::string all = std::string("&") + query, mark = std::string("&") + key + "=";
  const size_t at = all.find(mark);
  if (at == std::string::npos) return ESP_FAIL;
  const size_t start = at + mark.size();
  return fakeCopy(all.substr(start, all.find('&', start) - start), out, size);
}
inline int httpd_req_recv(httpd_req_t *req, char *out, size_t length) {
  if (req->x->body.empty()) return 0;  // the client closed the connection
  fake::Step &step = req->x->body.front();
  if (step.error) {
    const int error = step.error;
    delay(step.wait_ms);
    req->x->body.pop_front();
    return error;
  }
  const size_t n = std::min(length, step.data.size());
  memcpy(out, step.data.data(), n);
  step.data.erase(0, n);
  if (step.data.empty()) req->x->body.pop_front();
  return static_cast<int>(n);
}
inline void httpd_resp_set_status(httpd_req_t *req, const char *status) { req->x->status = status; }
inline void httpd_resp_set_type(httpd_req_t *req, const char *type) { req->x->type = type; }
inline void httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value) {
  req->x->responseHeaders[name] = value;
}
inline esp_err_t httpd_resp_send(httpd_req_t *req, const char *body, int length) {
  if (body) req->x->response.assign(body, length);
  req->x->answered = true;
  return ESP_OK;
}

inline esp_err_t httpd_resp_send_chunk(httpd_req_t *req, const char *body, ssize_t length) {
  if (body && length > 0) req->x->response.append(body, length);
  req->x->answered = true;
  return ESP_OK;
}

namespace fake {
// Sends one request to a server. `target` may carry a query. `length` is the
// Content-Length; -1 takes it from the body.
inline Exchange request(Server &server, httpd_method_t method, const std::string &target, Exchange x = {},
                        long length = -1) {
  const size_t mark = target.find('?');
  const std::string path = target.substr(0, mark);
  if (mark != std::string::npos) x.query = target.substr(mark + 1);
  if (length < 0) {
    length = 0;
    for (const Step &step : x.body) length += step.data.size();
  }
  for (const httpd_uri_t &route : server.routes) {
    if (route.method != method || (path != route.uri && std::string(route.uri) != "/*")) continue;
    httpd_req_t req = {target.c_str(), static_cast<size_t>(length), &x};
    x.result = route.handler(&req);
    return x;
  }
  x.status = "404 Not Found";
  return x;
}
}  // namespace fake
