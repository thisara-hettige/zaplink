# ESP32 + ATtiny814 I2C Daisy Chain - Setup Guide

## Overview

Your architecture is **much smarter** than typical GPIO relay control:

```
ESP32 Main Device (Device Controller)
    │
    └─── I2C Bus (SCL/SDA)
             │
             ├─── ATtiny814 @ 0x08 (Socket 1)
             ├─── ATtiny814 @ 0x09 (Socket 2)
             ├─── ATtiny814 @ 0x0A (Socket 3)
             ├─── ATtiny814 @ 0x0B (Socket 4)
             └─── ATtiny814 @ 0x0C (Socket 5)
```

**Benefits of I2C Daisy Chain:**
- ✅ Only 2 wires (SCL + SDA) instead of 5 GPIO pins
- ✅ Scalable (easily add more sockets)
- ✅ Each socket has its own I2C address (becomes socket ID in Firebase)
- ✅ Each ATtiny814 can handle its own relay control independently
- ✅ Built-in addressing system

---

## Part 1: Understanding I2C & Socket IDs

### I2C Address = Socket ID in Firebase

Your database structure:
```json
{
  "devices": {
    "device_A1B2C3": {
      "sockets": {
        "0x08": { "state": "ON", "current": 3.2, ... },  // I2C addr 0x08
        "0x09": { "state": "OFF", "current": 0, ... },   // I2C addr 0x09
        "0x0A": { "state": "ON", "current": 5.1, ... },  // I2C addr 0x0A
        "0x0B": { "state": "OFF", "current": 0, ... },   // I2C addr 0x0B
        "0x0C": { "state": "ON", "current": 2.8, ... }   // I2C addr 0x0C
      }
    }
  }
}
```

**Key Point**: The I2C address (0x08, 0x09, etc.) is automatically discovered by ESP32 when it scans the bus.

---

## Part 2: Hardware Setup

### I2C Wiring (ESP32 to ATtiny814 Daisy Chain)

```
ESP32 Board                    ATtiny814 Board
┌─────────────┐               ┌─────────────┐
│  GPIO 21    ├───SDA───┬─────┤ SDA         │
│  (I2C SDA)  │         │     └─────────────┘
│             │         │
│  GPIO 22    ├───SCL───┤     ┌─────────────┐
│  (I2C SCL)  │         │     │ SCL         │
│             │         │     │ SDA         │
│  GND        ├─────────┼─────┤ GND         │
│             │         │     └─────────────┘
│  3.3V       ├─────────┼─────┤ VCC         │
└─────────────┘         │     └─────────────┘
                        │
                        │     ┌─────────────┐
                        └─────┤ SCL         │
                              │ SDA         │
                              │ GND         │
                              │ VCC         │
                              └─────────────┘
                        (Continue daisy chain...)
```

**Wiring Checklist:**
- [ ] ESP32 GPIO 21 → All ATtiny814 SDA (pull-up to 3.3V with 4.7kΩ resistor)
- [ ] ESP32 GPIO 22 → All ATtiny814 SCL (pull-up to 3.3V with 4.7kΩ resistor)
- [ ] ESP32 GND → All ATtiny814 GND
- [ ] ESP32 3.3V → All ATtiny814 VCC
- [ ] All ATtiny814 boards share same SDA/SCL bus (daisy chain)

**Pull-up Resistors:**
```
ESP32 3.3V
    │
    └─[4.7k Ω]─┬─── SDA line
               │
    └─[4.7k Ω]─┴─── SCL line
               │
             GND
```

---

## Part 3: ATtiny814 I2C Address Configuration

### Setting Unique Addresses on Each ATtiny814

Each ATtiny814 needs a unique I2C address. This is typically set via:

1. **Hardware Configuration** (jumpers/solder bridges on board)
2. **Firmware EEPROM** (programmed at factory)
3. **Software Configuration** (loaded at startup)

**Recommended Approach**: Each ATtiny814 should read jumper pins at startup to set its I2C address.

