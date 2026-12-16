























/*
 * ============================================================================
 * SMART MODULAR POWER STRIP - ESP32 + ATtiny814 I2C DAISY CHAIN
 * ============================================================================
 * 
 * This code connects an ESP32 to Firebase and controls multiple ATtiny814
 * microcontrollers via I2C in a daisy chain configuration.
 * 
 * Architecture:
 * - Main ESP32 (Device Controller)
 * - Multiple ATtiny814 units (Socket Controllers)
 * - Connected via I2C bus (SCL/SDA)
 * - Socket ID = I2C Address (e.g., 0x08, 0x09, 0x0A, etc.)
 * 
 * Features:
 * - I2C bus scanning for connected ATtiny814 units
 * - Sends ON/OFF commands to sockets via I2C
 * - Reads current/power from each socket (if ATtiny814 supports it)
 * - Real-time Firebase synchronization
 * - Timer-based auto-shutdown
 * - Error handling & reconnection logic
 * 
 * ============================================================================
 */

#include <WiFi.h>
#include <FirebaseESP32.h>
#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// ============================================================================
// CONFIGURATION - MODIFY THESE FOR YOUR SETUP
// ============================================================================

// WiFi Credentials
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// Firebase Configuration
#define FIREBASE_HOST "smart-power-strip-86a22-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_AUTH "YOUR_FIREBASE_SECRET_KEY"
#define DEVICE_ID "device_A1B2C3"  // Hardcoded device ID for this ESP32

// I2C Configuration
#define I2C_SDA_PIN 21    // ESP32 GPIO 21 (I2C SDA)
#define I2C_SCL_PIN 22    // ESP32 GPIO 22 (I2C SCL)
#define I2C_FREQUENCY 100000  // 100kHz I2C speed

// Temperature Sensor (DS18B20)
#define TEMP_SENSOR_PIN 4     // DS18B20 OneWire pin

// I2C Address Range for ATtiny814 sockets
#define I2C_ADDR_START 0x08   // First socket address
#define I2C_ADDR_END 0x20     // Last address to scan (adjust based on your setup)

// Update intervals (milliseconds)
#define TELEMETRY_UPDATE_INTERVAL 5000  // Update sensor data every 5 seconds
#define TIMER_CHECK_INTERVAL 60000      // Check timers every 1 minute
#define I2C_SCAN_INTERVAL 30000         // Rescan I2C bus every 30 seconds

// ============================================================================
// I2C COMMAND PROTOCOL (must match ATtiny814 firmware)
// ============================================================================
// These commands are sent to ATtiny814 via I2C
#define CMD_TURN_ON 0x01      // Turn socket ON
#define CMD_TURN_OFF 0x02     // Turn socket OFF
#define CMD_READ_STATE 0x03   // Read current socket state
#define CMD_READ_CURRENT 0x04 // Read current draw from socket
#define CMD_READ_POWER 0x05   // Read power consumption
#define CMD_PING 0xFF         // Check if device responds (heartbeat)

// Response codes from ATtiny814
#define RESP_ACK 0xAA         // Acknowledgment
#define RESP_NACK 0xEE        // Not acknowledged
#define RESP_OK 0x00          // Success

// ============================================================================
// GLOBAL VARIABLES
// ============================================================================

FirebaseData firebaseData;
OneWire oneWire(TEMP_SENSOR_PIN);
DallasTemperature tempSensor(&oneWire);

// Socket tracking - key is I2C address (converted to String)
// Structure: { "0x08": {state, current, power, timer}, ... }
struct SocketData {
  bool state;           // ON/OFF
  float current;        // Current in Amperes
  float power;          // Power in Watts
  int timerMinutes;     // Remaining timer minutes
  bool timerActive;     // Is timer running
  unsigned long timerStartTime;
};

Map<String, SocketData> sockets;  // Map of address → socket data
std::vector<uint8_t> detectedAddresses;  // List of detected I2C addresses

