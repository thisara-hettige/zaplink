/*
 * ATtiny814 SSNR - I2C Slave (Daisy-Chain Address Assignment + Power Readings)
 *
 * MERGED FROM:
 *   - daisy_slave.ino                (address enumeration / daisy-chain logic)
 *   - attiny814_slave_powerIC.ino    (HLW8032 power reading + relay/touch logic)
 *
 * PHASE 1 - ENUMERATION (from daisy_slave.ino, logic/pins unchanged):
 *   inputPin  (PIN_PA6) : Receives HIGH signal from previous chip (or ESP32 startPin)
 *   outputPin (PIN_PB1) : Sends HIGH signal to next chip in the chain
 *   ledPin    (PIN_PB0) : Indicator LED
 *   Joins bus as 0x00, waits for Master to broadcast a new unique address,
 *   re-joins the bus under that new address, then passes the torch to the
 *   next chip by driving outputPin HIGH.
 *
 * PHASE 2 - OPERATIONAL (from attiny814_slave_powerIC.ino, logic/pins unchanged):
 *   HLW8032 UART RX  : PB3 (physical pin 6)  -- USART0 default RX, no PORTMUX needed
 *   I2C SDA          : PA1 (physical pin 11) -- Wire.swap(1)
 *   I2C SCL          : PA2 (physical pin 12) -- Wire.swap(1)
 *   relay            : PIN_PA4
 *   touch_sensor     : PIN_PA5
 *
 *   Once myAddress is assigned, the chip re-attaches Wire.onRequest(onRequest)
 *   under its NEW unique address (instead of the old hardcoded 0x10) so the
 *   ESP32 master can poll this specific chip's voltage/current data.
 *
 * I2C packet sent to master on request (11 bytes):
 *   [0]    : Status      (0xAA = valid, 0xEE = no data yet) — UNCHANGED MEANING
 *   [1-4]  : Voltage     (float, IEEE 754, little-endian)    — UNCHANGED
 *   [5-8]  : Current     (float, IEEE 754, little-endian)    — forced to 0.00
 *                          when relay is OFF (only at transmit time, the
 *                          underlying HLW8032 acquisition logic is untouched)
 *   [9]    : Relay state (0x01 = ON, 0x00 = OFF)              — NEW FIELD
 *   [10]   : Checksum    (XOR of bytes 0-9)                   — now covers
 *                          one more byte than before, to include [9]
 *
 *   NOTE FOR FUTURE WEB-DASHBOARD WORK: the slave already has an
 *   `operationalCommand` byte captured in receiveEvent() during the
 *   operational phase (currently unused). That is the intended channel
 *   for the master to later WRITE relay commands down to this slave —
 *   no protocol redesign needed when that feature is added.
 *
 * Toolchain        : megaTinyCore in Arduino IDE
 * Install library  : Sketch -> Include Library -> Add .ZIP Library
 *                    https://github.com/ahmedarif193/Hlw8032
 */

#include <Wire.h>
#include <Hlw8032.h>

// ── Daisy-chain enumeration pins (from daisy_slave.ino, unchanged) ───────────
const int inputPin = PIN_PA6;  // Receives HIGH signal from previous chip (or ESP32)
const int outputPin = PIN_PB1; // Sends HIGH signal to next chip
const int ledPin = PIN_PB0;    // Indicator LED

// 'volatile' is required because this variable is modified inside an interrupt
volatile byte receivedAddress = 0;
volatile byte operationalCommand = 0xFF;   // 0xFF = "no command pending"

byte myAddress = 0;
bool adress_assigned = false;
bool i2cStarted = false;

// ── Relay / touch sensor pins (from attiny814_slave_powerIC.ino, unchanged) ─
#define relay PIN_PA4
#define touch_sensor PIN_PA5
int state = LOW;
unsigned long lastDebounceTime = 0;
const unsigned long debounceDelay = 1000;

// ── HLW8032 configuration (from attiny814_slave_powerIC.ino, unchanged) ─────
#define HLW_BAUD        4800

// Shunt resistor on the current sense path.
// The library default is 0.1Ω. Check your board schematic and set accordingly.
// The voltage divider (VolR1=1880K, VolR2=1K) matches your schematic by default.
#define CURRENT_SHUNT_OHM  0.001f    // ← adjust to your actual shunt resistor

