# ESP32 + ATtiny814 I2C - Testing & Debugging Guide

## Quick Start Testing

**Before running main code:**
1. Upload `I2C_Scanner.ino` to verify sockets are detected
2. Check Serial Monitor shows all ATtiny814 addresses (0x08-0x0C)
3. Then upload main firmware code

---

## Testing Phase 1: I2C Bus Connectivity

### Test 1.1: I2C Scanner
**Goal**: Verify all ATtiny814 boards are detected

**Steps:**
1. Upload `I2C_Scanner.ino` to ESP32
2. Open Serial Monitor at 115200 baud
3. Wait for scan results

**Expected Output:**
```
=== I2C Bus Scanner ===

Initializing I2C Bus...
SDA: GPIO 21 | SCL: GPIO 22

Scanning I2C bus from 0x00 to 0x7F...

I2C device found at address 0x08 !
I2C device found at address 0x09 !
I2C device found at address 0x0A !
I2C device found at address 0x0B !
I2C device found at address 0x0C !
Found 5 device(s)

Scanning again in 5 seconds...
```

**Troubleshooting:**
- **No devices found**: 
  - Check 3.3V power to all ATtiny814 boards
  - Verify SDA (GPIO 21) connection
  - Verify SCL (GPIO 22) connection
  - Check 4.7kΩ pull-up resistors on both lines
  - Verify I2C frequency (should be 100kHz initially)

- **Wrong number of devices**:
  - Some ATtiny814 boards not powered
  - Address conflicts (two boards with same address)
  - Bad I2C connection on that board

- **Intermittent detection**:
  - Loose wiring
  - Bad pull-up resistors
  - I2C timing issues (reduce frequency to 50kHz)

---

### Test 1.2: Individual ATtiny814 Communication

**Goal**: Verify ESP32 can send commands to individual sockets

**Add this debug code to main firmware:**
```cpp
void testI2CDevice(uint8_t address) {
  Serial.print("\nTesting device at 0x");
  Serial.println(address, HEX);
  
  // Test 1: Send PING command
  if (i2cSendCommand(address, CMD_PING)) {
    Serial.println("  ✓ PING sent successfully");
  } else {
    Serial.println("  ✗ PING failed");
    return;
  }
  
  delay(10);
  
  // Test 2: Read response
  uint8_t response[1];
  if (i2cReadResponse(address, response, 1)) {
    if (response[0] == RESP_ACK) {
      Serial.println("  ✓ PING ACK received");
    } else {
      Serial.print("  ✗ Unexpected response: 0x");
      Serial.println(response[0], HEX);
    }
  } else {
    Serial.println("  ✗ No response to PING");
  }
}

// Call from setup() for each detected address:
scanI2CBus();
for (uint8_t addr : detectedAddresses) {
  testI2CDevice(addr);
}
```

**Expected Output:**
```
Testing device at 0x8
  ✓ PING sent successfully
  ✓ PING ACK received

Testing device at 0x9
  ✓ PING sent successfully
  ✓ PING ACK received

(etc. for each device)
```

---

## Testing Phase 2: Socket Control (ON/OFF)

### Test 2.1: Turn Socket ON via I2C

**Procedure:**
1. Upload main firmware code
2. Open Serial Monitor
3. Toggle Socket 0x08 ON from dashboard (devices.html)
4. Watch Serial Monitor

**Expected Output:**
```
Firebase Update - Path: /0x08/state
Data: ON
Setting socket 0x08 to: ON
✓ Socket 0x8 set to: ON
```

**Physical Verification:**
- Relay on ATtiny814 board should audibly click
- Load plugged into socket should power ON (if connected)

**If relay doesn't click:**
- Verify ATtiny814 firmware handles `CMD_TURN_ON (0x01)`
- Check relay power supply (typically 5V)
- Test relay manually by toggling GPIO directly

---

### Test 2.2: Turn Socket OFF via I2C

**Procedure:**
1. Socket 0x08 should be ON from previous test
2. Toggle Socket 0x08 OFF from dashboard
3. Watch Serial Monitor

**Expected Output:**
```
Firebase Update - Path: /0x08/state
Data: OFF
Setting socket 0x08 to: OFF
✓ Socket 0x8 set to: OFF
```

**Physical Verification:**
- Relay should click OFF
- Load should power OFF

---

### Test 2.3: Multiple Socket Control

**Procedure:**
1. Toggle multiple sockets ON/OFF simultaneously
2. Verify each responds correctly
3. Check Firebase shows correct state for all

**Expected:**
- Each socket responds independently
- No conflicts or crosstalk
- All states correct in Firebase

**Troubleshooting:**
- If one socket doesn't respond: I2C address issue
- If multiple fail: I2C bus timing issue

---

## Testing Phase 3: Telemetry Reading

### Test 3.1: Current Reading

