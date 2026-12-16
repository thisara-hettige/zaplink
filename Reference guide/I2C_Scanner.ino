/*
 * ============================================================================
 * I2C SCANNER - Detect and List All Devices on I2C Bus
 * ============================================================================
 * 
 * This sketch helps identify all I2C devices connected to the ESP32
 * Use this to verify ATtiny814 boards have correct addresses
 * 
 * Upload this to ESP32, open Serial Monitor at 115200 baud
 * 
 */

#include <Wire.h>

// I2C Configuration
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22

void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("\n\n=== I2C Bus Scanner ===\n");
  
  // Initialize I2C
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(100000);  // 100 kHz
  
  Serial.println("Initializing I2C Bus...");
  Serial.print("SDA: GPIO ");
  Serial.print(I2C_SDA_PIN);
  Serial.print(" | SCL: GPIO ");
  Serial.print(I2C_SCL_PIN);
  Serial.println("\n");
  
  delay(100);
}

void loop() {
  byte error, address;
  int nDevices;

  Serial.println("Scanning I2C bus from 0x00 to 0x7F...\n");

  nDevices = 0;
  for (address = 0x01; address < 0x7F; address++) {
    // The i2c_scanner uses the return value of
    // the Write.endTransmission to see if
    // a device did acknowledge to the address.
    Wire.beginTransmission(address);
    error = Wire.endTransmission();

    if (error == 0) {
      Serial.print("I2C device found at address 0x");
      if (address < 16) {
        Serial.print("0");
      }
      Serial.print(address, HEX);
      Serial.println(" !");

      nDevices++;
    }
    else if (error == 4) {
      Serial.print("Unknown error at address 0x");
      if (address < 16) {
        Serial.print("0");
      }
      Serial.println(address, HEX);
    }
  }

  if (nDevices == 0) {
    Serial.println("No I2C devices found\n");
  } else {
    Serial.print("Found ");
    Serial.print(nDevices);
    Serial.println(" device(s)\n");
  }

  Serial.println("Scanning again in 5 seconds...\n");
  delay(5000); // wait 5 seconds for next scan
}

/*
 * EXPECTED OUTPUT (if ATtiny814 boards are connected):
 * 
 * Scanning I2C bus from 0x00 to 0x7F...
 * 
 * I2C device found at address 0x08 !
 * I2C device found at address 0x09 !
 * I2C device found at address 0x0A !
 * I2C device found at address 0x0B !
 * I2C device found at address 0x0C !
 * Found 5 device(s)
 * 
 * Scanning again in 5 seconds...
 * 
 * ============================================================================
 * TROUBLESHOOTING:
 * 
 * No devices found:
 * - Check ATtiny814 power (should be 3.3V)
 * - Check SDA/SCL wiring
 * - Verify pull-up resistors (4.7kΩ each)
 * - Check ATtiny814 I2C address configuration
 * 
 * Wrong addresses appearing:
 * - Verify ATtiny814 I2C address jumpers
 * - Check for address conflicts (two boards with same address)
 * 
 * ============================================================================
 */