// ── HLW8032 library instance ──────────────────────────────────────────────────
static Hlw8032 hlw;

// ── Shared power data (written by callback, read by I2C ISR) ─────────────────
volatile float g_voltage   = 0.0f;
volatile float g_current   = 0.0f;
volatile bool  g_dataValid = false;
float k_v = 230 / 10634601.00;

// ── I2C transmit buffer ───────────────────────────────────────────────────────
static uint8_t txBuf[11];  // bumped from 10 -> 11 to add a dedicated relay-state byte

// Your actual divider ratio: 4x470K / 1K = 1880
// The library gives raw Vrms without divider scaling.
// Calibration factor: measured 230V actual → library outputs ~10,586,009
// So: scale = 230.0 / 10586009.0
#define V_SCALE  (230.0f / 10586009.0f)   // replace 10586009 with whatever your board reads
#define I_SCALE  (0.34f / 0.045f)        // calibrate similarly once V is correct

// ─────────────────────────────────────────────────────────────────────────────
// Enumeration-phase I2C receive handler (from daisy_slave.ino, unchanged)
// This function runs automatically in the background when the Master sends data
// ─────────────────────────────────────────────────────────────────────────────
void receiveEvent(int bytes) {
    if (!adress_assigned) {
        // Enumeration phase: read new address
        if (Wire.available()) receivedAddress = Wire.read();
    } else {
        // Operational phase: handle commands separately
        if (Wire.available()) operationalCommand = Wire.read();
    }
    while (Wire.available()) Wire.read();
}

// ─────────────────────────────────────────────────────────────────────────────
// HLW8032 power data callback (from attiny814_slave_powerIC.ino, unchanged)
// Called by hlw.rxProcess() when a valid 24-byte frame is decoded.
// ─────────────────────────────────────────────────────────────────────────────
void onPowerData(int magic, float Vrms, float Irms, float P, float CF)
{
  uint8_t savedSREG = SREG;
  cli();
  g_voltage   = Vrms * V_SCALE;
  g_current   = Irms * I_SCALE;
  g_dataValid = true;
  SREG = savedSREG;
}

// ─────────────────────────────────────────────────────────────────────────────
// I2C requestEvent — fired by Wire ISR when master does a read
// (from attiny814_slave_powerIC.ino, unchanged)
// ─────────────────────────────────────────────────────────────────────────────
void onRequest()
{
  if (g_dataValid)
  {
    float v = g_voltage;
    // If relay is OFF, report current as a constant 0.00 to the master.
    // This only affects what is TRANSMITTED — the underlying g_current
    // value/acquisition from onPowerData() is left completely untouched.
    float i = (state == HIGH) ? g_current : 0.0f;

    txBuf[0] = 0xAA;             // valid sentinel
    memcpy(&txBuf[1], &v, 4);   // voltage float, bytes 1-4
    memcpy(&txBuf[5], &i, 4);   // current float, bytes 5-8
  }
  else
  {
    txBuf[0] = 0xEE;             // not-ready sentinel
    memset(&txBuf[1], 0, 8);
  }

  // NEW: relay state byte, byte 9 — 0x01 = ON, 0x00 = OFF
  txBuf[9] = (state == HIGH) ? 0x01 : 0x00;

  // XOR checksum of bytes 0-9 (extended by one byte to cover the new relay field)
  uint8_t chk = 0;
  for (uint8_t k = 0; k < 10; k++) chk ^= txBuf[k];
  txBuf[10] = chk;

  Wire.write(txBuf, 11);
}