// Telemetry tracking
unsigned long lastTelemetryUpdate = 0;
unsigned long lastTimerCheck = 0;
unsigned long lastI2CScan = 0;
float totalCurrent = 0;
float totalPower = 0;
float temperature = 0;

// Connection status
bool firebaseConnected = false;
bool i2cInitialized = false;

// ============================================================================
// SETUP
// ============================================================================

void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("\n\n=== Smart Power Strip (I2C + ATtiny814) - Starting ===\n");

  // Initialize I2C bus
  initializeI2C();

  // Initialize temperature sensor
  tempSensor.begin();

  // Connect to WiFi
  connectToWiFi();

  // Initialize Firebase
  Firebase.begin(FIREBASE_HOST, FIREBASE_AUTH);
  Firebase.reconnectWiFi(true);

  // Set up listeners for socket state changes
  setupSocketListeners();

  // Scan I2C bus to detect all connected ATtiny814 units
  scanI2CBus();

  Serial.println("✓ Initialization complete. Listening for Firebase updates...\n");
}

// ============================================================================
// MAIN LOOP
// ============================================================================

void loop() {
  // Check WiFi connection
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("⚠ WiFi disconnected. Attempting reconnection...");
    connectToWiFi();
  }

  // Rescan I2C bus periodically (detect new/removed sockets)
  if (millis() - lastI2CScan > I2C_SCAN_INTERVAL) {
    scanI2CBus();
    lastI2CScan = millis();
  }

  // Update telemetry periodically
  if (millis() - lastTelemetryUpdate > TELEMETRY_UPDATE_INTERVAL) {
    updateTelemetry();
    lastTelemetryUpdate = millis();
  }

  // Check and decrement active timers
  if (millis() - lastTimerCheck > TIMER_CHECK_INTERVAL) {
    checkAndUpdateTimers();
    lastTimerCheck = millis();
  }

  // Process Firebase stream callbacks
  delay(100);
}

// ============================================================================
// I2C INITIALIZATION
// ============================================================================

void initializeI2C() {
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(I2C_FREQUENCY);
  i2cInitialized = true;
  
  Serial.println("✓ I2C bus initialized");
  Serial.print("   SDA: GPIO ");
  Serial.print(I2C_SDA_PIN);
  Serial.print(" | SCL: GPIO ");
  Serial.print(I2C_SCL_PIN);
  Serial.println();
}

// ============================================================================
// I2C BUS SCANNING
// ============================================================================

void scanI2CBus() {
  /*
   * Scan I2C bus for connected ATtiny814 units
   * Store detected addresses for later control
   */
  
  Serial.println("\n--- I2C Bus Scan ---");
  detectedAddresses.clear();
  
  byte error;
  for (uint8_t address = I2C_ADDR_START; address <= I2C_ADDR_END; address++) {
    Wire.beginTransmission(address);
    error = Wire.endTransmission();
    
    if (error == 0) {
      // Device found!
      detectedAddresses.push_back(address);
      String addrStr = addressToString(address);
      
      Serial.print("✓ Socket detected at 0x");
      Serial.println(address, HEX);
      
      // Initialize socket data if not already exists
      if (sockets.find(addrStr) == sockets.end()) {
        sockets[addrStr] = {false, 0, 0, 0, false, 0};
      }
    }
  }
  
  Serial.print("Total sockets found: ");
  Serial.println(detectedAddresses.size());
}

// ============================================================================
// I2C COMMAND FUNCTIONS
// ============================================================================

bool i2cSendCommand(uint8_t address, uint8_t command, uint8_t *data = nullptr, int dataLen = 0) {
  /*
   * Send a command to an ATtiny814 socket via I2C
   * Returns true if successful, false otherwise
   */
  
  Wire.beginTransmission(address);
  Wire.write(command);
  
  if (data && dataLen > 0) {
    Wire.write(data, dataLen);
  }
  
  byte error = Wire.endTransmission();
  
  if (error != 0) {
    Serial.print("✗ I2C error sending to 0x");
    Serial.print(address, HEX);
    Serial.print(": ");
    Serial.println(error);
    return false;
  }
  
  return true;
}

