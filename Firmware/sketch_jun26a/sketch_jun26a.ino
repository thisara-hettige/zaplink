#include <Wire.h>
#include <tinyNeoPixel.h>  // Replace FastLED with this

#define LED_PIN     5       // NeoPixel data pin
#define NUM_LEDS    1       // Just 1 NeoPixel
#define SLAVE_ADDR  0x10   // Your fixed I2C address

// Initialize the NeoPixel object (Pass: count, pin, color-order + speed)
tinyNeoPixel leds = tinyNeoPixel(NUM_LEDS, LED_PIN, NEO_GRB + NEO_KHZ800);

// Volatile variables for interrupt sharing
volatile char commandChar = '\0';
volatile bool newCommandReceived = false;

void setup() {
  leds.begin(); // Initialize the data pin
  leds.clear();
  leds.show();
  
  //Wire.swap(1);
  Wire.begin(SLAVE_ADDR);
  Wire.onReceive(receiveEvent); 
}

void loop() {
  /*if (newCommandReceived) {
    char currentCmd = commandChar;
    newCommandReceived = false; 

    // Decode the character to choose the color
    switch (currentCmd) {
      case 'R': case 'r':
        leds.setPixelColor(0, leds.Color(255, 0, 0)); // Red
        break;
      case 'G': case 'g':
        leds.setPixelColor(0, leds.Color(0, 255, 0)); // Green
        break;
      case 'B': case 'b':
        leds.setPixelColor(0, leds.Color(0, 0, 255)); // Blue
        break;
      case 'O': case 'o':
        leds.setPixelColor(0, leds.Color(0, 0, 0));   // Off (Black)
        break;
      default:
        break;
    }

    // Safely update the LED outside of the interrupt space
    leds.show(); 
  }*/
}

// Automatically runs when the master sends data
void receiveEvent(int howMany) {
  if (Wire.available() > 0) {
    commandChar = Wire.read();     
    newCommandReceived = true;     
  }

  while (Wire.available()) {
    Wire.read();
  }
}