**Add debug output to `readSocketCurrent()`:**
```cpp
void readSocketCurrent(uint8_t address) {
  Serial.print("Reading current from 0x");
  Serial.println(address, HEX);
  
  if (!i2cSendCommand(address, CMD_READ_CURRENT)) {
    Serial.println("  ✗ Command send failed");
    return;
  }
  
  delay(10);
  
  uint8_t response[2] = {0, 0};
  if (i2cReadResponse(address, response, 2)) {
    Serial.print("  Raw bytes: 0x");
    Serial.print(response[0], HEX);
    Serial.print(" 0x");
    Serial.println(response[1], HEX);
    
    uint16_t rawCurrent = (response[0] << 8) | response[1];
    float current = rawCurrent / 100.0f;
    Serial.print("  Current: ");
    Serial.print(current);
    Serial.println(" A");
  } else {
    Serial.println("  ✗ Read failed");
  }
}
```

**Expected Output (with load on socket):**
```
Reading current from 0x8
  Raw bytes: 0x03 0x20
  Current: 8.00 A
```

**Without load:**
```
Reading current from 0x8
  Raw bytes: 0x00 0x00
  Current: 0.00 A
```

**Troubleshooting:**
- **Always 0A**: Current sensor not connected or ATtiny814 not reading it
- **Wrong value**: ATtiny814 current sensor not calibrated
- **No response**: ATtiny814 `i2cRequestEvent()` not implemented for CMD_READ_CURRENT

---

### Test 3.2: Power Reading

**Similar to current, but for `CMD_READ_POWER (0x05)`:**

**Expected Output (with 10W load):**
```
Reading power from 0x8
  Raw bytes: 0x00 0x0A
  Power: 10 W
```

**Expected Output (100W load at 230V):**
```
Reading power from 0x8
  Raw bytes: 0x00 0x64
  Power: 100 W
```

---

### Test 3.3: Full Telemetry Cycle

**Procedure:**
1. Turn on multiple sockets with different loads
2. Watch Serial Monitor telemetry output every 5 seconds
3. Verify readings make sense

**Expected Output:**
```
--- Telemetry Update ---
Socket 0x08: ON | 3.2A | 730W
Socket 0x09: OFF | 0.0A | 0W
Socket 0x0A: ON | 5.5A | 1265W
Socket 0x0B: OFF | 0.0A | 0W
Socket 0x0C: ON | 2.8A | 644W
Total: 11.5A | 2639W | Temp: 35°C
✓ Firebase update successful
```

**Verification:**
- Total current is sum of individual currents
- Total power is sum of individual powers
- OFF sockets show 0A and 0W

---

## Testing Phase 4: Firebase Integration

### Test 4.1: Data Flow

**Check Firebase Console:**
1. Go to: https://console.firebase.google.com
2. Select project: `smart-power-strip-86a22`
3. Navigate to **Realtime Database**
4. Expand path: `/devices/device_A1B2C3/sockets/0x08/`

**Expected to see:**
```json
{
  "state": "ON",
  "current": 3.2,
  "power": 730,
  "timer_request": false,
  "timer_minutes": 0
}
```

**Real-time verification:**
1. Toggle socket from dashboard
2. Watch Firebase data change in real-time
3. Verify timestamp updates

---

### Test 4.2: Dashboard Sync

**Procedure:**
1. Open `devices.html` in browser
2. Note current socket states
3. Toggle a socket from dashboard
4. Watch Serial Monitor (should show Firebase update)
5. Verify relay clicks

**Full cycle should complete in <2 seconds:**
- Click toggle → Firebase updates (0.5s)
- ESP32 stream callback fires (0.5s)
- I2C command sent to ATtiny814 (0.5s)
- Relay clicks (audible)
- Dashboard updates (1s)

---

## Testing Phase 5: Timer Functionality

### Test 5.1: Set Timer

**Procedure:**
1. Navigate to socket detail page (primary.html)
2. Click "Set Times" button
3. Set timer for 0 hours, 2 minutes
4. Click Set

