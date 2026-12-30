// Wi-Fi control: the dongle's own network plus a page with a WebSocket.
// Bluetooth keeps working while it is on.
#pragma once
#include <Arduino.h>

struct WifiCtlHooks {
  // Queue one command (PROTOCOL.md bytes) without blocking for long; false = queue full.
  bool (*command)(const uint8_t *data, size_t len);
  void (*controllerGone)();  // release all keys
  void (*changed)();         // redraw the screen
};

void wifiCtlInit(const WifiCtlHooks &hooks);  // loads the saved password, or the default; radio stays off
void wifiCtlToggle();
void wifiCtlForget();                         // back to the default password
void wifiCtlLoop();                           // timeouts; call from loop()
void wifiCtlStatus(const char *text);         // push a status line to the page

bool wifiCtlOn();
bool wifiCtlControlled();    // a page is connected and authorised
int wifiCtlStations();       // devices on the network
const char *wifiCtlSsid();
const char *wifiCtlPassword();
