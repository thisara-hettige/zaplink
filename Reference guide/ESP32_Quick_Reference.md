# ZAPLINK Power Strip - Quick Reference Card

## ESP32 Pinout Quick Map

```
            ┌─────────────────┐
            │      ESP32      │
     3V3 ←─┤1               39├─→ GND
     EN  ←─┤2               38├─→ GPIO 35 (ADC)
     VP  ←─┤3               37├─→ GPIO 34 (ADC)
     VN  ←─┤4               36├─→ GPIO 39 (ADC)
     D35 ←─┤5               1 ├─→ GPIO 1 (TX)
     D34 ←─┤6               3 ├─→ GPIO 3 (RX)
     D33 ←─┤7               22├─→ GPIO 22 (TEMP SENSOR)
     D32 ←─┤8               21├─→ GPIO 21 (SOCKET 5 RELAY)
     D31 ←─┤9               19├─→ GPIO 19 (SOCKET 4 RELAY)
     D30 ←─┤10              18├─→ GPIO 18 (SOCKET 3 RELAY)
     D29 ←─┤11              5 ├─→ GPIO 5 (SOCKET 2 RELAY)
     D28 ←─┤12              17├─→ GPIO 17
     D27 ←─┤13              16├─→ GPIO 16
     GND ←─┤14              4 ├─→ GPIO 4 (SOCKET 1 RELAY)
     D14 ←─┤15              2 ├─→ GPIO 2
     D12 ←─┤16              15├─→ GPIO 15
     GND ←─┤17              13├─→ GPIO 13
     D13 ←─┤18              12├─→ GPIO 12
     D11 ←─┤19              14├─→ GPIO 14
     5V  ←─┤20              GND├─→ GND
            └─────────────────┘

USED PINS:
GPIO 4  → Socket 1 Relay
GPIO 5  → Socket 2 Relay
GPIO 18 → Socket 3 Relay
GPIO 19 → Socket 4 Relay
GPIO 21 → Socket 5 Relay
GPIO 22 → Temperature Sensor (DS18B20)
A0      → Current Sensor (ACS712)
```

---

## Firebase Database Structure

```
smart-power-strip-86a22 (Database Root)
│
├── devices/
│   └── device_A1B2C3/
│       ├── info/
│       │   └── name: "Primary Strip"
│       │
│       ├── environment/
│       │   ├── d_power: 2.5         (kW)
│       │   ├── d_current: 15        (A)
│       │   ├── d_energy: 0          (Daily)
│       │   └── temperature: 35      (°C)
│       │
│       ├── sockets/
│       │   ├── socket_P11UI/
│       │   │   ├── state: "ON"
│       │   │   ├── current: 3.2     (A)
│       │   │   ├── power: 5         (W)
│       │   │   ├── timer_request: false
│       │   │   ├── timer_minutes: 0
│       │   │   └── name: "Socket 1"
│       │   │
│       │   └── socket_P12NT/
│       │       ├── state: "OFF"
│       │       ├── current: 0
│       │       ├── power: 0
│       │       ├── timer_request: false
│       │       ├── timer_minutes: 0
│       │       └── name: "Socket 2"
│       │
│       ├── monthly_energy/
│       │   └── 2026-06: 120         (kWh)
│       │
│       └── last_reset: "2026-06-13"
│
└── registered_devices/
    └── device_A1B2C3: "8Z5taGlmgodfmCj2AqoXRUG63Nv2"
```

---

## Key Code Configuration

```cpp
// WiFi
#define WIFI_SSID "YOUR_SSID"
#define WIFI_PASSWORD "YOUR_PASSWORD"

// Firebase
#define FIREBASE_HOST "...firebasedatabase.app"
#define FIREBASE_AUTH "YOUR_SECRET_KEY"
#define DEVICE_ID "device_A1B2C3"

// Pins (Customizable)
#define SOCKET_1_RELAY_PIN 4
#define SOCKET_2_RELAY_PIN 5
#define SOCKET_3_RELAY_PIN 18
#define SOCKET_4_RELAY_PIN 19
#define SOCKET_5_RELAY_PIN 21
#define CURRENT_SENSOR_PIN A0
#define TEMP_SENSOR_PIN 22

// Sensor Calibration (ACS712)
#define ACS712_SENSITIVITY 0.185  // V/A (5A model)
#define ACS712_OFFSET 2.5         // Midpoint voltage

// Update Intervals (ms)
#define TELEMETRY_UPDATE_INTERVAL 5000   // Every 5s
#define TIMER_CHECK_INTERVAL 60000       // Every 60s
```

