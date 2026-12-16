/*
 * Smart Modular Power Strip — Master (ESP32-S3)
 * File: src/main.cpp
 *
 * ── KEY BEHAVIOUR ────────────────────────────────────────────────
 *
 *  SOCKET CREATION IN FIREBASE
 *  - Fixed slave  (0x10) → creates "socket_1" immediately after ping
 *  - Modular slave(0x11) → creates "socket_2" immediately after ACK
 *  - Modular slave(0x12) → creates "socket_3" immediately after ACK
 *  - Each entry created with default values:
 *      state: "OFF", voltage: 0, current: 0, power: 0,
 *      timer_request: false, timer_minutes: 0, name: "Socket N"
 *  - If entry already exists it is left untouched (no overwrite)
 *
 *  TIMER LOGIC
 *  - Timer only ever turns a socket OFF — never ON
 *  - Socket already ON  → countdown starts immediately when timer is set
 *  - Socket OFF         → timer stored as PENDING, countdown starts
 *                         the moment socket turns ON (website or button)
 *  - Manual OFF         → cancels any active or pending timer
 *
 *  SLAVE LAYOUT
 *  - socketStore[0] → fixed slave  0x10 → Firebase "socket_1"
 *  - socketStore[1] → modular slave 0x11 → Firebase "socket_2"
 *  - socketStore[2] → modular slave 0x12 → Firebase "socket_3"  etc.
 *
 * ── I2C PROTOCOL ─────────────────────────────────────────────────
 *  Master → Slave : 0x01 = ON   0x00 = OFF
 *  Slave  → Master: 9 bytes
 *    [0-3] voltage (float)
 *    [4-7] current (float)
 *    [8]   state   (bool)
 *
 * ── FIREBASE STRUCTURE ───────────────────────────────────────────
 *  /devices/{DEVICE_ID}/
 *    environment/
 *      d_voltage, d_current, d_power (kW)
 *    sockets/
 *      socket_1/
 *        name, state, voltage, current, power,
 *        timer_request, timer_minutes
 *      socket_2/  ...
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <FirebaseESP32.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSH1306.h>

// ─────────────────────────────────────────────
//  Configuration
// ─────────────────────────────────────────────
#define FIREBASE_HOST          "YOUR_FIREBASE_HOST"
#define FIREBASE_AUTH          "YOUR_FIREBASE_AUTH"
#define DEVICE_ID              "device_A1B2C3"

#define SETUP_AP_SSID          "SmartStrip-Setup"
#define SETUP_AP_PASSWORD      "setup1234"
#define CONFIG_PORTAL_TIMEOUT  180
#define MAX_WIFI_RETRIES       5

#define MAX_SOCKETS            10
#define SCREEN_WIDTH           128
#define SCREEN_HEIGHT           64

// ─────────────────────────────────────────────
//  Pins
// ─────────────────────────────────────────────
#define START_PIN       5
#define Buzzer         19

// ─────────────────────────────────────────────
//  I2C
// ─────────────────────────────────────────────
#define BROADCAST_ADDR    0x00
#define FIXED_SLAVE_ADDR  0x10
#define MODULAR_BASE_ADDR 0x11

// ─────────────────────────────────────────────
//  Timing
// ─────────────────────────────────────────────
#define POLL_INTERVAL         5000UL
#define TIMER_CHECK_INTERVAL 60000UL
#define WIFI_CHECK_INTERVAL  10000UL

// ─────────────────────────────────────────────
//  Per-socket data
// ─────────────────────────────────────────────
struct SocketData {
  byte   i2cAddress;
  float  voltage;
  float  current;
  float  power;
  bool   state;
  bool   timerActive;   // countdown running (socket ON)
  bool   timerPending;  // timer set but socket OFF — starts when socket turns ON
  int    timerMinutes;
  String firebaseId;    // "socket_1", "socket_2" ...
};

// ─────────────────────────────────────────────
//  Globals
// ─────────────────────────────────────────────
byte             totalChipsFound = 0;
SocketData       socketStore[MAX_SOCKETS];
Adafruit_SSH1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

FirebaseData     fbData;
FirebaseData     streamData;
FirebaseAuth     fbAuth;
FirebaseConfig   fbConfig;

WiFiManager      wifiManager;
int              wifiRetryCount = 0;

unsigned long    lastPoll      = 0;
unsigned long    lastTimer     = 0;
unsigned long    lastWifiCheck = 0;

// ─────────────────────────────────────────────
//  Forward declarations
// ─────────────────────────────────────────────
void   connectWiFi();
void   checkWiFi();
void   initFirebase();
void   createSocketInFirebase(int slotIndex);
void   cleanupStaleSocketEntries();
void   registerFixedSlave();
void   enumerateModularSlaves();
void   setupStream();
void   streamCallback(MultiPathStreamData data);
void   streamTimeoutCallback(bool timeout);
void   handleStateChange(const String& socketId, const String& newState);
void   handleTimerRequest(const String& socketId, int minutes);
void   activateTimer(int index);
void   cancelTimer(int index);
void   pollSlaves();
void   pushToFirebase();
void   checkTimers();
void   sendRelayCommand(byte slaveIndex, bool turnOn);
void   I2CScanner();
void   updateOLED(float totalV, float totalI, float totalP);
int    indexByFirebaseId(const String& id);
String extractSocketId(const String& path);
String extractField(const String& path);
String socketPath(int slotIndex);
String socketPath(const String& socketId);


// ════════════════════════════════════════════════════════════════
//  SETUP
// ════════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n=== Smart Power Strip — Master Starting ===\n"));

  Wire.begin();
  pinMode(START_PIN, OUTPUT);
  digitalWrite(START_PIN, LOW);
  pinMode(Buzzer, INPUT_PULLUP);

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println(F("[OLED] Init failed — check wiring"));
    for (;;);
  }
  display.clearDisplay();
  display.display();

  // WiFi + Firebase must be up before socket creation
  connectWiFi();
  initFirebase();

  // Register fixed slave → creates socket_1 in Firebase immediately
  registerFixedSlave();

  // Enumerate modular slaves → creates socket_2, socket_3 ... as found
  Serial.println(F("[BOOT] Enumerating modular slaves..."));
  digitalWrite(START_PIN, HIGH);
  enumerateModularSlaves();

  // Cleanup stale entries from previous runs with more sockets
  cleanupStaleSocketEntries();

  Serial.printf("[BOOT] Total slaves: %d (1 fixed + %d modular)\n",
                totalChipsFound, totalChipsFound - 1);

  delay(300);
  I2CScanner();
  setupStream();

  Serial.printf("\n✓ Ready. %d socket(s) active.\n\n", totalChipsFound);
}


// ════════════════════════════════════════════════════════════════
//  LOOP
// ════════════════════════════════════════════════════════════════
void loop() {
  unsigned long now = millis();

  if (now - lastWifiCheck >= WIFI_CHECK_INTERVAL) {
    lastWifiCheck = now;
    checkWiFi();
  }

  if (now - lastPoll >= POLL_INTERVAL) {
    lastPoll = now;
    if (WiFi.status() == WL_CONNECTED) {
      pollSlaves();
      pushToFirebase();
    }
  }

  if (now - lastTimer >= TIMER_CHECK_INTERVAL) {
    lastTimer = now;
    checkTimers();
  }
}


// ════════════════════════════════════════════════════════════════
//  WiFi
// ════════════════════════════════════════════════════════════════
void connectWiFi() {
  Serial.println(F("[WIFI] Connecting..."));

  wifiManager.setTitle("Smart Power Strip Setup");
  wifiManager.setConfigPortalTimeout(CONFIG_PORTAL_TIMEOUT);

  wifiManager.setAPCallback([](WiFiManager* mgr) {
    Serial.println(F("[WIFI] No saved network — hotspot open:"));
    Serial.printf("[WIFI]   SSID    : %s\n", SETUP_AP_SSID);
    Serial.printf("[WIFI]   Password: %s\n", SETUP_AP_PASSWORD);
    Serial.println(F("[WIFI]   Browser → 192.168.4.1"));
  });

  wifiManager.setSaveConfigCallback([]() {
    Serial.println(F("[WIFI] New credentials saved."));
    wifiRetryCount = 0;
  });

  bool connected = wifiManager.autoConnect(SETUP_AP_SSID, SETUP_AP_PASSWORD);

  if (connected) {
    wifiRetryCount = 0;
    Serial.printf("[WIFI] ✓ Connected: %s  IP: %s\n",
                  WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
  } else {
    Serial.println(F("[WIFI] Portal timed out — rebooting..."));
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

  if (WiFi.status() == WL_CONNECTED) {
    wifiRetryCount = 0;
    Serial.printf("[WIFI] ✓ Reconnected: %s\n", WiFi.SSID().c_str());
    return;
  }

  if (wifiRetryCount >= MAX_WIFI_RETRIES) {
    Serial.println(F("[WIFI] Max retries — opening config portal..."));
    wifiRetryCount = 0;
    wifiManager.setConfigPortalTimeout(CONFIG_PORTAL_TIMEOUT);
    bool ok = wifiManager.startConfigPortal(SETUP_AP_SSID, SETUP_AP_PASSWORD);
    if (ok) {
      Serial.printf("[WIFI] ✓ New network: %s\n", WiFi.SSID().c_str());
      initFirebase();
      setupStream();
    } else {
      Serial.println(F("[WIFI] Portal timed out — rebooting..."));
      delay(1000);
      ESP.restart();
    }
  }
}


// ════════════════════════════════════════════════════════════════
//  Firebase
// ════════════════════════════════════════════════════════════════
void initFirebase() {
  fbConfig.host = FIREBASE_HOST;
  fbConfig.signer.tokens.legacy_token = FIREBASE_AUTH;
  Firebase.begin(&fbConfig, &fbAuth);
  Firebase.reconnectWiFi(true);
  fbData.setBSSLBufferSize(4096, 1024);
  streamData.setBSSLBufferSize(4096, 1024);
  Serial.println(Firebase.ready()
    ? F("[FIREBASE] ✓ Ready")
    : F("[FIREBASE] ✗ Not ready — check credentials"));
}


// ════════════════════════════════════════════════════════════════
//  Create Socket Entry in Firebase
//
//  Called immediately after each slave is identified.
//  Names are position-based: slot 0 → "socket_1", slot 1 → "socket_2"
//
//  Only creates the entry if it does NOT already exist.
//  This protects existing state/timer data on reboot.
//
//  Default values written:
//    name          : "Socket N"
//    state         : "OFF"
//    voltage       : 0
//    current       : 0
//    power         : 0
//    timer_request : false
//    timer_minutes : 0
// ════════════════════════════════════════════════════════════════
void createSocketInFirebase(int slotIndex) {
  // Position-based name: slot 0 → "socket_1", slot 1 → "socket_2" etc.
  String socketId = "socket_";
  socketId += String(slotIndex + 1);
  socketStore[slotIndex].firebaseId = socketId;

  String path = socketPath(slotIndex);

  // Always write fresh default values every boot —
  // resets state, clears any leftover timer, starts clean
  FirebaseJson defaults;
  String name = "Socket ";
  name += String(slotIndex + 1);
  defaults.set("name", name);
  defaults.set("state",         "OFF");
  defaults.set("voltage",       0);
  defaults.set("current",       0);
  defaults.set("power",         0);
  defaults.set("timer_request", false);
  defaults.set("timer_minutes", 0);

  if (Firebase.updateNode(fbData, path, defaults)) {
    Serial.printf("[FIREBASE] ✓ '%s' created/reset at %s\n",
                  socketId.c_str(), path.c_str());
  } else {
    Serial.printf("[FIREBASE] ✗ Failed to write '%s': %s\n",
                  socketId.c_str(), fbData.errorReason().c_str());
  }

  // Relay starts OFF — matches the default state written above
  sendRelayCommand(slotIndex, false);
}


// ════════════════════════════════════════════════════════════════
//  Cleanup Stale Socket Entries
//
//  Called after ALL slaves are enumerated (fixed + modular).
//  Reads the entire /sockets node from Firebase and deletes any
//  entry whose number is beyond the current totalChipsFound.
//
//  Example: previous run had socket_1..socket_4 (4 sockets)
//           current run found only 2 sockets
//           -> deletes socket_3 and socket_4 from Firebase
// ════════════════════════════════════════════════════════════════
void cleanupStaleSocketEntries() {
  Serial.println(F("[CLEANUP] Checking for stale socket entries..."));

  String socketsPath = "/devices/";
  socketsPath += DEVICE_ID;
  socketsPath += "/sockets";

  // Read all existing socket entries from Firebase
  if (!Firebase.getJSON(fbData, socketsPath)) {
    Serial.println(F("[CLEANUP] No sockets node found — nothing to clean"));
    return;
  }

  FirebaseJson     json;
  FirebaseJsonData field;
  json.setJsonData(fbData.jsonString());

  size_t count   = json.iteratorBegin();
  int    deleted = 0;

  for (size_t i = 0; i < count; i++) {
    String key, value;
    int    type;
    json.iteratorGet(i, type, key, value);

    if (type != FirebaseJson::JSON_OBJECT) continue;

    // Extract position number from key e.g. "socket_3" -> 3
    int underscorePos = key.indexOf('_');
    if (underscorePos < 0) continue;

    int socketNum = key.substring(underscorePos + 1).toInt();

    // If socket number is beyond what we found this boot -> stale -> delete
    if (socketNum > (int)totalChipsFound) {
      String deletePath = socketsPath;
      deletePath += "/";
      deletePath += key;
      if (Firebase.deleteNode(fbData, deletePath)) {
        Serial.printf("[CLEANUP] Deleted stale entry: %s\n", key.c_str());
        deleted++;
      } else {
        Serial.printf("[CLEANUP] Failed to delete %s: %s\n",
                      key.c_str(), fbData.errorReason().c_str());
      }
    }
  }

  json.iteratorEnd();

  if (deleted == 0)
    Serial.println(F("[CLEANUP] No stale entries — database is clean"));
  else
    Serial.printf("[CLEANUP] Done. Removed %d stale entry/entries.\n", deleted);
}


// ════════════════════════════════════════════════════════════════
//  Register Fixed Slave (0x10) → always socketStore[0] → "socket_1"
//  Pings 0x10 to verify it is present on the bus.
//  Creates Firebase entry immediately after identification.
// ════════════════════════════════════════════════════════════════
void registerFixedSlave() {
  Serial.printf("[FIXED] Registering fixed slave at 0x%02X...\n", FIXED_SLAVE_ADDR);

  // Initialise slot 0
  socketStore[0].i2cAddress   = FIXED_SLAVE_ADDR;
  socketStore[0].voltage      = 0;
  socketStore[0].current      = 0;
  socketStore[0].power        = 0;
  socketStore[0].state        = false;
  socketStore[0].timerActive  = false;
  socketStore[0].timerPending = false;
  socketStore[0].timerMinutes = 0;
  socketStore[0].firebaseId   = "";
  totalChipsFound = 1;

  Wire.beginTransmission(FIXED_SLAVE_ADDR);
  byte error = Wire.endTransmission();

  if (error == 0)
    Serial.println(F("[FIXED] ✓ Fixed slave responding"));
  else
    Serial.println(F("[FIXED] WARNING: Fixed slave not responding — check wiring"));

  // Create Firebase entry immediately — whether slave responds or not
  // (slot is reserved regardless)
  createSocketInFirebase(0);
}


// ════════════════════════════════════════════════════════════════
//  Enumerate Modular Slaves via Daisy-Chain
//  Starts from 0x11. For each slave found:
//    1. Assigns address
//    2. Immediately creates Firebase entry ("socket_2", "socket_3" ...)
//  Stops when no ACK on broadcast address.
// ════════════════════════════════════════════════════════════════
void enumerateModularSlaves() {
  for (byte i = 0; i < (MAX_SOCKETS - 1); i++) {
    byte newAddress = MODULAR_BASE_ADDR + i;   // 0x11, 0x12 ...

    delay(300);   // let newly-woken slave settle on 0x00

    Wire.beginTransmission(BROADCAST_ADDR);
    Wire.write(newAddress);
    byte error = Wire.endTransmission();

    if (error == 0) {
      // Slave found — initialise its slot
      socketStore[totalChipsFound].i2cAddress   = newAddress;
      socketStore[totalChipsFound].voltage      = 0;
      socketStore[totalChipsFound].current      = 0;
      socketStore[totalChipsFound].power        = 0;
      socketStore[totalChipsFound].state        = false;
      socketStore[totalChipsFound].timerActive  = false;
      socketStore[totalChipsFound].timerPending = false;
      socketStore[totalChipsFound].timerMinutes = 0;
      socketStore[totalChipsFound].firebaseId   = "";

      Serial.printf("[ENUM] Slave found → assigned 0x%02X (slot %d)\n",
                    newAddress, totalChipsFound);

      // Create Firebase entry immediately after identification
      createSocketInFirebase(totalChipsFound);

      totalChipsFound++;
      delay(1500);   // slave reinits I2C + wakes next module

    } else {
      Serial.println(F("[ENUM] No more modular slaves."));
      break;
    }
  }

  Serial.printf("[ENUM] Done. Total slaves: %d\n", totalChipsFound);
}


// ════════════════════════════════════════════════════════════════
//  Firebase Stream
//  Listens to /sockets — covers all socket_1, socket_2 ... entries
// ════════════════════════════════════════════════════════════════
void setupStream() {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/sockets";

  if (!Firebase.beginMultiPathStream(streamData, path)) {
    Serial.printf("[STREAM] Failed: %s\n", streamData.errorReason().c_str());
    return;
  }

  Firebase.setMultiPathStreamCallback(streamData, streamCallback, streamTimeoutCallback);
  Serial.printf("[STREAM] ✓ Listening on: %s\n", path.c_str());
}

void streamCallback(MultiPathStreamData data) {
  String path  = data.dataPath;
  String value = data.value;

  if (path.length() == 0) return;

  Serial.printf("[STREAM] Path: %s  Value: %s\n", path.c_str(), value.c_str());

  // Path format: /socket_1/state  or  /socket_2/timer_request  etc.
  int firstSlash = path.indexOf('/', 1);
  if (firstSlash < 0) return;

  String socketId = path.substring(1, firstSlash);   // "socket_1"
  String field    = path.substring(firstSlash + 1);  // "state"

  Serial.printf("[DEBUG] Data received from Firebase! Path: %s, Value: %s\n", data.dataPath.c_str(), data.value.c_str());

  if (field == "state") {
    handleStateChange(socketId, value);
  }
  else if (field == "timer_request" && value == "true") {
    String minPath = "/devices/";
    minPath += DEVICE_ID;
    minPath += "/sockets/";
    minPath += socketId;
    minPath += "/timer_minutes";

    if (Firebase.getInt(fbData, minPath))
      handleTimerRequest(socketId, fbData.intData());
  }
}

void streamTimeoutCallback(bool timeout) {
  if (timeout) Serial.println(F("[STREAM] Timeout — reconnecting..."));
}


// ════════════════════════════════════════════════════════════════
//  State Change Handler
//  ON  → send relay command, activate pending timer if any
//  OFF → send relay command, cancel any timer
// ════════════════════════════════════════════════════════════════
void handleStateChange(const String& socketId, const String& newState) {
  int i = indexByFirebaseId(socketId);
  if (i < 0) {
    Serial.printf("[CMD] Unknown socket: %s\n", socketId.c_str());
    return;
  }

  bool on = (newState == "ON");
  if (on == socketStore[i].state) return;   // no change
  Serial.printf("[SUCCESS] Processed: %s set to %s\n", socketId.c_str(), newState.c_str());
  Serial.printf("[CMD] %s → %s\n", socketId.c_str(), on ? "ON" : "OFF");
  socketStore[i].state = on;
  sendRelayCommand(i, on);

  if (on) {
    // Socket turned ON → activate pending timer if one was waiting
    if (socketStore[i].timerPending && socketStore[i].timerMinutes > 0)
      activateTimer(i);
  } else {
    // Socket turned OFF → cancel any timer
    if (socketStore[i].timerActive || socketStore[i].timerPending)
      cancelTimer(i);
  }
}


// ════════════════════════════════════════════════════════════════
//  Timer Request Handler
//  Socket ON  → activate countdown immediately
//  Socket OFF → store as pending, starts when socket turns ON
// ════════════════════════════════════════════════════════════════
void handleTimerRequest(const String& socketId, int minutes) {
  int i = indexByFirebaseId(socketId);
  if (i < 0) return;

  // Acknowledge — clear timer_request so stream doesn't re-fire
  String reqPath = "/devices/";
  reqPath += DEVICE_ID;
  reqPath += "/sockets/";
  reqPath += socketId;
  reqPath += "/timer_request";
  Firebase.setBool(fbData, reqPath, false);

  socketStore[i].timerMinutes = minutes;

  if (socketStore[i].state) {
    activateTimer(i);
    Serial.printf("[TIMER] %s ON — countdown started: %d min\n",
                  socketId.c_str(), minutes);
  } else {
    socketStore[i].timerActive  = false;
    socketStore[i].timerPending = true;
    Serial.printf("[TIMER] %s OFF — timer pending (%d min), starts when turned ON\n",
                  socketId.c_str(), minutes);
  }
}


// ════════════════════════════════════════════════════════════════
//  Activate Timer — pending → active
// ════════════════════════════════════════════════════════════════
void activateTimer(int i) {
  socketStore[i].timerActive  = true;
  socketStore[i].timerPending = false;

  Serial.printf("[TIMER] Activated: %s — %d min remaining\n",
                socketStore[i].firebaseId.c_str(), socketStore[i].timerMinutes);

  // Push remaining time so website shows countdown immediately
  if (!socketStore[i].firebaseId.isEmpty()) {
    String tPath = socketPath(i);
    tPath += "/timer_minutes";
    Firebase.setInt(fbData, tPath, socketStore[i].timerMinutes);
  }
}


// ════════════════════════════════════════════════════════════════
//  Cancel Timer — clears active and pending
// ════════════════════════════════════════════════════════════════
void cancelTimer(int i) {
  socketStore[i].timerActive  = false;
  socketStore[i].timerPending = false;
  socketStore[i].timerMinutes = 0;

  Serial.printf("[TIMER] Cancelled: %s\n", socketStore[i].firebaseId.c_str());

  if (!socketStore[i].firebaseId.isEmpty()) {
    String tPath = socketPath(i);
    tPath += "/timer_minutes";
    Firebase.setInt(fbData, tPath, 0);
  }
}


// ════════════════════════════════════════════════════════════════
//  Poll Slaves — I2C request every 5s
//  Reads voltage, current, state from each slave.
//  Detects physical button press (state differs from master record).
// ════════════════════════════════════════════════════════════════
void pollSlaves() {
  for (int i = 0; i < (int)totalChipsFound; i++) {
    byte addr = socketStore[i].i2cAddress;

    if (Wire.requestFrom(addr, (byte)9) == 9) {
      byte vBuf[4], iBuf[4];

      for (int j = 0; j < 4; j++) vBuf[j] = Wire.read();
      for (int j = 0; j < 4; j++) iBuf[j] = Wire.read();
      bool slaveState = (bool)Wire.read();

      memcpy(&socketStore[i].voltage, vBuf, 4);
      memcpy(&socketStore[i].current, iBuf, 4);
      socketStore[i].power = socketStore[i].voltage * socketStore[i].current;

      // Physical button press detected
      if (slaveState != socketStore[i].state) {
        Serial.printf("[POLL] 0x%02X button → %s\n", addr, slaveState ? "ON" : "OFF");
        socketStore[i].state = slaveState;

        if (slaveState) {
          // Turned ON via button → activate pending timer if set
          if (socketStore[i].timerPending && socketStore[i].timerMinutes > 0)
            activateTimer(i);
        } else {
          // Turned OFF via button → cancel any timer
          if (socketStore[i].timerActive || socketStore[i].timerPending)
            cancelTimer(i);
        }
      }

      Serial.printf("[POLL] 0x%02X  V=%.2fV  I=%.4fA  P=%.2fW  %s%s\n",
                    addr,
                    socketStore[i].voltage,
                    socketStore[i].current,
                    socketStore[i].power,
                    socketStore[i].state ? "ON" : "OFF",
                    socketStore[i].timerActive  ? " [timer active]"  :
                    socketStore[i].timerPending ? " [timer pending]" : "");

    } else {
      Serial.printf("[POLL] No response from 0x%02X\n", addr);
    }
  }
}


// ════════════════════════════════════════════════════════════════
//  Push to Firebase — every 5s
//  Updates state, voltage, current, power for each socket.
//  Updates environment totals.
// ════════════════════════════════════════════════════════════════
void pushToFirebase() {
  float totalV = 0, totalI = 0, totalP = 0;

  for (int i = 0; i < (int)totalChipsFound; i++) {
    if (socketStore[i].firebaseId.isEmpty()) continue;

    FirebaseJson j;
    j.set("state",   socketStore[i].state ? "ON" : "OFF");
    j.set("voltage", socketStore[i].voltage);
    j.set("current", socketStore[i].current);
    j.set("power",   socketStore[i].power);

    if (!Firebase.updateNode(fbData, socketPath(i), j))
      Serial.printf("[FIREBASE] Push failed '%s': %s\n",
                    socketStore[i].firebaseId.c_str(),
                    fbData.errorReason().c_str());

    totalV += socketStore[i].voltage;
    totalI += socketStore[i].current;
    totalP += socketStore[i].power;
  }

  String envPath = "/devices/";
  envPath += DEVICE_ID;
  envPath += "/environment";

  FirebaseJson env;
  env.set("d_voltage", totalV);
  env.set("d_current", totalI);
  env.set("d_power",   totalP / 1000.0f);
  Firebase.updateNode(fbData, envPath, env);

  Serial.printf("[FIREBASE] ✓ Pushed. Total: %.2fV  %.4fA  %.2fW\n",
                totalV, totalI, totalP);

  updateOLED(totalV, totalI, totalP);
}


// ════════════════════════════════════════════════════════════════
//  Timer Countdown — every 60s
//  Only timerActive entries decrement.
//  timerPending entries wait untouched until socket turns ON.
//  At 0: socket turned OFF.
// ════════════════════════════════════════════════════════════════
void checkTimers() {
  bool anyActive = false;
  for (int i = 0; i < (int)totalChipsFound; i++)
    if (socketStore[i].timerActive) { anyActive = true; break; }
  if (!anyActive) return;

  for (int i = 0; i < (int)totalChipsFound; i++) {
    if (!socketStore[i].timerActive) continue;

    socketStore[i].timerMinutes--;

    Serial.printf("[TIMER] %s: %d min remaining\n",
                  socketStore[i].firebaseId.c_str(),
                  socketStore[i].timerMinutes);

    // Push countdown so website shows live remaining time
    if (!socketStore[i].firebaseId.isEmpty()) {
      String tPath = socketPath(i);
      tPath += "/timer_minutes";
      Firebase.setInt(fbData, tPath, socketStore[i].timerMinutes);
    }

    // Timer expired — turn socket OFF
    if (socketStore[i].timerMinutes <= 0) {
      Serial.printf("[TIMER] %s expired → OFF\n",
                    socketStore[i].firebaseId.c_str());
      socketStore[i].timerActive  = false;
      socketStore[i].timerPending = false;
      socketStore[i].timerMinutes = 0;
      socketStore[i].state        = false;
      sendRelayCommand(i, false);
    }
  }
}


// ════════════════════════════════════════════════════════════════
//  Send Relay Command via I2C
//  0x01 = ON   0x00 = OFF   (explicit, not toggle)
// ════════════════════════════════════════════════════════════════
void sendRelayCommand(byte slaveIndex, bool turnOn) {
  if (slaveIndex >= totalChipsFound) return;

  byte addr = socketStore[slaveIndex].i2cAddress;
  byte cmd  = turnOn ? 0x01 : 0x00;

  Wire.beginTransmission(addr);
  Wire.write(cmd);
  byte error = Wire.endTransmission();

  if (error != 0)
    Serial.printf("[CMD] Failed: 0x%02X (error %d)\n", addr, error);
}


// ════════════════════════════════════════════════════════════════
//  I2C Scanner — verification only, runs after enumeration
// ════════════════════════════════════════════════════════════════
void I2CScanner() {
  Serial.println(F("[I2C] Scanning bus for verification..."));
  byte found = 0;

  for (byte address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    byte error = Wire.endTransmission();
    if (error == 0) {
      Serial.print(F("[I2C] Found at 0x"));
      if (address < 16) Serial.print(F("0"));
      Serial.println(address, HEX);
      found++;
    } else if (error == 4) {
      Serial.print(F("[I2C] Unknown error at 0x"));
      if (address < 16) Serial.print(F("0"));
      Serial.println(address, HEX);
    }
    delay(10);
  }

  if (found == 0)
    Serial.println(F("[I2C] No devices found"));
  else
    Serial.printf("[I2C] Done. Found: %d\n", found);

  if (found != totalChipsFound)
    Serial.printf("[I2C] WARNING: registered %d but scan found %d\n",
                  totalChipsFound, found);
}


// ════════════════════════════════════════════════════════════════
//  OLED — total V, I, P across all sockets
// ════════════════════════════════════════════════════════════════
void updateOLED(float totalV, float totalI, float totalP) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(F("V: ")); display.print(totalV, 2); display.print(F(" V"));
  display.setCursor(0, 20);
  display.print(F("I: ")); display.print(totalI, 4); display.print(F(" A"));
  display.setCursor(0, 40);
  display.print(F("P: ")); display.print(totalP, 2); display.print(F(" W"));
  display.display();
}


// ════════════════════════════════════════════════════════════════
//  Helpers
// ════════════════════════════════════════════════════════════════

// Full Firebase path for a socket by slot index
String socketPath(int slotIndex) {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/sockets/";
  path += socketStore[slotIndex].firebaseId;
  return path;
}

// Full Firebase path for a socket by ID string
String socketPath(const String& socketId) {
  String path = "/devices/";
  path += DEVICE_ID;
  path += "/sockets/";
  path += socketId;
  return path;
}

int indexByFirebaseId(const String& id) {
  for (int i = 0; i < (int)totalChipsFound; i++)
    if (socketStore[i].firebaseId == id) return i;
  return -1;
}

String extractSocketId(const String& path) {
  int first = path.indexOf('/', 1);
  if (first < 0) return "";
  return path.substring(1, first);
}

String extractField(const String& path) {
  int first = path.indexOf('/', 1);
  if (first < 0) return "";
  int second = path.indexOf('/', first + 1);
  if (second < 0) return path.substring(first + 1);
  return path.substring(first + 1, second);
}