// ─────────────────────────────────────────────────────────────────────────────
// Bring up HLW8032 USART + relay/touch pins. Called once address is locked in.
// (Body taken verbatim from attiny814_slave_powerIC.ino's setup(), minus the
//  Wire.begin/Wire.onRequest lines, which are handled by the enumeration phase
//  so the chip ends up listening on its NEWLY ASSIGNED address.)
// ─────────────────────────────────────────────────────────────────────────────
void startPowerMonitoring()
{
  // ── HLW8032 library setup ────────────────────────────────────────────────
  hlw.setCF(CURRENT_SHUNT_OHM);   // set shunt resistor value
  // hlw.setVF(...)  ← not needed; default VolR1/VolR2 = 1880K/1K = your schematic
  hlw.setVF(k_v);

  hlw.onReceiveCallBack(onPowerData);

  // ── USART0 bare-metal: 4800 8E1 on PB3 (default RX, no PORTMUX needed) ──
  // Baud = 64 * F_CPU / (16 * baud)  [normal-speed async]
  // Assumes F_CPU = 10 MHz (megaTinyCore default for ATtiny814)
  uint32_t baud_reg = (uint32_t)64 * F_CPU / (16UL * HLW_BAUD);
  USART0.BAUD  = (uint16_t)baud_reg;
  USART0.CTRLC = USART_CMODE_ASYNCHRONOUS_gc
               | USART_PMODE_EVEN_gc
               | USART_SBMODE_1BIT_gc
               | USART_CHSIZE_8BIT_gc;
  USART0.CTRLB = USART_RXEN_bm;   // RX only

  pinMode(touch_sensor, INPUT_PULLUP);
  pinMode(relay, OUTPUT);
  digitalWrite(relay, state);
}

// ─────────────────────────────────────────────────────────────────────────────
void setup() {
  pinMode(inputPin, INPUT);
  pinMode(outputPin, OUTPUT);
  pinMode(ledPin, OUTPUT);
  Wire.swap(1);
  digitalWrite(outputPin, LOW);

  // ── PHASE 1: Address enumeration (from daisy_slave.ino, unchanged) ──────
  while (!adress_assigned) {

    // 1. Join bus as 0x00 if we are enabled by the previous chip
    if (digitalRead(inputPin) == HIGH && !i2cStarted) {
      Wire.begin(0x00);             // Join the bus listening to the broadcast address
      Wire.onReceive(receiveEvent); // Attach the interrupt handler to catch the Master's message
      i2cStarted = true;
    }
    // 2. If we caught a broadcast address and haven't locked it in yet
    if (i2cStarted && receivedAddress != 0 && myAddress == 0) {
      myAddress = receivedAddress;

      Wire.end();                   // Shut down I2C to clear the 0x00 identity
      Wire.swap(1);
      Wire.begin(myAddress);        // Re-join the bus with our new unique identity
      Wire.onReceive(receiveEvent); // Re-attach the handler so the Master can talk to us later

      digitalWrite(outputPin, HIGH); // Pass the torch: Enable the next chip in the chain

      // Blink LED to confirm address assignment
      adress_assigned = true;
    }
    // ... (Once myAddress != 0, you can handle normal operational logic here) ...
  }
  delay(1000);

  // ── PHASE 2: Now that myAddress is locked in, start power monitoring ────
  // Re-attach onRequest under our NEW address so the ESP32 master can poll
  // this specific chip's voltage/current data (was hardcoded 0x10 before).
  Wire.onRequest(onRequest);
  startPowerMonitoring();
}


void loop() {
  // ── Relay / touch-sensor toggle (from attiny814_slave_powerIC.ino, unchanged) ──
  if (digitalRead(touch_sensor) == HIGH && (millis() - lastDebounceTime) > debounceDelay) {
        state = !state;
        digitalWrite(relay, state ? HIGH : LOW);

        lastDebounceTime = millis();
    }

  // ── HLW8032 UART polling (from attiny814_slave_powerIC.ino, unchanged) ──────
  // ── Remote relay command from ESP32 master (I2C write, operational phase) ──
  // receiveEvent() already captures this into operationalCommand; we only
  // need to act on it here. 0x01 = ON, 0x00 = OFF, 0xFF = nothing pending.
  if (operationalCommand != 0xFF) {
    byte cmd = operationalCommand;
    operationalCommand = 0xFF;   // clear so we don't reprocess it

    if (cmd == 0x01 || cmd == 0x00) {
      state = (cmd == 0x01) ? HIGH : LOW;
      digitalWrite(relay, state);
      lastDebounceTime = millis();  // avoid a touch-press racing this
    }
  }


  if (USART0.STATUS & USART_RXCIF_bm)
  {
    uint8_t errFlags = USART0.RXDATAH;  // must read high byte first
    uint8_t data     = USART0.RXDATAL;

    // Drop byte on framing or parity error; library will re-sync on next 0x55
    if (!(errFlags & (USART_FERR_bm | USART_PERR_bm)))
    {
      hlw.rxProcess(data);  // library handles framing, checksum, and callback
    }
  }
}
