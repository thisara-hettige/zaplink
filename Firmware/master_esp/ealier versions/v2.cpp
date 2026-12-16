/*
 * ESP32 I2C Master — Daisy-Chain Address Assignment + Per-Chip Power Readings
 * PlatformIO (Arduino framework)
 *
 * MERGED FROM:
 *   - daisy_master.cpp     (I2C scanner, OLED display, buzzer, daisy-chain
 *                            address enumeration via startPin / broadcast 0x00)
 *   - powerIC_master.cpp   (10-byte packet read/parse from an ATtiny814 SSNR
 *                            slave: status, voltage float, current float, checksum)
 *
 * FLOW:
 *   1. Enumeration phase (from daisy_master.cpp, logic/pins unchanged):
 *        - Drive startPin HIGH to wake the first chip in the chain.
 *        - Broadcast to 0x00 and assign sequential addresses 0x11, 0x12, ...
 *        - Run I2CScanner() to build the authoritative `devices[]` list
 *          (same pattern as daisy_master.cpp, which calls I2CScanner()
 *          right after enumeration finishes).
 *   2. Polling phase (from powerIC_master.cpp, logic unchanged, but now
 *      applied to EACH discovered address instead of one hardcoded 0x10):
 *        - For every address in devices[], request the 11-byte packet,
 *          verify the checksum, and print voltage/current/power/relay state.
 *        - All chips' results are collected first, then displayed on the
 *          OLED together in one pass: "chip# | ON/OFF | current".
 *
 * Wiring (from powerIC_master.cpp, unchanged):
 *   ESP32 GPIO21 (SDA) ──── ATtiny814 PA1 (physical pin 11)
 *   ESP32 GPIO22 (SCL) ──── ATtiny814 PA2 (physical pin 12)
 *   Common GND          ──── GND
 *
 * Pull-ups: 4.7kΩ from SDA and SCL to 3.3V
 *
 * I2C packet format received per chip (11 bytes):
 *   [0]    : Status      (0xAA = valid data, 0xEE = slave not ready yet) — unchanged
 *   [1-4]  : Voltage     (float, IEEE 754, little-endian)                 — unchanged
 *   [5-8]  : Current     (float, IEEE 754, little-endian; slave reports
 *                          a constant 0.00 here whenever its relay is OFF)
 *   [9]    : Relay state (0x01 = ON, 0x00 = OFF)                          — NEW FIELD
 *   [10]   : Checksum    (XOR of bytes 0-9)                               — extended
 *                          by one byte vs. before to cover the new field
 *
 * Chip numbering for display: address 0x10 -> chip 1, 0x11 -> chip 2, etc.
 * (chip number = address - 0x0F)
 */

#include <Wire.h>
#include <Arduino.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>   // instead of Adafruit_SSD1306.h
Adafruit_SH1106G display(128, 64, &Wire, -1);
#include <WiFi.h>
#include <WiFiManager.h>
#include <FirebaseESP32.h>


// ── Daisy-chain / scanner config (from daisy_master.cpp, unchanged) ─────────
const int startPin = 5;
byte totalChipsFound = 0;
byte devices[10];
#define Buzzer 19

// ── Power IC polling config (from powerIC_master.cpp, unchanged) ───────────
#define I2C_SDA_PIN      21
#define I2C_SCL_PIN      22
#define I2C_FREQ         100000   // 100 kHz — safe for ATtiny814
#define SERIAL_BAUD      115200
#define POLL_INTERVAL_MS 1000

#define PACKET_LEN       11   // bumped from 10 -> 11 to receive the new relay-state byte
#define STATUS_VALID     0xAA
#define STATUS_NOT_READY 0xEE
#define RELAY_ON         0x01
#define RELAY_OFF        0x00

// ── WiFi / Firebase config ───────────────────────────────────────────────
#define FIREBASE_HOST          "YOUR_FIREBASE_HOST"
#define FIREBASE_AUTH          "YOUR_FIREBASE_AUTH"
#define DEVICE_ID              "device_A1B2C3"

#define SETUP_AP_SSID          "SmartStrip-Setup"
#define SETUP_AP_PASSWORD      "setup1234"
#define CONFIG_PORTAL_TIMEOUT  180
#define MAX_WIFI_RETRIES       5
#define WIFI_CHECK_INTERVAL    10000UL

