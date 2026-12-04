ECHO-Net v2
A Connectionless, Hop-Bounded Off-Grid Mesh Network for Emergency Telemetry and Alerting Over ESP-NOW
====================================================================================================
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Arduino ESP32](https://img.shields.io/badge/Arduino%20ESP32-2.x%20%7C%203.x-00979D.svg)](https://github.com/espressif/arduino-esp32)
[![GitHub Release](https://img.shields.io/github/v/release/yasalgarba/echo-net-esp32)](https://github.com/yasalgarba/echo-net-esp32/releases)

Overview
--------
ECHO-Net v2 (*Emergency, Connectionless, Hop-bounded, Off-grid*) is a low-power, off-grid mesh communication system built on ESP32 microcontrollers over **ESP-NOW** for disaster response, blackouts, and resource-limited environments where cellular towers, Wi-Fi routers, or internet access are unavailable. It connects remote field nodes, intermediate relay nodes, and a central relief/command node so people can send coded alerts, safe check-ins, cancellations, and environmental telemetry—and receive delivery receipts and human operator acknowledgements—without external network infrastructure.

## Why
Natural disasters, grid blackouts and infrastructure failures can disable cellular base stations and internet
 back-haul, cutting
communication during the first hours of an emergency. ECHO-Net lets people at a remote site (for example a
 flooded village) send
a coded alert and a temperature report to a help center, over several radio hops, with no network infrastructure
 at all.
## What it does
- **Three alert buttons** at the field node: RED (rescue / medical), YELLOW (supplies / help), GREEN (I am safe;
 held 1.5 s = cancel).
- **Reliable delivery on top of connectionless ESP-NOW:** urgent packets are sent as three copies a few
 milliseconds apart, relays
 forward them immediately, the center returns an automatic **receipt**, and the field node keeps retrying
 (never gives up)
 until it gets one. The operator's **ACK** is a separate, human confirmation.
- **Latched alarm** at the center: lights and buzzer stay on until the operator acknowledges; OLED shows the
 site name,
 what is needed, waiting time and route; temperature and humidity of each site; a map of all nodes.
- **Self-monitoring:** center beacon (field nodes show whether the network is alive), relay HELLO, OFFLINE
 detection.
- **Self-healing:** keep-alive repeats let the center rebuild an alert after a center reboot and repair a lost
 ACK;
 time-windowed duplicate suppression makes reboots safe.



##Key Features
------------
- **Connectionless ESP-NOW Mesh & Hop-Bounded Flooding:** Operates on a fixed Wi-Fi channel (`1`) with a configurable hop limit (`START_TTL = 4`), duplicate suppression with a time window (`DUP_WINDOW_MS`), and random forwarding delays (`FWD_DELAY_MIN`–`FWD_DELAY_MAX`), while forwarding urgent packets immediately with redundancy.
- **Separate Machine Receipt and Human Acknowledgement:** Field nodes retry unconfirmed alerts with backoff and keep-alive intervals until a delivery receipt (`T_RCPT`) arrives; operators press `ACK` to send `T_ACK`, confirming help is on the way.
- **Latched Alarms, Operator Controls, & Offline Detection:** The center node maintains per-site state, sounds latched audible/visual alarms until acknowledged, supports 30-second buzzer muting (`MUTE`) and clearing (`CLEAR`), broadcasts periodic beacons (`T_BEACON`), and flags silent nodes as `OFFLINE`.
- **Multi-Site OLED Dashboard & Node Status UI:** A FreeRTOS UI task on Core 0 drives a 128x64 I2C OLED display showing live site counts, active alerts, waiting timers, hop counts, rotating telemetry, and a node map strip, complemented by PWM/status LEDs and a buzzer.
- **Periodic Telemetry & Privacy-Minded Payloads:** Field nodes report temperature and humidity from a DHT11 sensor alongside short non-personal site labels (no patient or personal names, as packets are unencrypted in this build).
- **Arduino IDE Compatible:** Works with ESP32 Arduino core `2.x` or `3.x` (core `3.x` provides RSSI values in receive callbacks).

Hardware
--------
- **Center Node:** ESP32 Dev Module (`MAC EC:E3:34:1B:28:18`, `Node ID 1`) with a 0.96" I2C OLED (`0x3C`), active buzzer, 3 LEDs (red, yellow, green with `220 Ω` resistors), and 3 buttons (`ACK`, `CLEAR`, `MUTE`).
- **Relay Node:** AI-Thinker ESP32-CAM (`MAC FC:E8:C0:A1:F3:04`, `Node ID 2`) with on-board status LED (`GPIO33`) and optional external `ALIVE` (`GPIO13`) and `LINK` (`GPIO14`) LEDs via `220 Ω` resistors.
- **Field Node:** ESP32-S3-CAM (`MAC 80:B5:4E:C5:DD:10`, `Node ID 3`, configurable `2–16`) with a DHT11 sensor, 3 alert/status LEDs (red, yellow, green with `220 Ω` resistors), and 3 buttons (`RED`, `YELLOW`, `GREEN`).

All nodes share Wi-Fi channel `1` and use ESP-NOW with a 34-byte packed packet structure covering telemetry, alerts, receipts, acknowledgements, ping/pong measurements, center beacons (`3 s`), and relay `HELLO` packets (`10 s`). Field-to-center traffic is directed through the relay (`RELAY_MAC`), with optional MAC allow-listing (`USE_MAC_ALLOWLIST`) and bench-top line emulation (`EMULATE_LINE`).

Software
--------
The repository provides three role-specific Arduino sketches:

- `ECHO_Center.ino` – Multi-site OLED dashboard (Core 0 task), latched alarm and buzzer logic, operator button handling (`ACK`, `CLEAR`, `MUTE`), periodic `T_BEACON` transmission, offline detection, and `p` serial ping testing.
- `ECHO_Relay.ino` – Packet forwarding with hop-bounded flooding and duplicate suppression, periodic `T_HELLO` heartbeats, and status/link LED indicators.
- `ECHO_Field.ino` – `RED` (medical/rescue), `YELLOW` (supplies/help), and `GREEN` (short press = safe check-in; 1.5 s hold = cancel alert) button handling, alert retries and keep-alives, DHT11 telemetry, RGB status LEDs, and serial test commands (`1`, `2`, `3`, `c`, `p`, `b`).

Each sketch documents board selection, pin assignments, and compile-time configuration options in its top header comment.

Getting Started
---------------
1. **Install IDE & Board Support:** Install Arduino IDE (or VS Code with PlatformIO) and add the **esp32 by Espressif Systems** board package (`2.x` or `3.x`).
2. **Install Libraries:** Install the required libraries via the Library Manager:
   - `Adafruit SSD1306`
   - `Adafruit GFX Library`
   - `DHT sensor library` and `Adafruit Unified Sensor` (for the field node)
3. **Wire the Hardware:** Connect LEDs, buttons, buzzer, OLED, and DHT11 according to the pin definitions in each sketch's header comment, avoiding restricted/strapping/flash/PSRAM/camera pins on each board.
4. **Configure & Upload:** Set `NODE_ID`, `SITE_LABEL` / screen text, `EMULATE_LINE`, and `ALLOWED_MACS` (or `USE_MAC_ALLOWLIST`), select the target board and PSRAM/flash options (for ESP32-S3), and flash at `115200` baud (for AI-Thinker ESP32-CAM, use a USB-serial / `ESP32-CAM-MB` adapter and tie `GPIO0` to `GND` during upload, then remove and reset).
5. **Power Safely:** Power all nodes from a solid `5 V / 1 A` supply, and place a `470 µF` capacitor across `5 V` and `GND` on the relay board to prevent Wi-Fi transmit brownouts.

Visuals & Documentation
-----------------------
Add diagrams, bench photos, and evaluation outputs to `docs/` and `results/` and reference them in your README:

- **System Architecture & Wiring (`docs/architecture.png`, `docs/wiring.png`):** Topology diagram showing field, relay, and center nodes, packet flow, and pin connections.
- **Hardware & OLED Photos (`docs/setup_all.jpg`, `docs/center_oled.jpg`, `docs/field_node.jpg`, `docs/relay_node.jpg`):** Bench setup and close-ups of the OLED in standby/telemetry, active alert, and offline states.
- **Demo & Measurement Plots (`docs/demo.gif`, `results/delay_by_hops.png`, `results/success_by_distance.png`):** Short end-to-end alert/ACK capture and plots generated from serial logs.

Limitations & Future Work
-------------------------
This build is a prototype rather than a certified emergency or medical system: ESP-NOW packets here are unencrypted (MAC allow-listing is a filter, not cryptographic security), flooding and 2.4 GHz wireless face congestion and range limits across walls or wide areas, and DHT11 operating limits apply in high heat. Planned extensions include encrypted ESP-NOW, LoRa links for extended range, non-volatile node ID/label storage, deep-sleep battery operation, additional sensors (such as water-level sensing), and multi-center redundancy.

Repository Layout
-----------------
```text
echo-net-esp32/
├── README.md
├── firmware/
│   ├── ECHO_Center/
│   │   └── ECHO_Center.ino
│   ├── ECHO_Relay/
│   │   └── ECHO_Relay.ino
│   ├── ECHO_Field/
│   │   └── ECHO_Field.ino
│   └── HardwareTest/
│       └── HardwareTest.ino
├── tools/
│   ├── logger.py
│   └── analyze.py
├── data/
├── results/
└── docs/
    ├── All_Board_after_connection.jpg
    ├── All_Board_before_connection.jpg
    ├── ECHO-Net_v2_Full_Report.pdf
    ├── architecture.md
    ├── centerBoard_after_connection.jpg
    ├── centerBoard_before_connection.jpg
    ├── experiments.md
    ├── fieldBoard_after_connection.jpg
    ├── fieldBoard_before_connection.jpg
    ├── oled_preview_simulated.png
    ├── relayBoard_after_connection.jpg
    ├── relayBoard_before_connection.jpg
    └── wiring.md
