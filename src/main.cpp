// KeyDongle: DIY KeyMod on a LilyGO T-Dongle S3.
//
// The dongle plugs into the target computer and appears as a USB keyboard +
// mouse (boot-protocol keyboard, so it works in BIOS/UEFI). A phone connects
// over BLE and sends commands; see PROTOCOL.md for the byte format.
//
// Security: every BLE characteristic needs an authenticated, encrypted link.
// New phones can only pair while the pairing window is open (first boot, or
// a short press of the button) and must type the 6-digit code shown on the
// dongle's screen. Hold the button 5 s to forget all paired phones.

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <TFT_eSPI.h>
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDMouse.h"
#include "USBHIDConsumerControl.h"
#include "esp32-hal-tinyusb.h"

// ---------- pins (T-Dongle S3) ----------
static const int PIN_BUTTON = 0;   // the only button (also BOOT)
static const int PIN_LED_DI = 40;  // APA102 RGB LED data
static const int PIN_LED_CI = 39;  // APA102 RGB LED clock

// ---------- BLE identity ----------
// Must match docs/index.html
#define SERVICE_UUID "6b0d0001-4b45-5944-4f4e-474c45000000"
#define CMD_UUID     "6b0d0002-4b45-5944-4f4e-474c45000000"  // write / write-without-response
#define STATUS_UUID  "6b0d0003-4b45-5944-4f4e-474c45000000"  // read / notify

// ---------- command opcodes (see PROTOCOL.md) ----------
enum : uint8_t {
  OP_KEY_REPORT  = 0x01,  // mods, k1..k6          raw boot-keyboard report
  OP_TYPE_TEXT   = 0x02,  // ASCII bytes...        typed with the US layout
  OP_MOUSE_REL   = 0x03,  // buttons, dx, dy, wheel (int8)
  OP_MOUSE_ABS   = 0x04,  // buttons, x lo/hi, y lo/hi (0..32767)
  OP_CONSUMER    = 0x05,  // usage lo/hi           tapped (press + release)
  OP_RELEASE_ALL = 0x06,
  OP_PING        = 0x07,
};

static const uint32_t PAIR_WINDOW_MS = 120000;
static const uint32_t FORGET_HOLD_MS = 5000;

USBHIDKeyboard Keyboard;
USBHIDRelativeMouse Mouse;
USBHIDAbsoluteMouse AbsMouse;
USBHIDConsumerControl Consumer;
TFT_eSPI tft;

// BLE callbacks run in the NimBLE task; HID sends can block, so commands go
// through a queue and are executed in loop().
struct Msg {
  uint8_t len;
  uint8_t data[244];
};
static QueueHandle_t cmdQueue;

static NimBLEServer *server;
static NimBLECharacteristic *statusChar;

static volatile bool bleConnected = false;
static volatile bool bleSecure = false;
static volatile uint32_t pairWindowUntil = 0;  // millis(); 0 = closed
static volatile uint32_t shownPasskey = 0;     // 0 = none on screen
static volatile bool newPairingAttempt = false;
static volatile uint8_t hostLeds = 0;
static volatile bool uiDirty = true;

static bool pairingOpen() {
  return pairWindowUntil && (int32_t)(pairWindowUntil - millis()) > 0;
}

static bool hostInBootProtocol() {
  // Only the BIOS/UEFI asks for boot protocol. In that mode reports carry no
  // report ID, so mouse reports would be misread as keystrokes: drop them.
  return tud_mounted() && tud_hid_n_get_protocol(0) == HID_PROTOCOL_BOOT;
}

// ---------- RGB LED ----------
static void ledByte(uint8_t b) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(PIN_LED_DI, (b >> i) & 1);
    digitalWrite(PIN_LED_CI, HIGH);
    digitalWrite(PIN_LED_CI, LOW);
  }
}
static void setLed(uint8_t r, uint8_t g, uint8_t b) {
  for (int i = 0; i < 4; i++) ledByte(0);  // start frame
  ledByte(0xE0 | 4);                       // low global brightness (0..31)
  ledByte(b); ledByte(g); ledByte(r);
  for (int i = 0; i < 4; i++) ledByte(0xFF);  // end frame
}

// ---------- status to phone ----------
static void pushStatus() {
  if (!statusChar) return;
  char buf[64];
  snprintf(buf, sizeof buf, "host=%s;usb=%d;caps=%d;num=%d",
           hostInBootProtocol() ? "bios" : "os", tud_mounted() ? 1 : 0,
           (hostLeds & 0x02) ? 1 : 0, (hostLeds & 0x01) ? 1 : 0);
  statusChar->setValue((uint8_t *)buf, strlen(buf));
  if (bleSecure) statusChar->notify();
}