**Example I2C Addresses:**
```
Socket 1: 0x08 (Primary)
Socket 2: 0x09
Socket 3: 0x0A
Socket 4: 0x0B
Socket 5: 0x0C
Socket 6: 0x0D
... up to 0x7F (127 maximum)
```

**Verify Addresses**:
Use I2C scanner sketch (provided in testing guide) to verify each ATtiny814 responds at correct address.

---

## Part 4: ESP32 Configuration

### Step 1: Update Configuration in Code

```cpp
// WiFi
#define WIFI_SSID "YOUR_SSID"
#define WIFI_PASSWORD "YOUR_PASSWORD"

// Firebase
#define FIREBASE_HOST "YOUR_FIREBASE_HOST"
#define FIREBASE_AUTH "YOUR_SECRET_KEY"
#define DEVICE_ID "device_A1B2C3"  // Hardcoded device ID

// I2C Pins (change if different)
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22

// Temperature Sensor Pin
#define TEMP_SENSOR_PIN 4

// I2C Address Range
#define I2C_ADDR_START 0x08
#define I2C_ADDR_END 0x20
```

### Step 2: Verify Device ID in Firebase

Ensure your device exists at:
```
/user_metadata/{userId}/assigned_device = "device_A1B2C3"
/devices/device_A1B2C3/
```

---

## Part 5: I2C Command Protocol

The ESP32 communicates with each ATtiny814 using a command protocol.

### Commands Sent by ESP32

| Command | Hex | Purpose | Response |
|---------|-----|---------|----------|
| TURN_ON | 0x01 | Turn socket ON | 0xAA (ACK) |
| TURN_OFF | 0x02 | Turn socket OFF | 0xAA (ACK) |
| READ_STATE | 0x03 | Get socket state | 0x01 (ON) or 0x00 (OFF) |
| READ_CURRENT | 0x04 | Get current draw | 2 bytes [MSB, LSB] |
| READ_POWER | 0x05 | Get power consumption | 2 bytes [MSB, LSB] |
| PING | 0xFF | Check if alive | 0xAA (ACK) |

### Data Format

**Current Reading:**
- ATtiny814 sends 2 bytes: [MSB, LSB]
- Formula: (MSB << 8 | LSB) / 100 = Current in Amperes
- Example: 0x03, 0x20 → 800 / 100 = 8.00A

**Power Reading:**
- ATtiny814 sends 2 bytes: [MSB, LSB]
- Formula: (MSB << 8 | LSB) = Power in Watts
- Example: 0x03, 0xE8 → 1000W

### Communication Example

```
ESP32 → ATtiny814 @ 0x08:
  ├─ Wire.beginTransmission(0x08)
  ├─ Wire.write(CMD_TURN_ON)  // 0x01
  └─ Wire.endTransmission()

ATtiny814 @ 0x08 → ESP32:
  └─ Returns 0xAA (acknowledgment)


ESP32 → ATtiny814 @ 0x08:
  ├─ Wire.beginTransmission(0x08)
  ├─ Wire.write(CMD_READ_CURRENT)  // 0x04
  └─ Wire.endTransmission()

ATtiny814 @ 0x08 → ESP32:
  └─ Returns 2 bytes (current data)
```

---

## Part 6: ATtiny814 Firmware Requirements

Your ATtiny814 firmware must implement:

### Required Functions

```cpp
// I2C Slave Configuration
void setup() {
  // Set I2C address (read from jumpers or EEPROM)
  uint8_t i2cAddress = 0x08;  // Example
  Wire.begin(i2cAddress);
  Wire.onReceive(i2cReceiveEvent);
  Wire.onRequest(i2cRequestEvent);
  
  // Initialize relay control
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, LOW);  // Default OFF
}

void i2cReceiveEvent(int bytesReceived) {
  // Parse incoming commands
  uint8_t command = Wire.read();
  
  if (command == 0x01) {
    // TURN_ON
    digitalWrite(RELAY_PIN, HIGH);
    socketState = ON;
  } 
  else if (command == 0x02) {
    // TURN_OFF
    digitalWrite(RELAY_PIN, LOW);
    socketState = OFF;
  }
  // ... handle other commands
}

void i2cRequestEvent() {
  // Send requested data back to ESP32
  if (lastCommand == 0x04) {  // READ_CURRENT
    uint16_t current = readCurrentSensor();
    Wire.write(current >> 8);     // MSB
    Wire.write(current & 0xFF);   // LSB
  }
  // ... handle other read requests
}
```

