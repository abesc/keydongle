// Security: the default network password is public (it's right here), so anyone in
// range can take control until you set your own from the page. Your own password is
// stored on the dongle only.
// Commands need a per-session token that only a page served by the dongle can
// read, so another website open on the phone can't send keystrokes.

#include "wifi_ctl.h"
#include <Preferences.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <lwip/sockets.h>

static const char *SSID = "KeyDongle";
static const char *DEFAULT_PASSWORD = "87654321";
static const char *HOST = "192.168.4.1";                  // also in docs/index.html
static const uint32_t PAGE_TIMEOUT_MS = 10000;            // the page pings every 3 s
static const uint8_t OP_AUTH = 0xF0;                      // Wi-Fi only: first message, + token
static const uint8_t OP_SET_PASSWORD = 0xF1;              // Wi-Fi only: + new password
static const size_t PW_MIN = 8, PW_MAX = 20;              // WPA2 minimum; most that fits the screen

extern const uint8_t pageStart[] asm("_binary_docs_index_html_start");
extern const uint8_t pageEnd[] asm("_binary_docs_index_html_end");

static WifiCtlHooks hooks;
static httpd_handle_t httpd = nullptr;
static char password[PW_MAX + 1];
static char pendingPassword[PW_MAX + 1];
static volatile bool passwordPending = false;
static char token[33];
static volatile bool on = false;
static volatile int ctlFd = -1;  // socket of the one authorised page
static volatile uint32_t lastSeen = 0;
static int stations = 0;

static void savePassword() {
  Preferences p;
  p.begin("wifictl", false);
  p.putString("pw", password);
  p.end();
}

static bool passwordOk(const char *s, size_t len) {
  if (len < PW_MIN || len > PW_MAX) return false;
  for (size_t i = 0; i < len; i++) {
    // No spaces, and none of the characters that need escaping in a Wi-Fi QR code
    if (s[i] <= ' ' || s[i] > '~' || strchr("\\;,:\"", s[i])) return false;
  }
  return true;
}

static void resetPassword() {
  strlcpy(password, DEFAULT_PASSWORD, sizeof password);
  savePassword();
}

static bool hostOk(httpd_req_t *req) {  // refuse DNS-rebinding tricks
  char host[32];
  return httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) == ESP_OK && !strcmp(host, HOST);
}

static esp_err_t pageHandler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
  // embed_txtfiles adds a trailing NUL
  return httpd_resp_send(req, (const char *)pageStart, pageEnd - pageStart - 1);
}

static esp_err_t tokenHandler(httpd_req_t *req) {
  if (!hostOk(req)) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Wrong host");
  httpd_resp_set_type(req, "text/plain");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, token);
}

static esp_err_t wsHandler(httpd_req_t *req) {
  if (req->method == HTTP_GET) return ESP_OK;  // handshake finished
  uint8_t buf[244];
  httpd_ws_frame_t f = {};
  if (httpd_ws_recv_frame(req, &f, 0) != ESP_OK) return ESP_FAIL;
  if (f.len == 0 || f.len > sizeof buf) return ESP_FAIL;
  f.payload = buf;
  if (httpd_ws_recv_frame(req, &f, sizeof buf) != ESP_OK) return ESP_FAIL;
  if (f.type != HTTPD_WS_TYPE_BINARY || !on) return ESP_FAIL;

  int fd = httpd_req_to_sockfd(req);
  if (fd != ctlFd) {
    if (f.len != 33 || buf[0] != OP_AUTH || memcmp(buf + 1, token, 32)) return ESP_FAIL;
    int old = ctlFd;
    lastSeen = millis();
    ctlFd = fd;  // the newest page takes over
    if (old >= 0) {
      hooks.controllerGone();
      httpd_sess_trigger_close(httpd, old);
    }
    hooks.changed();  // also pushes a status, which tells the page it is in
    return ESP_OK;
  }

  lastSeen = millis();
  if (buf[0] == OP_SET_PASSWORD) {
    if (passwordOk((char *)buf + 1, f.len - 1) && !passwordPending) {
      memcpy(pendingPassword, buf + 1, f.len - 1);
      pendingPassword[f.len - 1] = 0;
      passwordPending = true;  // loop() restarts the network; this task can't stop itself
    }
    return ESP_OK;
  }
  // While USB is busy typing, wait. TCP then slows the page down, so no text is lost.
  uint32_t t0 = millis();
  while (on && !hooks.command(buf, f.len) && millis() - t0 < 3000) {}
  lastSeen = millis();
  return ESP_OK;
}