// ---------- BLE callbacks ----------
class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, NimBLEConnInfo &info) override {
    bleConnected = true;
    bleSecure = false;
    newPairingAttempt = false;
    // Ask for encryption straight away so iOS shows its pairing prompt (or
    // silently re-encrypts with an existing bond).
    NimBLEDevice::startSecurity(info.getConnHandle());
    uiDirty = true;
  }
  void onDisconnect(NimBLEServer *s, NimBLEConnInfo &info, int reason) override {
    bleConnected = false;
    bleSecure = false;
    shownPasskey = 0;
    Msg m{1, {OP_RELEASE_ALL}};  // never leave keys or buttons stuck down
    xQueueSend(cmdQueue, &m, 0);
    uiDirty = true;
    // NimBLE restarts advertising on disconnect by default.
  }
  uint32_t onPassKeyDisplay() override {
    newPairingAttempt = true;
    uint32_t key = 100000 + (esp_random() % 900000);
    // Outside the pairing window the code is never shown, so a stranger can
    // only guess (1 in 900,000), and any bond they get is deleted below.
    shownPasskey = pairingOpen() ? key : 0;
    uiDirty = true;
    return key;
  }
  void onAuthenticationComplete(NimBLEConnInfo &info) override {
    shownPasskey = 0;
    if (!info.isEncrypted() || !info.isAuthenticated()) {
      server->disconnect(info.getConnHandle());
    } else if (newPairingAttempt && !pairingOpen()) {
      NimBLEDevice::deleteBond(info.getIdAddress());
      server->disconnect(info.getConnHandle());
    } else {
      bleSecure = true;
      if (newPairingAttempt) pairWindowUntil = 0;  // one phone per window
    }
    newPairingAttempt = false;
    uiDirty = true;
  }
};

class CmdCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    if (!info.isEncrypted() || !info.isAuthenticated()) return;  // belt and braces
    NimBLEAttValue v = c->getValue();
    if (v.size() == 0) return;
    Msg m;
    m.len = min<size_t>(v.size(), sizeof m.data);
    memcpy(m.data, v.data(), m.len);
    if (xQueueSend(cmdQueue, &m, pdMS_TO_TICKS(50)) != pdTRUE) {
      // Queue full: phone is sending faster than USB can type. Drop it.
    }
  }
};

class StatusCB : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic *c, NimBLEConnInfo &info, uint16_t subValue) override {
    if (subValue) pushStatus();
  }
};

// ---------- USB events ----------
static void onKeyboardLeds(void *, esp_event_base_t, int32_t id, void *data) {
  if (id != ARDUINO_USB_HID_KEYBOARD_LED_EVENT) return;
  hostLeds = ((arduino_usb_hid_keyboard_event_data_t *)data)->leds;
  uiDirty = true;
}

// ---------- command execution ----------
static void releaseAll() {
  Keyboard.releaseAll();
  if (!hostInBootProtocol()) {
    Mouse.buttons(0);
    AbsMouse.buttons(0);
    Consumer.release();
  }
}

static void runCommand(const Msg &m) {
  const uint8_t *d = m.data;
  bool boot = hostInBootProtocol();
  switch (d[0]) {
    case OP_KEY_REPORT: {
      if (m.len < 2) return;
      KeyReport r{};
      r.modifiers = d[1];
      for (int i = 0; i < 6 && 2 + i < m.len; i++) r.keys[i] = d[2 + i];
      Keyboard.sendReport(&r);
      break;
    }
    case OP_TYPE_TEXT:
      for (int i = 1; i < m.len; i++) {
        if (d[i] < 0x80) Keyboard.write(d[i]);
      }
      break;
    case OP_MOUSE_REL:
      if (boot || m.len < 4) return;
      Mouse.buttons(d[1]);
      Mouse.move((int8_t)d[2], (int8_t)d[3], m.len > 4 ? (int8_t)d[4] : 0);
      break;
    case OP_MOUSE_ABS:
      if (boot || m.len < 6) return;
      AbsMouse.buttons(d[1]);
      AbsMouse.move((int16_t)(d[2] | d[3] << 8), (int16_t)(d[4] | d[5] << 8));
      break;
    case OP_CONSUMER:
      if (boot || m.len < 3) return;
      Consumer.press(d[1] | d[2] << 8);
      Consumer.release();
      break;
    case OP_RELEASE_ALL:
      releaseAll();
      break;
    case OP_PING:
      pushStatus();
      break;
  }
}

