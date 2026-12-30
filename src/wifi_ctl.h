// Optional Wi-Fi control: the dongle's own network plus a page with a WebSocket.
// Off at boot. Bluetooth keeps working while it is on.
#pragma once
#include <Arduino.h>

struct WifiCtlHooks {
  // Queue one command (PROTOCOL.md bytes) without blocking for long; false = queue full.
  bool (*command)(const uint8_t *data, size_t len);
  void (*controllerGone)();  // release all keys
  void (*changed)();         // redraw the screen
};

void wifiCtlInit(const WifiCtlHooks &hooks);  // loads or creates the password; radio stays off
void wifiCtlToggle();
void wifiCtlForget();                         // turn off and pick a new password
void wifiCtlLoop();                           // timeouts; call from loop()
void wifiCtlStatus(const char *text);         // push a status line to the page

bool wifiCtlOn();
bool wifiCtlControlled();    // a page is connected and authorised
bool wifiCtlJoined();        // a device has joined the network
const char *wifiCtlSsid();
const char *wifiCtlPassword();
