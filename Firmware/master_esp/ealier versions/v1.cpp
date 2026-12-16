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
#include <Adafruit_SSD1306.h>

Adafruit_SSD1306 display(128, 64, &Wire, -1); // Create an instance of the display with I2C interface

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
  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) { // Address 0x3C for 128x64
    Serial.println(F("SSD1306 allocation failed"));
    for(;;); // Don't proceed, loop forever
  }

  display.clearDisplay();
  display.setTextSize(1);             // Normal 1:1 pixel scale
  display.setTextColor(SSD1306_WHITE); // Draw white text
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
  for (byte i = 0; i < totalChipsFound; i++) {
    readFromSlave(devices[i], i);
    delay(POLL_INTERVAL_MS);
  }

  displayAllChips();

  tone(Buzzer, 200, 100);
  delay(1000);
  noTone(Buzzer);
  delay(1000);
}
