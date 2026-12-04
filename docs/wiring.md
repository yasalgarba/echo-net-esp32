# Wiring and board settings

Disconnect USB before wiring. ESP32 pins are 3.3 V logic.
- **LEDs:** GPIO -> 220 ohm resistor -> LED long leg (anode); LED short leg (cathode) -> GND.
- **Buttons:** one leg to the GPIO, the other leg **directly to a GND pin**. The internal pull-up is used, so no resistor is needed.
  A 4-leg tactile switch has two pairs of legs that are connected inside: use two **diagonal** legs.
- **Never** connect a button's ground leg to an LED or to another GPIO. Every part needs its own firm path to GND.
- Many breadboards have power rails that are **split in the middle**. Check the rail with a multimeter (continuity) or bridge it with a jumper.

## Who talks to whom
```
FIELD (ESP32-S3 CAM, node 3)  --unicast to the relay's MAC-->  RELAY (ESP32-CAM, node 2)  --broadcast-->  CENTER (ESP32 Dev, node 1)
FIELD  <--broadcast (receipts, ACKs, beacons)--  RELAY / CENTER
```
Everything the field board sends to the center is addressed to the relay's MAC address (so the first hop has MAC-level
acknowledgements and retries); the relay forwards it. The center and the relay broadcast their packets.

| Role | Board | MAC | Node ID |
|---|---|---|---|
| Center | ESP32 Dev Module | EC:E3:34:1B:28:18 | 1 |
| Relay | ESP32-CAM (AI Thinker) | FC:E8:C0:A1:F3:04 | 2 |
| Field | ESP32-S3 CAM (ESP32-S3-WROOM-1 + camera) | 80:B5:4E:C5:DD:10 | 3 |

## Center - ESP32 Dev Module
| Part | Part pin | ESP32 pin | Notes |
|---|---|---|---|
| OLED 0.96" (I2C, 0x3C) | VCC / GND / SDA / SCL | 3V3 / GND / GPIO21 / GPIO22 | 4-pin I2C version |
| Active buzzer module | VCC / I/O / GND | 3V3 / GPIO25 / GND | set `BUZZ_ACTIVE_HIGH 0` if it sounds constantly |
| Button ACK | | GPIO13 | acknowledges the most urgent pending alert |
| Button CLEAR | | GPIO14 | closes the oldest acknowledged alert |
| Button MUTE | | GPIO18 | mutes the buzzer for 30 s (toggle) |
| LEDs red / yellow / green | | GPIO26 / GPIO33 / GPIO32 | |

## Field - ESP32-S3 CAM
| Part | Part pin | ESP32-S3 pin | Notes |
|---|---|---|---|
| DHT11 module | VCC / DATA / GND | 3V3 / GPIO21 / GND | a bare 4-pin sensor needs a 10k pull-up |
| Button RED | | GPIO1 | rescue / medical |
| Button YELLOW | | GPIO2 | supplies / help |
| Button GREEN | | GPIO14 | short press = I am safe, hold 1.5 s = cancel |
| LED red / yellow / green | | GPIO41 / GPIO42 / GPIO47 | |

These seven pins are the ones left free on this board: they are not used by the camera, flash/PSRAM (GPIO26-37), the SD-card
slot (38-40), USB (19, 20), the UART (43, 44), the boot straps (0, 3, 45, 46) or the on-board RGB LED (48).
Arduino IDE: Tools > Board "ESP32S3 Dev Module"; match the PSRAM option to the module (N8 / R2 / R8).
If the Serial Monitor is silent use the UART port or enable "USB CDC On Boot".

## Relay - ESP32-CAM AI Thinker
| Part | ESP32-CAM pin | Notes |
|---|---|---|
| On-board red LED | GPIO33 (active low) | blinks every 2 s when alive, flickers on packets; nothing to wire |
| Optional ALIVE LED | GPIO13 -> 220R -> LED -> GND | short blink once a second = powered and running |
| Optional LINK LED | GPIO14 -> 220R -> LED -> GND | solid = hears both the field board and the center; slow blink = hears only one; off = neither |

Arduino IDE: Tools > Board "AI Thinker ESP32-CAM". Power from a solid 5 V / 1 A supply (+470 uF). The ESP32-CAM has no USB port:
use the ESP32-CAM-MB adapter or a USB-serial adapter, and connect GPIO0 to GND only while uploading.

## Network settings (identical in all sketches)
`WIFI_CHANNEL 1`, `START_TTL 4`, `MAX_NODES 16`, `DUP_WINDOW_MS 2000`, `EMULATE_LINE 0`, `USE_MAC_ALLOWLIST 1`.
Field: `TELEMETRY_MS 8000`, `KEEPALIVE_MS 2500`, `LINK_TIMEOUT_MS 10000`. Center: `BEACON_MS 3000`, `OFFLINE_FIELD_MS 26000`.
Relay: `HELLO_MS 10000`, `CENTER_TIMEOUT_MS 10000`, `FIELD_TIMEOUT_MS 25000`.

## If a button reacts late or not at all
1. Upload `firmware/ECHO_ButtonTest` to the field board and press each button: a clean press prints a few edges that settle in
   under 5 ms. Many edges or a long settling time means a weak or floating ground, a split breadboard rail or a loose wire.
2. Check the LEDs with the same sketch (each colour blinks three times at start-up; keys 1/2/3 switch them on and off).
3. Optional hardening: a 10k external pull-up from each button's GPIO to 3V3 and a 100 nF capacitor across the button.