---

## Expected Serial Output (Healthy Device)

```
=== Smart Power Strip - Starting ===

Connecting to WiFi: HomeNetwork
.....
✓ WiFi connected!
IP: 192.168.1.105
✓ Initialization complete. Listening for Firebase updates...

--- TELEMETRY UPDATE ---
Raw Current: 3.45 A
Temperature: 34.5 C
  Socket 1: ON | 0.69A | 158W
  Socket 2: OFF
  Socket 3: ON | 2.76A | 634W
  Socket 4: OFF
  Socket 5: OFF
TOTAL: 3.45A | 793W
✓ Firebase update successful

Stream Path: /devices/device_A1B2C3/sockets/socket_P11UI/state
Data: ON
Setting Socket 1 to: ON
```

---

## Firebase Paths to Monitor

### Paths ESP32 **READS** (Listens to):
```
/devices/device_A1B2C3/sockets/socket_P11UI/state
/devices/device_A1B2C3/sockets/socket_P11UI/timer_request
/devices/device_A1B2C3/sockets/socket_P11UI/timer_minutes
(repeat for each socket)
```

### Paths ESP32 **WRITES** (Sends to):
```
/devices/device_A1B2C3/environment/d_current
/devices/device_A1B2C3/environment/d_power
/devices/device_A1B2C3/environment/temperature

/devices/device_A1B2C3/sockets/socket_P11UI/state
/devices/device_A1B2C3/sockets/socket_P11UI/current
/devices/device_A1B2C3/sockets/socket_P11UI/power
/devices/device_A1B2C3/sockets/socket_P11UI/timer_minutes
(repeat for each socket)
```

---

## ACS712 Sensitivity Values

| Model | Sensitivity | Offset | Load Range |
|-------|-------------|--------|------------|
| ACS712-5A | 0.185 V/A | 2.5V | 0-5A |
| ACS712-20A | 0.1 V/A | 2.5V | 0-20A |
| ACS712-30A | 0.066 V/A | 2.5V | 0-30A |

**Note:** All models have ±2.5V offset at zero current

---

## Troubleshooting Decision Tree

```
┌─ PROBLEM: No Serial Output
│  └─ CHECK: USB cable connected?
│     └─ YES → Try different USB port
│     └─ NO → Connect USB cable
│
├─ PROBLEM: WiFi won't connect
│  └─ CHECK: SSID and password correct?
│     └─ NO → Update WIFI_SSID and WIFI_PASSWORD
│     └─ YES → Check WiFi signal strength
│
├─ PROBLEM: Firebase won't connect
│  └─ CHECK: Auth key correct?
│     └─ NO → Copy from Firebase console
│     └─ YES → Check internet connection
│
├─ PROBLEM: Relay won't activate
│  └─ CHECK: GPIO pin correct?
│     └─ NO → Update relay pin definition
│     └─ YES → Check relay power supply
│
├─ PROBLEM: Current reading wrong
│  └─ CHECK: ACS712 model correct?
│     └─ NO → Update SENSITIVITY value
│     └─ YES → Check sensor wiring
│
└─ PROBLEM: Temperature shows -127°C
   └─ CHECK: DS18B20 connected to GPIO 22?
      └─ NO → Connect to correct pin
      └─ YES → Check OneWire cable connection
```

---

## Test Commands (Arduino IDE Serial Monitor)

**Set Serial Monitor to 115200 baud**

Type these in Serial Monitor to trigger actions:

```
// Check free memory
Serial.println(ESP.getFreeHeap());

// Print WiFi info
Serial.println(WiFi.localIP());

// Print all relay states
for (int i = 0; i < 5; i++) {
  Serial.print("Socket ");
  Serial.print(i+1);
  Serial.print(": ");
  Serial.println(digitalWrite(relayPins[i]) ? "ON" : "OFF");
}

// Test relay
digitalWrite(SOCKET_1_RELAY_PIN, HIGH);  // Turns ON
digitalWrite(SOCKET_1_RELAY_PIN, LOW);   // Turns OFF
```

