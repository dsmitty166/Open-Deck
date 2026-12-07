#pragma once
// An open HTTP answer whose body is read piece by piece - for bodies that are too big for one
// buffer or never end (camera streams). Everything else uses http_request() (model.h).
#include <WiFi.h>

struct HttpAnswer {
  WiFiClient c;
  char     ctype[96] = "";
  uint32_t deadline = 0;      // millis(), from the time limit of the request
  bool     chunked = false;
  long     left = -1;         // bytes still to come (chunked: of this chunk), -1: until the server closes
  char     line[24];          // size line of the next chunk
  uint8_t  lineLen = 0;
};

// Sends the request (with login when the printer asks for it) and reads the answer's header.
// Returns the HTTP status, or < 0 when the printer is not reachable.
int http_open(HttpAnswer& a, const char* ip, uint16_t port, const char* method, const char* path, const char* user,
              const char* pass, uint32_t timeoutMs);
// Next bytes of the body: > 0 read, 0 nothing there yet, -1 end
int http_read(HttpAnswer& a, uint8_t* buf, size_t n);