// Must be a global const char*, not a local String — WiFiManager keeps a
// raw pointer to this beyond setup(), and a local would dangle.
const char* CUSTOM_PORTAL_CSS =
    "<style>body{background:#0d1321;color:#dde2f6;}"
    "button{background:#54e98a;color:#00210c;}</style>";

// FirebaseConfig/FirebaseAuth MUST be global — the library stores raw
// pointers to these internally; local setup()-scope declarations cause
// silent corruption that surfaces later as token-expiry errors.
FirebaseData     fbData;
FirebaseAuth     fbAuth;
FirebaseConfig   fbConfig;
FirebaseData     streamData;

WiFiManager      wm;
int              wifiRetryCount = 0;
unsigned long    lastWifiCheck  = 0;

bool   relayStateKnown[10] = { false };
bool   lastRelayState[10]  = { false };

// Forward declarations (needed since setup()/loop() reference these,
// and streamCallback is used as a function pointer before its own body).
void connectWiFi();
void checkWiFi();
void initFirebase();
String socketIdForAddress(byte address);
String socketPath(byte address);
void ensureSocketInFirebase(byte address, byte slotIndex);
void pushSocketToFirebase(byte index);
void pushEnvironmentToFirebase(float totalCurrent);
void sendRelayCommand(byte address, bool turnOn);
int  indexForAddress(byte address);
void streamCallback(MultiPathStreamData data);
void streamTimeoutCallback(bool timeout);
void setupStream();

// ── Per-chip readings, refreshed once per full poll pass (for OLED display) ─
struct ChipReading {
  byte  address;
  bool  relayOn;
  float current;
  bool  valid;       // true if this chip responded with a usable packet this pass
};
ChipReading lastReadings[10];