static void onSocketClose(httpd_handle_t, int fd) {
  if (fd == ctlFd) {
    ctlFd = -1;
    hooks.controllerGone();
    hooks.changed();
  }
  close(fd);
}

static void sendStatusWork(void *arg) {  // runs in the web server's task
  char *text = (char *)arg;
  if (ctlFd >= 0) {
    httpd_ws_frame_t f = {};
    f.final = true;
    f.type = HTTPD_WS_TYPE_TEXT;
    f.payload = (uint8_t *)text;
    f.len = strlen(text);
    httpd_ws_send_frame_async(httpd, ctlFd, &f);
  }
  free(text);
}

static void stop() {
  on = false;  // first: unblocks wsHandler, which may be waiting for loop()
  if (httpd) httpd_stop(httpd);
  httpd = nullptr;
  ctlFd = -1;
  stations = 0;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  hooks.changed();
}

static void start() {
  for (int i = 0; i < 4; i++) snprintf(token + i * 8, 9, "%08lx", (unsigned long)esp_random());

  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP) || !WiFi.softAP(SSID, password, 1, 0, 4, false, WIFI_AUTH_WPA2_PSK)) {
    stop();
    return;
  }
  WiFi.setTxPower(WIFI_POWER_11dBm);  // same room is enough

  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 6144;
  cfg.lru_purge_enable = true;
  cfg.close_fn = onSocketClose;
  if (httpd_start(&httpd, &cfg) != ESP_OK) {
    httpd = nullptr;
    stop();
    return;
  }
  httpd_uri_t page = {};
  page.uri = "/";
  page.method = HTTP_GET;
  page.handler = pageHandler;
  httpd_register_uri_handler(httpd, &page);
  httpd_uri_t tok = {};
  tok.uri = "/token";
  tok.method = HTTP_GET;
  tok.handler = tokenHandler;
  httpd_register_uri_handler(httpd, &tok);
  httpd_uri_t ws = {};
  ws.uri = "/ws";
  ws.method = HTTP_GET;
  ws.handler = wsHandler;
  ws.is_websocket = true;
  httpd_register_uri_handler(httpd, &ws);

  on = true;
  hooks.changed();
}

void wifiCtlInit(const WifiCtlHooks &h) {
  hooks = h;
  Preferences p;
  p.begin("wifictl", false);
  String saved = p.getString("pw", "");
  p.end();
  if (passwordOk(saved.c_str(), saved.length())) strlcpy(password, saved.c_str(), sizeof password);
  else resetPassword();
}

void wifiCtlToggle() { on ? stop() : start(); }

void wifiCtlForget() {
  bool was = on;
  if (was) stop();
  resetPassword();
  if (was) start();
}

void wifiCtlLoop() {
  if (!on) return;
  if (passwordPending) {
    stop();
    strlcpy(password, pendingPassword, sizeof password);
    passwordPending = false;
    savePassword();
    start();
    return;
  }
  uint32_t now = millis();
  int fd = ctlFd;
  // Signed: the web server's task may have updated it just after `now` was read.
  if (fd >= 0 && (int32_t)(now - lastSeen) > (int32_t)PAGE_TIMEOUT_MS) {
    lastSeen = now;  // don't ask again while the close is pending
    httpd_sess_trigger_close(httpd, fd);
  }
  static uint32_t lastPoll = 0;
  if (now - lastPoll > 500) {
    lastPoll = now;
    int n = WiFi.softAPgetStationNum();
    if (n != stations) {
      stations = n;
      hooks.changed();
    }
  }
}

void wifiCtlStatus(const char *text) {
  if (!on || ctlFd < 0) return;
  char *copy = strdup(text);
  if (copy && httpd_queue_work(httpd, sendStatusWork, copy) != ESP_OK) free(copy);
}

bool wifiCtlOn() { return on; }
bool wifiCtlControlled() { return ctlFd >= 0; }
int wifiCtlStations() { return stations; }
const char *wifiCtlSsid() { return SSID; }
const char *wifiCtlPassword() { return password; }