---

## Firebase Security Rules (for testing)

```json
{
  "rules": {
    "devices": {
      ".read": true,
      ".write": true
    },
    "registered_devices": {
      ".read": true,
      ".write": true
    },
    "user_metadata": {
      ".read": true,
      ".write": true
    }
  }
}
```

**⚠️ WARNING**: These are open rules (development only). Secure them before production:
- Use Firebase Auth
- Restrict by user UID
- Validate device ownership

---

## Normal Operating Range

| Metric | Min | Max | Normal |
|--------|-----|-----|--------|
| **WiFi RSSI** | -100 dBm | 0 dBm | > -70 dBm |
| **Current per Socket** | 0 A | 16 A | < 10 A |
| **Total Power** | 0 kW | 3.7 kW | < 3.0 kW |
| **Temperature** | 20°C | 50°C | 30-40°C |
| **Free Heap** | 30 KB | 320 KB | > 100 KB |
| **Uptime** | - | - | > 24h target |
| **Telemetry Update** | 5s | 5s | Consistent |

---

## Libraries & Versions Required

| Library | Version | Repository |
|---------|---------|------------|
| FirebaseESP32 | 3.12.0+ | Mobizt |
| OneWire | 2.3.7+ | Jim Studt |
| DallasTemperature | 3.9.0+ | Miles Burton |
| WiFi (built-in) | - | Arduino/Espressif |

**Installation Command (PlatformIO):**
```
pio lib install "FirebaseESP32" "OneWire" "DallasTemperature"
```

---

## Common Mistakes to Avoid

❌ **Wrong Device ID**: Using different ID than Firebase will cause connection failure
❌ **Inverted relay logic**: Relay ON when should be OFF (use digitalWrite HIGH/LOW correctly)
❌ **Wrong sensor pin**: Telemetry will show garbage or -127
❌ **Missing pull-up resistor**: OneWire devices need 4.7kΩ pull-up
❌ **WiFi password in source**: Commit bare credentials to GitHub
❌ **Not checking Firebase connection**: Assuming writes succeed without error checking
❌ **Hard-coded delays in loop**: Blocks real-time updates, use millis() instead

---

## Emergency Shutdown

If device is malfunctioning:

**Via Code:**
- All relays turn OFF on startup (LOW state)
- Turn off at line: `digitalWrite(relayPins[i], LOW);`

**Via Hardware:**
- Unplug main power to relay module
- Or disconnect ESP32 USB power

**Via Dashboard:**
- Toggle each socket OFF manually in devices.html
- Doesn't require ESP32 reboot

---

## Performance Optimization Tips

| Optimization | Impact | Effort |
|--------------|--------|--------|
| Reduce telemetry interval | Faster response | Low |
| Add current sensor averaging | Stable readings | Low |
| Implement OTA updates | No USB needed | High |
| Add energy EEPROM storage | Data persistence | Medium |
| Optimize WiFi power | Lower consumption | Medium |

---

## Cheat Sheet: Commands to Remember

```bash
# Arduino CLI (if using command line)
arduino-cli compile --fqbn esp32:esp32:esp32doit-devkit-v1
arduino-cli upload --fqbn esp32:esp32:esp32doit-devkit-v1 --port /dev/ttyUSB0

# PlatformIO
pio run -t upload -e esp32doit-devkit-v1
pio device monitor --baud 115200

# Check Firebase rules
firebase rules:get
```

---

## Support Resources

| Resource | Link |
|----------|------|
| **Arduino IDE** | https://www.arduino.cc/en/software |
| **PlatformIO** | https://platformio.org/install |
| **ESP32 Docs** | https://docs.espressif.com/projects/esp-idf/ |
| **Firebase Docs** | https://firebase.google.com/docs |
| **ACS712 Datasheet** | Allegro datasheet (search "ACS712") |
| **DS18B20 Datasheet** | Maxim/Dallas datasheet |

---

**Last Updated**: June 16, 2026  
**Status**: Production Ready  
**Version**: 1.0