bool i2cReadResponse(uint8_t address, uint8_t *buffer, int bytesToRead) {
  /*
   * Read response from ATtiny814 after command
   */
  
  int bytesRead = Wire.requestFrom(address, bytesToRead);
  
  if (bytesRead != bytesToRead) {
    Serial.print("✗ I2C read incomplete from 0x");
    Serial.println(address, HEX);
    return false;
  }
  
  for (int i = 0; i < bytesToRead; i++) {
    if (Wire.available()) {
      buffer[i] = Wire.read();
    }
  }
  
  return true;
}

// ============================================================================
// SOCKET CONTROL FUNCTIONS
// ============================================================================

void toggleSocketState(uint8_t address, bool turnOn) {
  /*
   * Send ON/OFF command to a socket (ATtiny814)
   */
  
  uint8_t command = turnOn ? CMD_TURN_ON : CMD_TURN_OFF;
  String addrStr = addressToString(address);
  
  if (i2cSendCommand(address, command)) {
    // Update local state
    if (sockets.find(addrStr) != sockets.end()) {
      sockets[addrStr].state = turnOn;
      
      Serial.print("✓ Socket 0x");
      Serial.print(address, HEX);
      Serial.print(" set to: ");
      Serial.println(turnOn ? "ON" : "OFF");
      
      // If turning OFF, clear timer
      if (!turnOn) {
        sockets[addrStr].timerActive = false;
        sockets[addrStr].timerMinutes = 0;
      }
      
      // Update Firebase
      updateFirebaseSocketData(address);
    }
  } else {
    Serial.print("✗ Failed to toggle socket 0x");
    Serial.println(address, HEX);
  }
}

void readSocketState(uint8_t address) {
  /*
   * Read current state from a socket
   */
  
  if (!i2cSendCommand(address, CMD_READ_STATE)) {
    return;
  }
  
  delay(10);  // Wait for ATtiny814 to prepare response
  
  uint8_t response[1];
  if (i2cReadResponse(address, response, 1)) {
    String addrStr = addressToString(address);
    if (sockets.find(addrStr) != sockets.end()) {
      sockets[addrStr].state = (response[0] == 0x01);
    }
  }
}

void readSocketCurrent(uint8_t address) {
  /*
   * Read current draw from a socket
   * ATtiny814 responds with 2 bytes: [MSB, LSB] representing current * 100
   * E.g., response = 0x03, 0x20 → 800 = 8.00A
   */
  
  if (!i2cSendCommand(address, CMD_READ_CURRENT)) {
    return;
  }
  
  delay(10);
  
  uint8_t response[2] = {0, 0};
  if (i2cReadResponse(address, response, 2)) {
    String addrStr = addressToString(address);
    if (sockets.find(addrStr) != sockets.end()) {
      uint16_t rawCurrent = (response[0] << 8) | response[1];
      sockets[addrStr].current = rawCurrent / 100.0f;  // Convert to Amperes
    }
  }
}

void readSocketPower(uint8_t address) {
  /*
   * Read power consumption from a socket
   * ATtiny814 responds with 2 bytes: [MSB, LSB] representing power in watts
   */
  
  if (!i2cSendCommand(address, CMD_READ_POWER)) {
    return;
  }
  
  delay(10);
  
  uint8_t response[2] = {0, 0};
  if (i2cReadResponse(address, response, 2)) {
    String addrStr = addressToString(address);
    if (sockets.find(addrStr) != sockets.end()) {
      uint16_t rawPower = (response[0] << 8) | response[1];
      sockets[addrStr].power = rawPower / 1.0f;  // Power in Watts
    }
  }
}