// ---------- screen ----------
static void drawUi() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString("KeyDongle", 4, 2, 2);

  const char *host = !tud_mounted() ? "no USB" : hostInBootProtocol() ? "BIOS" : "OS";
  char right[24];
  snprintf(right, sizeof right, "%s%s", host, (hostLeds & 0x02) ? " CAPS" : "");
  tft.setTextDatum(TR_DATUM);
  tft.drawString(right, 156, 2, 2);
  tft.setTextDatum(TL_DATUM);

  if (shownPasskey) {
    tft.setTextColor(TFT_YELLOW, TFT_BLACK);
    tft.drawString("Pairing code", 4, 22, 2);
    char k[8];
    snprintf(k, sizeof k, "%06lu", (unsigned long)shownPasskey);
    tft.drawString(k, 4, 42, 4);
    setLed(40, 30, 0);
  } else if (bleSecure) {
    tft.setTextColor(TFT_GREEN, TFT_BLACK);
    tft.drawString("Connected", 4, 30, 4);
    setLed(0, 40, 0);
  } else if (pairingOpen()) {
    tft.setTextColor(TFT_CYAN, TFT_BLACK);
    tft.drawString("Pairing open", 4, 26, 2);
    char s[24];
    snprintf(s, sizeof s, "%lus left", (unsigned long)((pairWindowUntil - millis()) / 1000));
    tft.drawString(s, 4, 46, 2);
    setLed(0, 20, 40);
  } else {
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(bleConnected ? "Securing..." : "Waiting", 4, 30, 4);
    tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft.drawString("press btn to pair", 4, 62, 1);
    setLed(0, 0, 10);
  }
}

// ---------- button ----------
static void handleButton() {
  static uint32_t downAt = 0;
  static bool forgotten = false;
  bool down = digitalRead(PIN_BUTTON) == LOW;
  if (down && !downAt) {
    downAt = millis();
    forgotten = false;
  } else if (down && !forgotten && millis() - downAt > FORGET_HOLD_MS) {
    forgotten = true;
    NimBLEDevice::deleteAllBonds();
    if (server && server->getConnectedCount()) server->disconnect(server->getPeerInfo(0).getConnHandle());
    pairWindowUntil = millis() + PAIR_WINDOW_MS;
    uiDirty = true;
  } else if (!down && downAt) {
    if (!forgotten && millis() - downAt > 30) {  // short press (debounced)
      pairWindowUntil = millis() + PAIR_WINDOW_MS;
      uiDirty = true;
    }
    downAt = 0;
  }
}

void setup() {
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_LED_DI, OUTPUT);
  pinMode(PIN_LED_CI, OUTPUT);
  setLed(0, 0, 10);

  tft.init();
  tft.setRotation(1);  // landscape, USB plug on the left; use 3 to flip
  tft.fillScreen(TFT_BLACK);

  cmdQueue = xQueueCreate(32, sizeof(Msg));

  // --- USB: keyboard first so it is the boot interface ---
  Keyboard.onEvent(onKeyboardLeds);
  Keyboard.begin();
  Mouse.begin();
  AbsMouse.begin();
  Consumer.begin();
  USB.productName("KeyDongle");
  USB.manufacturerName("DIY");
  USB.begin();

  // --- BLE ---
  NimBLEDevice::init("KeyDongle");
  NimBLEDevice::setPower(3);                       // dBm; plenty for a desk
  NimBLEDevice::setSecurityAuth(true, true, true);  // bond, MITM, LE Secure Connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  NimBLEDevice::setMTU(247);

  server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());

  NimBLEService *svc = server->createService(SERVICE_UUID);
  NimBLECharacteristic *cmd = svc->createCharacteristic(
      CMD_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR |
                    NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN);
  cmd->setCallbacks(new CmdCB());
  statusChar = svc->createCharacteristic(
      STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
                       NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN);
  statusChar->setCallbacks(new StatusCB());

  // A 128-bit UUID and the name don't both fit in one 31-byte advert:
  // UUID goes in the advert (what Web Bluetooth filters on), name in the scan response.
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData, scanData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  advData.addServiceUUID(SERVICE_UUID);
  scanData.setName("KeyDongle");
  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  adv->start();

  // First boot (no phones paired yet): open the pairing window automatically.
  if (NimBLEDevice::getNumBonds() == 0) pairWindowUntil = millis() + PAIR_WINDOW_MS;
}

void loop() {
  Msg m;
  // Drain commands quickly; a short wait keeps the loop responsive.
  while (xQueueReceive(cmdQueue, &m, pdMS_TO_TICKS(5)) == pdTRUE) runCommand(m);

  handleButton();

  // Refresh the screen on change, once a second while counting down, and
  // when the USB host state changes (plugged in, BIOS -> OS).
  static uint32_t lastTick = 0;
  static int lastHost = -1;
  int host = !tud_mounted() ? 0 : hostInBootProtocol() ? 1 : 2;
  if (host != lastHost) {
    lastHost = host;
    uiDirty = true;
    pushStatus();
  }
  if (pairWindowUntil && !pairingOpen()) {
    pairWindowUntil = 0;
    uiDirty = true;
  }
  if (pairingOpen() && millis() - lastTick > 1000) uiDirty = true;
  if (uiDirty) {
    uiDirty = false;
    lastTick = millis();
    drawUi();
    pushStatus();
  }
}