// ─────────────────────────────────────────────────────────────────────────────
// I2C bus scanner (from daisy_master.cpp, unchanged)
// ─────────────────────────────────────────────────────────────────────────────
void I2CScanner() {
  totalChipsFound = 0;
  Serial.println("Scanning...");


  for (byte address = 1; address < 127; ++address) {
    Wire.beginTransmission(address);
    byte error = Wire.endTransmission();

    if (error == 0) {
      if (address == 0x3C){continue;}
      Serial.print("I2C device found at address 0x");
      if (address < 16) {
        Serial.print("0");
      }
      Serial.print(address, HEX);
      Serial.println("  !");
      devices[totalChipsFound] = address; // Store the found address

      ++totalChipsFound;
    } else if (error == 4) {
      Serial.print("Unknown error at address 0x");
      if (address < 16) {
        Serial.print("0");
      }
      Serial.println(address, HEX);
    }
    delay(10); // Short delay to avoid overwhelming the bus
  }


  if (totalChipsFound == 0) {
    Serial.println("No I2C devices found\n");
  } else {
    Serial.println("done\n");
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// OLED helper (from daisy_master.cpp, unchanged)
// ─────────────────────────────────────────────────────────────────────────────
void updateScreen(String message) {
  display.clearDisplay();
  display.setCursor(0, 0);
  display.println(message);
  display.display();}

// ── Helpers (from powerIC_master.cpp, unchanged) ────────────────────────────
static float bytesToFloat(const uint8_t *b)
{
  float f;
  memcpy(&f, b, 4);
  return f;
}

static bool verifyChecksum(const uint8_t *pkt)
{
  uint8_t chk = 0;
  for (uint8_t i = 0; i < 10; i++) chk ^= pkt[i];
  return (chk == pkt[10]);
}

// ─────────────────────────────────────────────────────────────────────────────
// Read one packet from a slave at the given address, store the result into
// lastReadings[index] for later batch display on the OLED.
// (Same body as powerIC_master.cpp's readFromSlave(), extended to also parse
//  the new relay-state byte and cache the result instead of updating the
//  screen immediately for just this one chip.)
// ─────────────────────────────────────────────────────────────────────────────
static void readFromSlave(byte slaveAddr, byte index)
{
  uint8_t pkt[PACKET_LEN] = {0};
  uint8_t received = Wire.requestFrom((uint8_t)slaveAddr, (uint8_t)PACKET_LEN);

  lastReadings[index].address = slaveAddr;

  if (received != PACKET_LEN)
  {
    Serial.printf("[ERROR] Addr 0x%02X: expected %d bytes, got %d — check wiring/pull-ups\n",
                  slaveAddr, PACKET_LEN, received);
    lastReadings[index].valid = false;
    return;
  }

  for (uint8_t i = 0; i < PACKET_LEN; i++)
    pkt[i] = Wire.read();

  if (!verifyChecksum(pkt))
  {
    Serial.printf("[ERROR] Addr 0x%02X: checksum mismatch — packet corrupted\n", slaveAddr);
    lastReadings[index].valid = false;
    return;
  }

  if (pkt[0] == STATUS_NOT_READY)
  {
    Serial.printf("[SLAVE 0x%02X] Waiting for first HLW8032 frame...\n", slaveAddr);
    lastReadings[index].valid = false;
    return;
  }

  if (pkt[0] != STATUS_VALID)
  {
    Serial.printf("[ERROR] Addr 0x%02X: unknown status byte: 0x%02X\n", slaveAddr, pkt[0]);
    lastReadings[index].valid = false;
    return;
  }

  float voltage = bytesToFloat(&pkt[1]);
  float current = bytesToFloat(&pkt[5]);
  float power   = voltage * current;
  bool  relayOn = (pkt[9] == RELAY_ON);

  Serial.println("──────────────────────────────");
  Serial.printf("  Chip Addr: 0x%02X\n", slaveAddr);
  Serial.printf("  Relay   : %s\n",     relayOn ? "ON" : "OFF");
  Serial.printf("  Voltage : %.2f V\n",  voltage);
  Serial.printf("  Current : %.4f A\n",  current);
  Serial.printf("  Power   : %.2f W\n",  power);
  Serial.println("──────────────────────────────");

  lastReadings[index].relayOn = relayOn;
  lastReadings[index].current = current;
  lastReadings[index].valid   = true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Render all chips' readings on the OLED at once, in the format:
//   chip# | ON/OFF | current
// Chip numbering: address 0x10 -> 1, 0x11 -> 2, etc. (address - 0x0F)
// ─────────────────────────────────────────────────────────────────────────────
void displayAllChips()
{
  display.clearDisplay();
  display.setCursor(0, 0);

  for (byte i = 0; i < totalChipsFound; i++) {
    byte chipNumber = lastReadings[i].address - 0x0F;

    if (!lastReadings[i].valid) {
      display.println(String(chipNumber) + " | --  | --");
      continue;
    }

    String stateStr = lastReadings[i].relayOn ? "ON " : "OFF";
    display.println(String(chipNumber) + " | " + stateStr + " | " +
                     String(lastReadings[i].current, 2) + "A");
  }

  display.display();




  // ─────────────────────────────────────────────────────────────────────────────
// WiFi (WiFiManager captive portal — same pattern as main.cpp)
// ─────────────────────────────────────────────────────────────────────────────
void connectWiFi() {
  wm.setTitle("ZapLink Setup");
  wm.setConfigPortalTimeout(CONFIG_PORTAL_TIMEOUT);
  wm.setCustomHeadElement(CUSTOM_PORTAL_CSS);

  bool connected = wm.autoConnect(SETUP_AP_SSID, SETUP_AP_PASSWORD);
  if (connected) {
    wifiRetryCount = 0;
    Serial.printf("[WIFI] Connected: %s  IP: %s\n",
                  WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
  } else {
    Serial.println("[WIFI] Portal timed out — rebooting...");
    delay(1000);
    ESP.restart();
  }
}

void checkWiFi() {
  if (WiFi.status() == WL_CONNECTED) { wifiRetryCount = 0; return; }

  wifiRetryCount++;
  Serial.printf("[WIFI] Disconnected. Attempt %d/%d\n", wifiRetryCount, MAX_WIFI_RETRIES);
  WiFi.reconnect();
  delay(3000);

  if (WiFi.status() == WL_CONNECTED) { wifiRetryCount = 0; return; }

  if (wifiRetryCount >= MAX_WIFI_RETRIES) {
    wifiRetryCount = 0;
    Serial.println("[WIFI] Max retries — opening config portal...");
    bool ok = wm.startConfigPortal(SETUP_AP_SSID, SETUP_AP_PASSWORD);
    if (ok) {
      initFirebase();
      setupStream();
    } else {
      Serial.println("[WIFI] Portal timed out — rebooting...");
      delay(1000);
      ESP.restart();
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Firebase setup
// ─────────────────────────────────────────────────────────────────────────────
void initFirebase() {
  fbConfig.host = FIREBASE_HOST;
  fbConfig.signer.tokens.legacy_token = FIREBASE_AUTH;
  Firebase.begin(&fbConfig, &fbAuth);
  Firebase.reconnectWiFi(true);
  fbData.setBSSLBufferSize(4096, 1024);
  streamData.setBSSLBufferSize(4096, 1024);
  Serial.println(Firebase.ready() ? "[FIREBASE] Ready" : "[FIREBASE] Not ready");
}

// I2C address <-> Firebase socket ID (decimal, e.g. 0x11 -> "socket_17")
String socketIdForAddress(byte address) {
  return "socket_" + String(address, DEC);
}

String socketPath(byte address) {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/sockets/";
  path += socketIdForAddress(address);
  return path;
}

// Creates the socket entry only if it doesn't already exist, so reboots
// don't wipe state/timer data the dashboard has set.
void ensureSocketInFirebase(byte address, byte slotIndex) {
  String path = socketPath(address);

  if (!Firebase.getJSON(fbData, path)) {
    FirebaseJson defaults;
    defaults.set("name",          "Socket " + String(slotIndex + 1));
    defaults.set("state",         "OFF");
    defaults.set("voltage",       0);
    defaults.set("current",       0);
    defaults.set("power",         0);
    defaults.set("timer_request", false);
    defaults.set("timer_minutes", 0);
    defaults.set("timer_ends_at", 0);

    if (Firebase.updateNode(fbData, path, defaults))
      Serial.printf("[FIREBASE] Created %s\n", path.c_str());
    else
      Serial.printf("[FIREBASE] Failed to create %s: %s\n", path.c_str(), fbData.errorReason().c_str());
  }
}

// Pushes one chip's latest state/current to Firebase. Also naturally
// reflects touch-sensor changes, since relayOn is read fresh each poll.
void pushSocketToFirebase(byte index) {
  if (!lastReadings[index].valid) return;

  byte addr = lastReadings[index].address;
  FirebaseJson j;
  j.set("state",   lastReadings[index].relayOn ? "ON" : "OFF");
  j.set("current", lastReadings[index].current);

  if (!Firebase.updateNode(fbData, socketPath(addr), j))
    Serial.printf("[FIREBASE] Push failed 0x%02X: %s\n", addr, fbData.errorReason().c_str());

  relayStateKnown[index] = true;
  lastRelayState[index]  = lastReadings[index].relayOn;
}

void pushEnvironmentToFirebase(float totalCurrent) {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/environment";

  FirebaseJson env;
  env.set("d_current", totalCurrent);
  Firebase.updateNode(fbData, path, env);
}

// Sends a relay ON/OFF command to a specific ATtiny. The slave's
// receiveEvent() (operational phase) captures this into
// operationalCommand — see daisy_powerIC_slave.ino loop().
void sendRelayCommand(byte address, bool turnOn) {
  Wire.beginTransmission(address);
  Wire.write(turnOn ? 0x01 : 0x00);
  byte error = Wire.endTransmission();
  if (error != 0)
    Serial.printf("[CMD] Failed to reach 0x%02X (error %d)\n", address, error);
}

int indexForAddress(byte address) {
  for (byte i = 0; i < totalChipsFound; i++)
    if (devices[i] == address) return i;
  return -1;
}

// ─────────────────────────────────────────────────────────────────────────────
// Firebase stream — catches dashboard-initiated ON/OFF and relays it down
// ─────────────────────────────────────────────────────────────────────────────
void streamCallback(MultiPathStreamData data) {
  String path  = data.dataPath;   // e.g. "/socket_17/state"
  String value = data.value;
  if (path.length() == 0) return;

  int firstSlash = path.indexOf('/', 1);
  if (firstSlash < 0) return;

  String socketId = path.substring(1, firstSlash);
  String field    = path.substring(firstSlash + 1);
  if (field != "state") return;

  int underscorePos = socketId.indexOf('_');
  if (underscorePos < 0) return;
  byte address = (byte)socketId.substring(underscorePos + 1).toInt();

  bool turnOn = (value == "ON");
  Serial.printf("[STREAM] %s -> %s (addr 0x%02X)\n", socketId.c_str(), value.c_str(), address);
  sendRelayCommand(address, turnOn);

  int idx = indexForAddress(address);
  if (idx >= 0) {
    relayStateKnown[idx] = true;
    lastRelayState[idx]  = turnOn;
  }
}

void streamTimeoutCallback(bool timeout) {
  if (timeout) Serial.println("[STREAM] Timeout — reconnecting...");
}

void setupStream() {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/sockets";

  if (!Firebase.beginMultiPathStream(streamData, path)) {
    Serial.printf("[STREAM] Failed: %s\n", streamData.errorReason().c_str());
    return;
  }
  Firebase.setMultiPathStreamCallback(streamData, streamCallback, streamTimeoutCallback);
  Serial.printf("[STREAM] Listening on %s\n", path.c_str());
}
}

// ─────────────────────────────────────────────────────────────────────────────
void setup() {
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(I2C_FREQ);
  Serial.begin(SERIAL_BAUD);
  pinMode(startPin, OUTPUT);
  digitalWrite(startPin, LOW);
  pinMode(Buzzer, OUTPUT);

  //display initialization
if(!display.begin(0x3C, true)) { // Address 0x3C, reset display
    Serial.println(F("SH1106 allocation failed"));
    for(;;); // Don't proceed, loop forever
  }

  display.clearDisplay();
  display.setTextSize(1);             // Normal 1:1 pixel scale
  display.setTextColor(SH110X_WHITE); // Draw white text
  display.setCursor(0, 0);            // Start at top-left corner
  display.println("ZAPLINK ON");
  display.display();
  delay(1000);

  updateScreen("Starting Address Assignment...");

  digitalWrite(startPin, HIGH); // Wake up the first chip
  Serial.println("ZAPLINK ON");
  Serial.println("Starting Address Assignment...");

  // ── PHASE 1: Daisy-chain address enumeration (from daisy_master.cpp, unchanged) ──
  for (byte i = 0; i < 8; i++) { // Max possible I2C addresses
    byte newAddress = 0x11 + i;

    Wire.beginTransmission(0x00); // Broadcast to whoever is "Enabled"
    delay(500);
    byte error = Wire.endTransmission();
    delay(500);
    if (error == 0){
      Wire.beginTransmission(0x00);
      Wire.write(newAddress);
      Wire.endTransmission();
    }

    if (error == 0) {
      // If error is 0, a chip acknowledged the broadcast!
      totalChipsFound++;
      Serial.print("Assigned Chip #");
      Serial.print(totalChipsFound);
      Serial.print(" to Address: 0x");
      Serial.println(newAddress, HEX);

      delay(1500); // Give the chip time to pass the torch
    } else {
      // No one answered the broadcast? We've reached the end of the chain.
      break;
    }
  }

  Serial.print("Enumeration complete. Total chips found: ");
  Serial.println(totalChipsFound);
  delay(1000);

  // I2CScanner() rebuilds devices[] / totalChipsFound from a live bus scan —
  // this becomes the authoritative list of addresses to poll for readings.
  I2CScanner();
  updateScreen("Total chips found: " + String(totalChipsFound));
  delay(1000);
  // ── WiFi + Firebase bring-up (after slaves are enumerated) ──────────────
  connectWiFi();
  initFirebase();

  for (byte i = 0; i < totalChipsFound; i++) {
    ensureSocketInFirebase(devices[i], i);
  }

  setupStream();

  // ── PHASE 2 setup: confirm each discovered slave is reachable ───────────
  Serial.println("[ESP32] Verifying discovered slaves before polling...");
  for (byte i = 0; i < totalChipsFound; i++) {
    Wire.beginTransmission(devices[i]);
    uint8_t err = Wire.endTransmission();
    if (err == 0)
      Serial.printf("[ESP32] Slave 0x%02X found! Will poll for readings.\n", devices[i]);
    else
      Serial.printf("[ESP32] Slave 0x%02X NOT responding (error %d).\n", devices[i], err);
  }
  Serial.println();
}

// ─────────────────────────────────────────────────────────────────────────────
// PHASE 2: Poll every discovered chip in turn for voltage/current/relay state,
// then display all of them on the OLED together in one pass.
// (from powerIC_master.cpp's loop(), now repeated per discovered address)
// ─────────────────────────────────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();
  if (now - lastWifiCheck >= WIFI_CHECK_INTERVAL) {
    lastWifiCheck = now;
    checkWiFi();
  }

  float totalCurrent = 0;
  for (byte i = 0; i < totalChipsFound; i++) {
    readFromSlave(devices[i], i);

    if (WiFi.status() == WL_CONNECTED && Firebase.ready()) {
      pushSocketToFirebase(i);
    }
    if (lastReadings[i].valid) totalCurrent += lastReadings[i].current;

    delay(POLL_INTERVAL_MS);
  }

  if (WiFi.status() == WL_CONNECTED && Firebase.ready()) {
    pushEnvironmentToFirebase(totalCurrent);
  }

  displayAllChips();
}