**Expected:**
- Socket turns ON (if wasn't already)
- Serial Monitor shows:
  ```
  Timer activated for socket 0x08
  ```
- Firebase shows:
  ```json
  {
    "timer_request": true,
    "timer_minutes": 2
  }
  ```

---

### Test 5.2: Timer Countdown

**Procedure:**
1. Wait 60+ seconds with timer running
2. Check Serial Monitor and Firebase

**Expected (after 1 minute):**
```
--- Timer Check ---
Socket 0x8 timer: 1 min remaining
```

Firebase updates to: `"timer_minutes": 1`

**After 2 minutes total:**
```
Timer expired for socket 0x08
Setting socket 0x08 to: OFF
✓ Socket 0x8 set to: OFF
```

Socket should power OFF automatically.

---

## Advanced Testing

### Test A.1: Stress Test (Multiple Toggles)

**Procedure:**
1. Rapidly toggle socket ON/OFF from dashboard (10 times)
2. Monitor Serial output
3. Check all commands complete without errors

**Expected:**
- All 10 toggles registered
- No I2C errors
- No repeated commands
- Socket state matches last command

---

### Test A.2: I2C Bus Noise Immunity

**Procedure:**
1. Have another I2C device on bus (optional)
2. Toggle sockets while reading telemetry
3. Run for 10+ minutes continuous

**Expected:**
- No stuck sockets
- No corruption of data
- No repeated restarts

---

### Test A.3: WiFi/Firebase Reconnection

**Procedure:**
1. Turn off WiFi router
2. Wait 30 seconds
3. Turn WiFi back on
4. Monitor Serial output

**Expected:**
```
⚠ WiFi disconnected. Attempting reconnection...
.....
✓ WiFi connected!
IP: 192.168.1.X
✓ Firebase reconnected
```

No sockets should reset. State should persist.

---

### Test A.4: I2C Bus Recovery

**Procedure:**
1. Disconnect one ATtiny814 from I2C bus
2. Wait 30 seconds (next rescan)
3. Check Serial output
4. Reconnect ATtiny814
5. Wait 30 seconds (next rescan)

**Expected:**
```
--- I2C Bus Scan ---
✓ Socket detected at 0x08
✓ Socket detected at 0x09
✓ Socket detected at 0x0A
✓ Socket detected at 0x0B
Total sockets found: 4  ← Missing 0x0C

(After reconnection...)

--- I2C Bus Scan ---
✓ Socket detected at 0x08
✓ Socket detected at 0x09
✓ Socket detected at 0x0A
✓ Socket detected at 0x0B
✓ Socket detected at 0x0C
Total sockets found: 5  ← Restored
```

---

## Performance Monitoring

### Monitor Free Memory

```cpp
Serial.print("Free Heap: ");
Serial.print(ESP.getFreeHeap());
Serial.println(" bytes");
```

**Expected:** Should stay above 100KB
**If dropping below 50KB**: Memory leak suspected

---

### Monitor I2C Communication

```cpp
unsigned long i2cDebugStart = micros();
// Send I2C command
unsigned long i2cDebugEnd = micros();

Serial.print("I2C operation took: ");
Serial.print(i2cDebugEnd - i2cDebugStart);
Serial.println(" microseconds");
```

**Expected:** <10ms per operation
**If >20ms**: I2C bus too slow or device unresponsive

---

## Common I2C Error Messages

| Symptom | Cause | Fix |
|---------|-------|-----|
| `✗ I2C error 1` | NACK (device not responding) | Check power, wiring, address |
| `✗ I2C error 2` | I2C busy | Reduce I2C frequency |
| `✗ I2C error 3` | Timeout | Increase delay between commands |
| `✗ I2C error 4` | Arbitration lost | Check pull-up resistors |
| `Unknown error` | Generic I2C error | Check bus for noise/loose wires |

---

## Integration Testing Checklist

- [ ] I2C Scanner detects all 5 ATtiny814 boards
- [ ] Each board responds to PING command
- [ ] Socket 1 (0x08) toggles ON/OFF via dashboard
- [ ] Socket 2 (0x09) toggles ON/OFF via dashboard
- [ ] Socket 3 (0x0A) toggles ON/OFF via dashboard
- [ ] Socket 4 (0x0B) toggles ON/OFF via dashboard
- [ ] Socket 5 (0x0C) toggles ON/OFF via dashboard
- [ ] Current readings update every 5 seconds
- [ ] Power readings update every 5 seconds
- [ ] Temperature readings update every 5 seconds
- [ ] Total power equals sum of individual sockets
- [ ] Timer counts down and turns socket OFF
- [ ] Multiple sockets work simultaneously
- [ ] Firebase data matches physical state
- [ ] Dashboard syncs in real-time (<2 seconds)
- [ ] WiFi reconnection works
- [ ] I2C bus rescan detects changes
- [ ] No errors in Serial Monitor for 1 hour
- [ ] No memory leaks detected over 24 hours

---

## Final Validation Test

**Run this complete test cycle:**

1. **Hour 1**: All functionality tests (phases 1-5)
2. **Hour 2-4**: Stress test (rapid toggles, multiple sockets)
3. **Hour 4-8**: Stability test (normal operation)
4. **Hour 8-24**: Endurance test (minimal intervention)

**Success Criteria:**
- ✅ All sockets respond consistently
- ✅ All telemetry readings accurate
- ✅ No I2C errors after hour 1
- ✅ No Firebase sync failures
- ✅ No memory leaks (heap stays stable)
- ✅ Dashboard and physical state always match

---

**Document Version**: 1.0  
**Architecture**: ESP32 Main + ATtiny814 I2C Daisy Chain  
**Last Updated**: June 16, 2026
