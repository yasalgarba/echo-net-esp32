ECHO-Net v2
A Connectionless, Hop-Bounded Off-Grid Mesh Network for Emergency Telemetry and Alerting Over ESP-NOW
====================================================================================================
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Arduino ESP32](https://img.shields.io/badge/Arduino%20ESP32-2.x%20%7C%203.x-00979D.svg)](https://github.com/espressif/arduino-esp32)
[![GitHub Release](https://img.shields.io/github/v/release/yasalgarba/echo-net-esp32)](https://github.com/yasalgarba/echo-net-esp32/releases)
[![DOI](https://zenodo.org/badge/DOI/10.5281/zenodo.24842110.svg)](https://doi.org/10.5281/zenodo.24842110)

Overview
--------
ECHO-Net v2 (*Emergency, Connectionless, Hop-bounded, Off-grid*) is a low-power, off-grid mesh communication system built on ESP32 microcontrollers over **ESP-NOW** for disaster response, blackouts, and resource-limited environments where cellular towers, Wi-Fi routers, or internet access are unavailable[cite: 1, 22, 23, 24]. It connects remote field nodes, intermediate relay nodes, and a central relief/command node so people can send coded alerts, safe check-ins, cancellations, and environmental telemetry—and receive delivery receipts and human operator acknowledgements—without external network infrastructure[cite: 1, 22, 23, 24].

## Why
Natural disasters, grid blackouts, and infrastructure failures can disable cellular base stations and internet backhaul, cutting communication during the first critical hours of an emergency[cite: 1, 22]. ECHO-Net v2 lets people at a remote site (such as a flooded village) send coded alerts and temperature/humidity readings to a help center over radio hops with no external network infrastructure[cite: 1, 4, 22, 23].

## What It Does
- **Three alert buttons** at the field node: **RED** (rescue / medical), **YELLOW** (supplies / help), **GREEN** (I am safe; held 1.5 s = cancel)[cite: 2, 23].
- **Reliable delivery on top of connectionless ESP-NOW:** Urgent packets are sent as three copies a few milliseconds apart, relays forward them immediately, the center returns an automatic **receipt** (`T_RCPT`), and the field node keeps retrying (never gives up) until it gets one[cite: 2, 22, 23]. The operator's **ACK** (`T_ACK`) is a separate, human confirmation[cite: 2, 22, 23].
- **Latched alarm** at the center: Lights and buzzer stay on until the operator acknowledges; the OLED shows the site name, what is needed, waiting time, and route, alongside site temperature/humidity and a map of all nodes[cite: 2, 22].
- **Self-monitoring:** Center beacon (`T_BEACON` every 3 s so field nodes show whether the network is alive), relay `HELLO` (`T_HELLO` every 10 s), and `OFFLINE` detection[cite: 2, 22, 23, 24].
- **Self-healing:** Keep-alive repeats let the center rebuild an alert after a center reboot and repair a lost ACK, while time-windowed duplicate suppression (`DUP_WINDOW_MS`) makes reboots safe[cite: 22, 23, 24].

## Key Features
- **Connectionless ESP-NOW Mesh & Hop-Bounded Flooding:** Operates on a fixed Wi-Fi channel (`1`) with a configurable hop limit (`START_TTL = 4`), time-windowed duplicate suppression (`DUP_WINDOW_MS`), and random forwarding delays (`FWD_DELAY_MIN`–`FWD_DELAY_MAX`), while forwarding urgent packets immediately with redundancy[cite: 22, 23, 24].
- **Separate Machine Receipt and Human Acknowledgement:** Field nodes retry unconfirmed alerts with backoff and keep-alive intervals until a delivery receipt (`T_RCPT`) arrives; operators press `ACK` to send `T_ACK`, confirming help is on the way[cite: 2, 22, 23].
- **Latched Alarms, Operator Controls, & Offline Detection:** The center node maintains per-site state, sounds latched audible/visual alarms until acknowledged, supports 30-second buzzer muting (`MUTE`) and clearing (`CLEAR`), broadcasts periodic beacons (`T_BEACON`), and flags silent nodes as `OFFLINE`[cite: 2, 22].
- **Multi-Site OLED Dashboard & Node Status UI:** A FreeRTOS UI task on Core 0 drives a 128x64 I2C OLED display showing live site counts, active alerts, waiting timers, hop counts, rotating telemetry, and a node map strip, complemented by PWM/status LEDs and a buzzer[cite: 22].
- **Periodic Telemetry & Privacy-Minded Payloads:** Field nodes report temperature and humidity from a DHT11 sensor alongside short non-personal site labels (no patient or personal names, as packets are unencrypted in this build)[cite: 3, 22, 23].
- **Arduino IDE Compatible:** Works with ESP32 Arduino core `2.x` or `3.x` (core `3.x` provides RSSI values in receive callbacks)[cite: 1, 6, 22, 23, 24].

Hardware
--------
- **Center Node:** ESP32 Dev Module (`MAC EC:E3:34:1B:28:18`, `Node ID 1`) with a 0.96" I2C OLED (`0x3C`), active buzzer, 3 LEDs (red, yellow, green with `220 Ω` resistors), and 3 buttons (`ACK`, `CLEAR`, `MUTE`)[cite: 22].
- **Relay Node:** AI-Thinker ESP32-CAM (`MAC FC:E8:C0:A1:F3:04`, `Node ID 2`) with on-board status LED (`GPIO33`) and optional external `ALIVE` (`GPIO13`) and `LINK` (`GPIO14`) LEDs via `220 Ω` resistors[cite: 24].
- **Field Node:** ESP32-S3-CAM (`MAC 80:B5:4E:C5:DD:10`, `Node ID 3`, configurable `2–16`) with a DHT11 sensor, 3 alert/status LEDs (red, yellow, green with `220 Ω` resistors), and 3 buttons (`RED`, `YELLOW`, `GREEN`)[cite: 23].

All nodes share Wi-Fi channel `1` and use ESP-NOW with a 34-byte packed packet structure covering telemetry, alerts, receipts, acknowledgements, ping/pong measurements, center beacons (`3 s`), and relay `HELLO` packets (`10 s`)[cite: 22, 23, 24]. Field-to-center traffic is directed through the relay (`RELAY_MAC`), with optional MAC allow-listing (`USE_MAC_ALLOWLIST`) and bench-top line emulation (`EMULATE_LINE`)[cite: 22, 23, 24].

Software
--------
The repository provides three role-specific Arduino sketches:

- `ECHO_Center.ino` – Multi-site OLED dashboard (Core 0 task), latched alarm and buzzer logic, operator button handling (`ACK`, `CLEAR`, `MUTE`), periodic `T_BEACON` transmission, offline detection, and `p` serial ping testing[cite: 22].
- `ECHO_Relay.ino` – Packet forwarding with hop-bounded flooding and duplicate suppression, periodic `T_HELLO` heartbeats, and status/link LED indicators[cite: 24].
- `ECHO_Field.ino` – `RED` (medical/rescue), `YELLOW` (supplies/help), and `GREEN` (short press = safe check-in; 1.5 s hold = cancel alert) button handling, alert retries and keep-alives, DHT11 telemetry, RGB status LEDs, and serial test commands (`1`, `2`, `3`, `c`, `p`, `b`)[cite: 23].

Each sketch documents board selection, pin assignments, and compile-time configuration options in its top header comment[cite: 22, 23, 24].

Getting Started
---------------
1. **Install IDE & Board Support:** Install Arduino IDE (or VS Code with PlatformIO) and add the **esp32 by Espressif Systems** board package (`2.x` or `3.x`)[cite: 6, 22, 23, 24].
2. **Install Libraries:** Install the required libraries via the Library Manager:
   - `Adafruit SSD1306`[cite: 6, 22]
   - `Adafruit GFX Library`[cite: 6, 22]
   - `DHT sensor library` and `Adafruit Unified Sensor` (for the field node)[cite: 6, 23]
3. **Wire the Hardware:** Connect LEDs, buttons, buzzer, OLED, and DHT11 according to the pin definitions in each sketch's header comment, avoiding restricted/strapping/flash/PSRAM/camera pins on each board[cite: 6, 22, 23, 24].
4. **Configure & Upload:** Set `NODE_ID`, `SITE_LABEL` / screen text, `EMULATE_LINE`, and `ALLOWED_MACS` (or `USE_MAC_ALLOWLIST`), select the target board and PSRAM/flash options (for ESP32-S3), and flash at `115200` baud (for AI-Thinker ESP32-CAM, use a USB-serial / `ESP32-CAM-MB` adapter and tie `GPIO0` to `GND` during upload, then remove and reset)[cite: 22, 23, 24].
5. **Power Safely:** Power all nodes from a solid `5 V / 1 A` supply, and place a `470 µF` capacitor across `5 V` and `GND` on the relay board to prevent Wi-Fi transmit brownouts[cite: 24].

Visuals & Documentation
-----------------------
| Relief Center OLED Preview |
| :---: |
| ![ECHO-Net v2 OLED Preview](docs/oled_preview_simulated.png) |
| Complete 3-Node Bench Setup |
| :---: |
![All Boards After Connection](docs/All_Board_after_connection.jpg) |

| Relief Center (`ESP32-Dev`) | Relay Node (`ESP32-CAM`) | Field Node (`ESP32-S3-CAM`) |
| :---: | :---: | :---: |
| ![Center Board After Connection](docs/centerBoard_after_connection.jpg) | ![Relay Board After Connection](docs/relayBoard_after_connection.jpg) | ![Field Board After Connection](docs/fieldBoard_after_connection.jpg) |

| ECHO-Net v2 in Action |
| :---: |
| ![Center Board After Connection](docs/echo-net-demo.gif) |

Additional hardware photos (before connection), schematics/notes (`docs/architecture.md`, `docs/wiring.md`), experiment logs/guides (`docs/experiments.md`), and the full report (`docs/ECHO-Net_v2_Full_Report.pdf`) are stored in `docs/`, while evaluation logs and plots live in `data/` and `results/`[cite: 10, 27].

Limitations & Future Work
-------------------------
This build is a prototype rather than a certified emergency or medical system[cite: 5]: ESP-NOW packets here are unencrypted (MAC allow-listing is a filter, not cryptographic security)[cite: 22, 23, 24], flooding and 2.4 GHz wireless face congestion and range limits across walls or wide areas[cite: 4, 5, 10], and DHT11 operating limits apply in high heat[cite: 5]. Planned extensions include encrypted ESP-NOW, LoRa links for extended range, non-volatile node ID/label storage, deep-sleep battery operation, additional sensors (such as water-level sensing), and multi-center redundancy[cite: 5, 10].

## Citation

If you use ECHO-Net in your research or project, please cite it using the **Cite this repository** button in the sidebar or the BibTeX entry below:

```bibtex
@software{garba_2026_echo_net,
  author       = {Garba, Yasal},
  title        = {{ECHO-Net: A Connectionless, Hop-Bounded Off-Grid Mesh Network for Emergency Telemetry and Alerting Over ESP-NOW}},
  month        = dec,
  year         = 2026,
  publisher    = {Zenodo},
  version      = {v1.0.0},
  doi          = {10.5281/zenodo.24842110},
  mail          = {yasalgarba10@gmail.com}
}
```


Repository Layout
-----------------
```text
echo-net-esp32/
├── .gitignore
├── CITATION.cff
├── CODE_OF_CONDUCT.md
├── CONTRIBUTING.md
├── experiment.txt
├── LICENSE
├── QUICK_START.md
├── README.md
├── data/
│   ├── .gitkeep
│   ├── aborted_run01_field.log
│   ├── lab_E1_run01_field.log
│   ├── lab_E1_run01_field.ts.log
│   ├── lab_E1_run02_field.log
│   ├── lab_E1_run02_field.ts.log
│   ├── lab_E1_run03_field.log
│   └── lab_E1_run03_field.ts.log
├── docs/
│   ├── All_Board_after_connection.jpg
│   ├── All_Board_before_connection.jpg
│   ├── architecture.md
│   ├── centerBoard_after_connection.jpg
│   ├── centerBoard_before_connection.jpg
│   ├── ECHO-Net Measurement Day Checklist (Experiment E1).pdf
│   ├── echo-net-demo.gif
│   ├── ECHO-Net_v2_Full_Report.pdf
│   ├── experiments.md
│   ├── fieldBoard_after_connection.jpg
│   ├── fieldBoard_before_connection.jpg
│   ├── oled_preview_simulated.png
│   ├── relayBoard_after_connection.jpg
│   ├── relayBoard_before_connection.jpg
│   ├── wiring.md
│   └── wiring.png
├── firmware/
│   ├── baseline-v1/
│   │   ├── ECHO_Center.ino
│   │   ├── ECHO_Field.ino
│   │   ├── ECHO_Relay.ino
│   │   └── README.md
│   ├── ECHO_ButtonTest/
│   │   └── ECHO_ButtonTest.ino
│   ├── ECHO_Center/
│   │   └── ECHO_Center.ino
│   ├── ECHO_Field/
│   │   └── ECHO_Field.ino
│   ├── ECHO_LinkTest/
│   │   └── ECHO_LinkTest.ino
│   └── ECHO_Relay/
│       └── ECHO_Relay.ino
├── paper/
│   ├── main.tex
│   ├── README.md
│   └── references.bib
├── results/
│   ├── .gitkeep
│   ├── aborted_run01_alert_delay_hist.png
│   ├── E1_run01_alert_delay_hist.png
│   ├── E1_run02_alert_delay_hist.png
│   ├── E1_run03_alert_delay_hist.png
│   └── pilot4_run01_alert_delay_hist.png
└── tools/
    ├── analyze.py
    ├── logger.py
    └── stats_helpers.py

