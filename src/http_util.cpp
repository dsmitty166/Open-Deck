// Small HTTP/1.1 client for the local printer APIs (PrusaLink, Moonraker, camera snapshots).
// - plain HTTP, one connection per request ("Connection: close")
// - HTTP Digest authentication (RFC 7616, MD5, qop=auth or none) as PrusaLink uses it,
//   or an "X-Api-Key" header when no user name is given (older PrusaLink setups)
// - Content-Length and chunked bodies
#include "model.h"
#include <WiFi.h>
#include <mbedtls/md5.h>
#include <esp_random.h>

static void md5hex(const char* s, char out[33]) {
  uint8_t d[16];
  mbedtls_md5((const unsigned char*)s, strlen(s), d);
  for (int i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", d[i]);
}

// value of key="..." (or key=token) in a WWW-Authenticate header
static void authParam(const char* h, const char* key, char* out, size_t n) {
  out[0] = 0;
  const char* p = h;
  size_t kl = strlen(key);
  while ((p = strcasestr(p, key))) {
    if ((p == h || p[-1] == ' ' || p[-1] == ',') && p[kl] == '=') break;
    p += kl;
  }
  if (!p) return;
  p += kl + 1;
  bool q = *p == '"';
  if (q) p++;
  size_t i = 0;
  while (*p && i < n - 1 && (q ? *p != '"' : (*p != ',' && *p != ' ' && *p != '\r'))) out[i++] = *p++;
  out[i] = 0;
}

static bool readLine(WiFiClient& c, char* buf, size_t n, uint32_t deadline) {
  size_t i = 0;
  while (millis() < deadline) {
    if (!c.available()) {
      if (!c.connected()) break;
      delay(2);
      continue;
    }
    char ch = c.read();
    if (ch == '\n') { buf[i] = 0; if (i && buf[i - 1] == '\r') buf[i - 1] = 0; return true; }
    if (i < n - 1) buf[i++] = ch;
  }
  buf[i] = 0;
  return i > 0;
}

static size_t readBody(WiFiClient& c, uint8_t* out, size_t max, long contentLen, bool chunked, uint32_t deadline) {
  size_t got = 0;
  auto readN = [&](size_t n) {   // n bytes into out (what does not fit is skipped)
    while (n && millis() < deadline) {
      int av = c.available();
      if (av <= 0) {
        if (!c.connected()) return;
        delay(2);
        continue;
      }
      uint8_t tmp[512];
      int r = c.read(tmp, min((size_t)av, min(n, sizeof(tmp))));
      if (r <= 0) continue;
      size_t take = got < max ? min((size_t)r, max - got) : 0;
      if (take && out) memcpy(out + got, tmp, take);
      got += take;
      n -= r;
    }
  };
  if (chunked) {
    char line[24];
    while (readLine(c, line, sizeof(line), deadline)) {
      long n = strtol(line, nullptr, 16);
      if (n <= 0) break;
      readN((size_t)n);
      readLine(c, line, sizeof(line), deadline);   // CRLF after the chunk
    }
  } else if (contentLen >= 0) {
    readN((size_t)contentLen);
  } else {
    readN((size_t)-1);   // until the server closes
  }
  return got;
}

int http_request(const char* ip, uint16_t port, const char* method, const char* path, const char* user,
                 const char* pass, uint8_t* out, size_t max, size_t* outLen, char* ctype, size_t ctypeLen,
                 uint32_t timeoutMs) {
  char auth[420] = "";
  if ((!user || !user[0]) && pass && pass[0]) snprintf(auth, sizeof(auth), "X-Api-Key: %s\r\n", pass);
  if (outLen) *outLen = 0;
  if (ctype && ctypeLen) ctype[0] = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    WiFiClient c;
    if (!c.connect(ip, port, 1500)) return -1;
    c.printf("%s %s HTTP/1.1\r\nHost: %s\r\n%sAccept: */*\r\nConnection: close\r\n%s\r\n", method, path, ip, auth,
             !strcmp(method, "PUT") || !strcmp(method, "POST") ? "Content-Length: 0\r\n" : "");
    uint32_t deadline = millis() + timeoutMs;
    char line[400];
    if (!readLine(c, line, sizeof(line), deadline)) { c.stop(); return -2; }
    int status = 0;
    sscanf(line, "HTTP/%*s %d", &status);
    long len = -1;
    bool chunked = false;
    char wwwAuth[400] = "";
    while (readLine(c, line, sizeof(line), deadline) && line[0]) {
      if (!strncasecmp(line, "Content-Length:", 15)) len = atol(line + 15);
      else if (!strncasecmp(line, "Transfer-Encoding:", 18) && strcasestr(line, "chunked")) chunked = true;
      else if (!strncasecmp(line, "WWW-Authenticate:", 17) && strcasestr(line, "Digest")) strlcpy(wwwAuth, line + 17, sizeof(wwwAuth));
      else if (!strncasecmp(line, "Content-Type:", 13) && ctype) {
        const char* v = line + 13;
        while (*v == ' ') v++;
        strlcpy(ctype, v, ctypeLen);
      }
    }
    if (status == 401 && attempt == 0 && wwwAuth[0] && user && user[0] && pass) {
      c.stop();
      char realm[64], nonce[96], opaque[96], qop[32], ha1[33], ha2[33], resp[33], tmp[300];
      authParam(wwwAuth, "realm", realm, sizeof(realm));
      authParam(wwwAuth, "nonce", nonce, sizeof(nonce));
      authParam(wwwAuth, "opaque", opaque, sizeof(opaque));
      authParam(wwwAuth, "qop", qop, sizeof(qop));
      snprintf(tmp, sizeof(tmp), "%s:%s:%s", user, realm, pass);
      md5hex(tmp, ha1);
      snprintf(tmp, sizeof(tmp), "%s:%s", method, path);
      md5hex(tmp, ha2);
      char cnonce[17];
      snprintf(cnonce, sizeof(cnonce), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
      bool useQop = strstr(qop, "auth") != nullptr;
      if (useQop) snprintf(tmp, sizeof(tmp), "%s:%s:00000001:%s:auth:%s", ha1, nonce, cnonce, ha2);
      else snprintf(tmp, sizeof(tmp), "%s:%s:%s", ha1, nonce, ha2);
      md5hex(tmp, resp);
      int k = snprintf(auth, sizeof(auth),
                       "Authorization: Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", response=\"%s\"",
                       user, realm, nonce, path, resp);
      if (useQop) k += snprintf(auth + k, sizeof(auth) - k, ", qop=auth, nc=00000001, cnonce=\"%s\"", cnonce);
      if (opaque[0]) k += snprintf(auth + k, sizeof(auth) - k, ", opaque=\"%s\"", opaque);
      snprintf(auth + k, sizeof(auth) - k, "\r\n");
      continue;   // again, now with the answer to the challenge
    }
    size_t n = readBody(c, out, max, len, chunked, deadline);
    c.stop();
    if (outLen) *outLen = n;
    return status;
  }
  return 401;
}