bool i2cPingSocket(uint8_t address) {
  /*
   * Ping a socket to check if it's still connected
   */
  
  if (!i2cSendCommand(address, CMD_PING)) {
    return false;
  }
  
  delay(5);
  
  uint8_t response[1];
  if (i2cReadResponse(address, response, 1)) {
    return (response[0] == RESP_ACK);
  }
  
  return false;
}

// ============================================================================
// WiFi Connection
// ============================================================================

void connectToWiFi() {
  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n✓ WiFi connected!");
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\n✗ Failed to connect to WiFi");
  }
}

// ============================================================================
// Firebase Setup - Real-time Socket Listeners
// ============================================================================

void setupSocketListeners() {
  /*
   * Listen for socket state changes from dashboard
   * When user toggles a socket, Firebase sends an update
   * We catch it here via stream callback
   */
  
  String basePath = "/devices/" + String(DEVICE_ID) + "/sockets";
  Firebase.beginStream(firebaseData, basePath);
}

// ============================================================================
// Firebase Stream Callback
// ============================================================================

void streamCallback(StreamData data) {
  String path = data.streamPath();
  String message = data.streamData();

  Serial.print("Firebase Update - Path: ");
  Serial.println(path);
  Serial.print("Data: ");
  Serial.println(message);

  // Parse path to extract I2C address
  // Example: /0x08/state
  
  if (path.indexOf("/state") > 0) {
    // Extract socket address (I2C address) from path
    int startIdx = path.lastIndexOf('/');
    String socketPath = path.substring(0, startIdx);
    
    // The key before /state is the socket ID (I2C address string)
    int slashIdx = socketPath.lastIndexOf('/');
    String addressStr = socketPath.substring(slashIdx + 1);
    
    // Convert address string to uint8_t
    uint8_t address = (uint8_t)strtol(addressStr.c_str(), nullptr, 16);
    
    Serial.print("Setting socket 0x");
    Serial.print(address, HEX);
    Serial.print(" to: ");
    Serial.println(message);
    
    bool newState = (message == "ON") ? true : false;
    toggleSocketState(address, newState);
  }

  if (path.indexOf("/timer_request") > 0) {
    if (message == "true") {
      // Timer was requested, extract address and read timer_minutes
      int slashIdx = path.lastIndexOf('/');
      String addressStr = path.substring(0, slashIdx);
      slashIdx = addressStr.lastIndexOf('/');
      addressStr = addressStr.substring(slashIdx + 1);
      
      uint8_t address = (uint8_t)strtol(addressStr.c_str(), nullptr, 16);
      String addrStr = addressToString(address);
      
      if (sockets.find(addrStr) != sockets.end()) {
        sockets[addrStr].timerActive = true;
        sockets[addrStr].timerStartTime = millis();
        Serial.print("Timer activated for socket 0x");
        Serial.println(address, HEX);
      }
    }
  }
}

void errorCallback(StreamData data) {
  Serial.print("Stream error: ");
  Serial.println(data.errorReason());
}

// ============================================================================
// Telemetry Collection & Upload
// ============================================================================

void updateTelemetry() {
  /*
   * Read telemetry from all connected sockets
   * Send data back to Firebase
   */
  
  Serial.println("\n--- Telemetry Update ---");
  
  // Read temperature
  tempSensor.requestTemperatures();
  temperature = tempSensor.getTempCByIndex(0);
  
  totalCurrent = 0;
  totalPower = 0;

  // Read data from each detected socket
  for (uint8_t address : detectedAddresses) {
    readSocketState(address);
    delay(5);
    readSocketCurrent(address);
    delay(5);
    readSocketPower(address);
    delay(5);
    
    String addrStr = addressToString(address);
    if (sockets.find(addrStr) != sockets.end()) {
      SocketData &sock = sockets[addrStr];
      
      totalCurrent += sock.current;
      totalPower += sock.power;
      
      Serial.print("Socket 0x");
      Serial.print(address, HEX);
      Serial.print(": ");
      Serial.print(sock.state ? "ON" : "OFF");
      Serial.print(" | ");
      Serial.print(sock.current);
      Serial.print("A | ");
      Serial.print(sock.power);
      Serial.println("W");
      
      // Update individual socket in Firebase
      updateFirebaseSocketData(address);
    }
  }

  // Update environment/telemetry data
  String envPath = "/devices/" + String(DEVICE_ID) + "/environment";
  FirebaseJson envData;
  envData.set("d_current", (int)totalCurrent);
  envData.set("d_power", (float)(totalPower / 1000));  // Convert to kW
  envData.set("d_energy", 0);
  envData.set("temperature", (int)temperature);

  Firebase.updateNode(firebaseData, envPath, envData);

  Serial.print("Total: ");
  Serial.print(totalCurrent);
  Serial.print("A | ");
  Serial.print(totalPower);
  Serial.print("W | Temp: ");
  Serial.print(temperature);
  Serial.println("°C");
}

