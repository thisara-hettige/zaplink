# ZapLink — Modular Smart Power Strip with Per-Socket Telemetry

**ZapLink** is a modular, expandable 230 V AC smart power strip featuring per-socket energy metering, capacitive touch control, automatic daisy-chain module discovery, and a real-time Firebase web dashboard.

Designed and built as an **EN1190 Engineering Design Project** at the Department of Electronic and Telecommunication Engineering, University of Moratuwa.

- **Live Web Dashboard:** [zaplinksmart.web.app](https://zaplinksmart.web.app) / [smart-power-strip-86a22.web.app](https://smart-power-strip-86a22.web.app/)
- **Full Technical Report:** [Docs/Final Report.pdf](Docs/Final%20Report.pdf)
- **Presentation:** [Docs/Final_Presentation.pdf](Docs/Final_Presentation.pdf)

<p align="center">
  <img src="Resources/images/IMG-20260705-WA0030.jpg" width="760" alt="ZapLink modular smart power strip with detached expansion unit">
</p>

## Key Capabilities

| Feature | Implementation |
|---|---|
| **Modular Expansion** | Base unit + snap-on slave socket modules linked via **IEC C13** (AC mains) and **spring-loaded pogo pins** (5 V DC + I²C bus). |
| **Auto-Addressing** | Dynamic I²C daisy-chain enumeration at boot—the ESP32 detects and assigns unique addresses (`0x11`, `0x12`, …) to every attached module. |
| **Per-Socket Metering** | Dedicated **HLW8032** energy-metering IC + 4 mΩ shunt per outlet for real-time voltage, current, and power measurement. |
| **Dual Control** | Capacitive touch button on each socket + bi-directional remote switching and NTP-backed timers from the web dashboard. |
| **Local & Cloud UI** | **1.3" OLED display** (chip ID, ON/OFF state, current, power) on the base unit + **Firebase Realtime Database** web dashboard. |
| **Protection & Isolation** | MOV surge clamping, NTC inrush limiting, input fuse, common-mode choke EMI filtering, and isolated **Hi-Link HLK-10M05** AC-DC supply. |

## How It Works (System Architecture)

<p align="center">
  <img src="Resources/images/ZapLink%20Block%20Diagram%20copy.png" width="850" alt="ZapLink system architecture block diagram">
</p>

### 1. Boot-Time Daisy-Chain Enumeration

Every modular unit runs identical firmware. At power-up, the ESP32 master assigns unique I²C addresses sequentially:

1. ESP32 drives `START_PIN` (`GPIO 5`) **HIGH** to wake Module 1.
2. Module 1 joins the I²C bus at default address `0x00`.
3. ESP32 writes the next available address (`0x11`, `0x12`, …) to `0x00`.
4. Module 1 switches to its assigned address and drives its chain-output pin **HIGH** to wake Module 2.
5. This repeats until no module responds, after which the ESP32 scans the bus to build the active socket map. *(The base unit's internal socket uses fixed address `0x10`.)*

### 2. I²C Telemetry Packet (11 Bytes, Slave → Master)

| Byte | Field | Description |
|---|---|---|
| `0` | Status | `0xAA` = valid telemetry, `0xEE` = pending |
| `1–4` | Voltage | `float` (IEEE 754, little-endian) |
| `5–8` | Current | `float` (`0.00` when relay is OFF) |
| `9` | Relay State | `0x01` = ON, `0x00` = OFF |
| `10` | Checksum | XOR of bytes `0–9` |

Master-to-slave switching commands send a single byte (`0x01` = ON, `0x00` = OFF).

## Hardware & PCB Design (`Altium/`)

Schematics and multi-layer PCB layouts were designed in **Altium Designer**:

- **Combined Final Projects:** [Altium/COMBINED/](Altium/COMBINED/) (`Base_Unit.PrjPcb`, `Modular_Unit.PrjPcb`, [final schematics.pdf](Altium/COMBINED/final%20schematics.pdf))
- **Standalone Master & Slave Projects:** [Altium/MASTER/](Altium/MASTER/) and [Altium/SLAVE/](Altium/SLAVE/)
- **Component Libraries & Datasheets:** [Resources/Components/](Resources/Components/)

<p align="center">
  <img src="Resources/images/IMG-20260617-WA0057.jpg" width="48%" alt="Master PCB layout in Altium Designer">
  <img src="Resources/images/IMG-20260617-WA0060.jpg" width="48%" alt="Master PCB 3D view in Altium Designer">
</p>

<p align="center">
  <img src="Resources/images/IMG-20260705-WA0050.jpg" width="48%" alt="Fabricated Master and Slave PCBs">
  <img src="Resources/images/IMG-20260705-WA0042.jpg" width="48%" alt="Chained Master and Slave PCBs mounted in enclosures">
</p>

### Key Hardware Bring-Up Fixes

- **I²C Pin Remapping:** Resolved a slave PCB pin-assignment mismatch in firmware using `Wire.swap(1)` on the ATtiny814 (`PA1`/`PA2`).
- **Relay Driver Upgrade:** Replaced the initial optocoupler relay drive stage (which lacked sufficient sink/source current) with a **2N2222 NPN transistor** + flyback diode stage.

### Measured Self-Draw Power Consumption

| Unit | Relay OFF | Relay ON |
|---|---|---|
| **Base Unit** | 0.04 W | 1.12 W |
| **Modular Slave Unit (each)** | 0.04 W | 0.52 W |

## Enclosure (`Enclosure/`)

The mechanical housing was designed in **SolidWorks** and 3D-printed in **PLA+** with M3 brass heat-set inserts, integrating IEC C13 panel connectors and spring-loaded pogo-pin blocks for tool-free module attachment:

- **SolidWorks Assembly & Parts:** [Enclosure/solidworks/](Enclosure/solidworks/) (`Assembly.SLDASM`, `.SLDPRT`, and component STEP models)
- **3D Print Files:** [Enclosure/stl/](Enclosure/stl/)
- **Neutral CAD Exports:** [Enclosure/step/](Enclosure/step/)
- **2D Profiles & Panel Drawings:** [Enclosure/dxf/](Enclosure/dxf/)

<p align="center">
  <img src="Resources/images/image%20(1).png" width="48%" alt="Transparent CAD enclosure assembly with PCBs">
  <img src="Resources/images/IMG-20260705-WA0026.jpg" width="48%" alt="IEC C13 power connector and 5-pin spring-loaded pogo-pin bus">
</p>

## Final Product in Operation

<p align="center">
  <img src="Resources/images/IMG-20260705-WA0024.jpg" width="48%" alt="ZapLink OLED boot display and AC power inlet">
  <img src="Resources/images/IMG-20260705-WA0034.jpg" width="48%" alt="ZapLink OLED showing live per-socket current telemetry">
</p>

## Firmware (`Firmware/`)

| Folder | Target | Environment |
|---|---|---|
| [Firmware/master_esp/](Firmware/master_esp/) | ESP32-WROOM-32D (Master) | PlatformIO (`platformio.ini`) |
| [Firmware/master_attiny/](Firmware/master_attiny/) | ATtiny814 (Base unit socket, fixed `0x10`) | Arduino IDE + `megaTinyCore` |
| [Firmware/modular_attiny/](Firmware/modular_attiny/) | ATtiny814 (Modular sockets, dynamic address) | Arduino IDE + `megaTinyCore` |

### Building & Flashing

1. **ESP32 Master:**
   - Set your `FIREBASE_HOST` and `FIREBASE_AUTH` in `Firmware/master_esp/src/main.cpp` locally before flashing (do not commit live credentials).
   - Build and flash via PlatformIO:
     ```bash
     cd Firmware/master_esp
     pio run -t upload && pio device monitor
     ```
   - On first boot, connect to the `ZapLink-Setup` Wi-Fi AP to provision your network credentials.
2. **ATtiny814 Slaves:**
   - Install **megaTinyCore**, **Hlw8032**, and **FastLED** in Arduino IDE.
   - Flash via UPDI programmer (`master_attiny.ino` for the base socket; `modular_attiny.ino` for modular sockets).

## Web Dashboard (`Webapp/`)

Built with **HTML, Tailwind CSS, and Firebase** (Authentication + Realtime Database):

- [Webapp/index.html](Webapp/index.html) / [Webapp/overview.html](Webapp/overview.html) / [Webapp/devices.html](Webapp/devices.html) / [Webapp/primary.html](Webapp/primary.html)
- Supports authenticated device pairing, live per-socket current/power readouts, remote ON/OFF toggling, countdown timers, and historical usage charts.
- Configured for Firebase Hosting via [Webapp/firebase.json](Webapp/firebase.json).

## Repository Structure

```text
.
├── Altium/             # Altium Designer schematics, PCB layouts, and PDFs
├── Docs/               # Final technical report and presentation
├── Enclosure/          # SolidWorks CAD, STEP, STL, and DXF files
├── Firmware/           # ESP32 PlatformIO master & ATtiny814 slave firmware
├── Reference guide/    # I²C setup, debugging guides, and scanner sketches
├── Resources/          # Component libraries, datasheets, BOQ, and project images
├── Webapp/             # Firebase web dashboard
└── README.md
```

## Safety Notice

This project interfaces directly with **230 V AC mains**. Always use proper electrical isolation, fusing, and protective enclosures when assembling, programming, or testing hardware.