---

## Part 7: Firebase Database Structure

The ESP32 automatically creates this structure:

```json
{
  "devices": {
    "device_A1B2C3": {
      "info": {
        "name": "Primary Strip"
      },
      "environment": {
        "d_power": 12.5,       // Total kW
        "d_current": 54,       // Total A
        "d_energy": 0,         // Daily energy
        "temperature": 35      // Internal temp
      },
      "sockets": {
        "0x08": {
          "state": "ON",
          "current": 3.2,
          "power": 730,
          "timer_request": false,
          "timer_minutes": 0,
          "name": "Socket 1"
        },
        "0x09": {
          "state": "OFF",
          "current": 0,
          "power": 0,
          "timer_request": false,
          "timer_minutes": 0,
          "name": "Socket 2"
        },
        "0x0A": { ... },
        // ... more sockets
      },
      "monthly_energy": {
        "2026-06": 450
      }
    }
  }
}
```

---

## Part 8: How It Works

### Data Flow

**1. Dashboard Toggle → Socket ON:**
```
User clicks toggle on dashboard (devices.html)
    ↓
Firebase updates /devices/device_A1B2C3/sockets/0x08/state = "ON"
    ↓
ESP32 stream callback detects change
    ↓
ESP32 extracts address 0x08 from path
    ↓
ESP32 sends I2C command: Wire.write(CMD_TURN_ON) to address 0x08
    ↓
ATtiny814 @ 0x08 receives command via i2cReceiveEvent()
    ↓
ATtiny814 sets GPIO HIGH → Relay activates
    ↓
AC socket powers ON
    ↓
ESP32 updates Firebase: /devices/device_A1B2C3/sockets/0x08/state = "ON" ✓
```

**2. Reading Telemetry:**
```
ESP32 telemetry timer fires every 5 seconds
    ↓
ESP32 loops through all detected I2C addresses [0x08, 0x09, 0x0A, ...]
    ↓
For each address:
  - Send CMD_READ_CURRENT (0x04)
  - Receive 2 bytes of current data
  - Send CMD_READ_POWER (0x05)
  - Receive 2 bytes of power data
    ↓
ESP32 calculates total current and power
    ↓
ESP32 updates Firebase:
  - /devices/device_A1B2C3/environment/d_current = 10
  - /devices/device_A1B2C3/environment/d_power = 2.3
    ↓
Dashboard automatically updates via Firebase listeners ✓
```

---

## Part 9: I2C Bus Scanning

### Automatic Socket Discovery

When ESP32 starts, it scans the I2C bus to find all connected ATtiny814 units.

**Scan Process:**
```cpp
For address 0x08 to 0x20:
  - Try to start transmission to address
  - If successful (error = 0) → Socket detected
  - Store address in list
  - Create Firebase entry for that socket
```

**Serial Output During Scan:**
```
--- I2C Bus Scan ---
✓ Socket detected at 0x8      (0x08)
✓ Socket detected at 0x9      (0x09)
✓ Socket detected at 0xA      (0x0A)
✓ Socket detected at 0xB      (0x0B)
✓ Socket detected at 0xC      (0x0C)
Total sockets found: 5
```

The ESP32 **automatically rescans every 30 seconds** to detect new/removed sockets.

---

## Part 10: Troubleshooting

### Issue: "No sockets detected"