void updateFirebaseSocketData(uint8_t address) {
  /*
   * Update a single socket's data in Firebase
   */
  
  String addrStr = addressToString(address);
  
  if (sockets.find(addrStr) == sockets.end()) {
    return;  // Socket not found
  }
  
  SocketData &sock = sockets[addrStr];
  
  String socketPath = "/devices/" + String(DEVICE_ID) + "/sockets/" + addrStr;
  FirebaseJson socketData;
  socketData.set("state", sock.state ? "ON" : "OFF");
  socketData.set("current", sock.current);
  socketData.set("power", sock.power);
  socketData.set("timer_minutes", sock.timerMinutes);
  socketData.set("timer_request", sock.timerActive);

  Firebase.updateNode(firebaseData, socketPath, socketData);
}

// ============================================================================
// Timer Management
// ============================================================================

void checkAndUpdateTimers() {
  /*
   * Decrement active timers and turn off sockets when timer reaches 0
   */
  
  Serial.println("\n--- Timer Check ---");

  for (auto &entry : sockets) {
    String addrStr = entry.first;
    SocketData &sock = entry.second;
    
    if (sock.timerActive && sock.timerMinutes > 0) {
      sock.timerMinutes--;
      
      Serial.print("Socket ");
      Serial.print(addrStr);
      Serial.print(" timer: ");
      Serial.print(sock.timerMinutes);
      Serial.println(" min remaining");

      // If timer reached 0, turn off socket
      if (sock.timerMinutes <= 0) {
        Serial.print("Timer expired for socket ");
        Serial.println(addrStr);
        
        // Convert address string back to uint8_t
        uint8_t address = (uint8_t)strtol(addrStr.c_str(), nullptr, 16);
        toggleSocketState(address, false);  // Turn OFF
        sock.timerActive = false;
      } else {
        // Update remaining time in Firebase
        uint8_t address = (uint8_t)strtol(addrStr.c_str(), nullptr, 16);
        updateFirebaseSocketData(address);
      }
    }
  }
}

// ============================================================================
// Utility Functions
// ============================================================================

String addressToString(uint8_t address) {
  /*
   * Convert I2C address to hex string format used in Firebase
   * E.g., 0x08 → "0x08"
   */
  
  char buffer[5];
  snprintf(buffer, sizeof(buffer), "0x%02X", address);
  return String(buffer);
}

void printSocketStatus() {
  Serial.println("\n--- Connected Sockets ---");
  
  if (sockets.empty()) {
    Serial.println("No sockets detected");
    return;
  }

  for (auto &entry : sockets) {
    String addrStr = entry.first;
    SocketData &sock = entry.second;
    
    Serial.print(addrStr);
    Serial.print(": ");
    Serial.print(sock.state ? "ON" : "OFF");
    Serial.print(" | ");
    Serial.print(sock.current);
    Serial.print("A | ");
    Serial.print(sock.power);
    Serial.print("W | Timer: ");
    Serial.print(sock.timerMinutes);
    Serial.println("min");
  }
}

// ============================================================================
// END OF CODE
// ============================================================================