**Possible Causes:**
1. ATtiny814 not powered
2. ATtiny814 not responding on I2C
3. Wrong GPIO pins for SDA/SCL
4. Missing pull-up resistors
5. I2C addresses not configured on ATtiny814

**Solutions:**
- Verify 3.3V power on ATtiny814
- Check ATtiny814 I2C address configuration
- Verify GPIO 21 (SDA) and GPIO 22 (SCL) connections
- Add 4.7kΩ pull-up resistors to SDA and SCL
- Run I2C scanner to verify address

---

### Issue: "Socket state not changing"

**Possible Causes:**
1. ATtiny814 i2cReceiveEvent() not implemented
2. Relay not connected to ATtiny814 GPIO
3. Firebase path mismatch

**Solutions:**
- Verify ATtiny814 firmware handles CMD_TURN_ON (0x01)
- Check relay GPIO pin and power
- Verify socket ID format matches (e.g., "0x08" not "0x8")

---

### Issue: "Telemetry readings are 0"

**Possible Causes:**
1. ATtiny814 i2cRequestEvent() not implemented
2. Current/power sensor not connected to ATtiny814
3. Sensor calibration wrong

**Solutions:**
- Verify ATtiny814 firmware reads sensors and responds to 0x04/0x05
- Check sensor power and connections
- Calibrate current sensor offsets

---

### Issue: "I2C errors in Serial Monitor"

**Error Codes:**
- Error 1: NACK (device not responding)
- Error 2: I2C busy
- Error 3: Timeout
- Error 4: Arbitration lost

**Solution:**
```cpp
// Add delay between I2C commands
readSocketState(address);
delay(10);  // Wait for ATtiny814
readSocketCurrent(address);
delay(10);  // Wait for ATtiny814
```

---

## Part 11: Testing Procedure

### Test Phase 1: I2C Connection

1. Upload `I2C_Scanner.ino` (provided)
2. Open Serial Monitor at 115200 baud
3. Run scan
4. Verify all ATtiny814 addresses appear

```
I2C Scanner Started
Scanning...
  0x08: Found!
  0x09: Found!
  0x0A: Found!
  0x0B: Found!
  0x0C: Found!
Scan complete
```

### Test Phase 2: Single Socket Control

1. Upload main ESP32 code
2. Open Serial Monitor
3. Toggle Socket 0x08 from dashboard
4. Check Serial Monitor output:

```
Firebase Update - Path: /0x08/state
Data: ON
Setting socket 0x08 to: ON
✓ Socket 0x8 set to: ON
```

Relay should physically click.

### Test Phase 3: Telemetry Reading

Every 5 seconds, should see:
```
--- Telemetry Update ---
Socket 0x08: ON | 3.2A | 730W
Socket 0x09: OFF | 0.0A | 0W
Total: 3.2A | 730W | Temp: 35°C
✓ Firebase update successful
```

---

## Part 12: Advantages of Your Design

| Feature | Benefit |
|---------|---------|
| I2C Daisy Chain | Only 2 wires instead of 5+ GPIO pins |
| Address-based Socket IDs | Automatic discovery, no hardcoding |
| Modular ATtiny814 | Each socket independent and scalable |
| Simple Protocol | Easy to debug and extend |
| Real-time Firebase Sync | Instant dashboard updates |

---

## Part 13: Advanced Features

### Adding More Sockets

Simply add more ATtiny814 boards to the I2C bus with unique addresses:
- Socket 6: 0x0D
- Socket 7: 0x0E
- etc.

No ESP32 code changes needed - automatic discovery!

### Custom Sensor Data

If ATtiny814 collects additional data (voltage, frequency, etc.), extend the command protocol:
```cpp
#define CMD_READ_VOLTAGE 0x06
#define CMD_READ_FREQUENCY 0x07
```

### Firmware Updates

Consider implementing bootloader support in ATtiny814 for remote firmware updates.

---

**Document Version**: 1.0  
**Last Updated**: June 16, 2026  
**Architecture**: ESP32 Main + ATtiny814 I2C Daisy Chain
