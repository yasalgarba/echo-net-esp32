# Experiment protocol

Goal: measure how reliably and how fast ECHO-Net delivers an alert, and how it behaves under loss, distance, interference,
reboots and failures. **Only measured values go into the README, CV and paper.**

## 1. Setup for every run
1. Record: date and time, location, distances, obstacles (walls, doors), Wi-Fi channel, firmware version (`git rev-parse --short HEAD`),
   board types, power supply, number of people nearby, other Wi-Fi activity.
2. Start one `tools/logger.py` per board on the same laptop (so the `.ts.log` files share one clock).
3. Reset the boards, wait for the first `STAT` lines, then run the experiment.
4. Name files `<site>_<exp>_<condition>_run<k>_<board>.log`, e.g. `lab_E2_1relay_run03_field.log`.
5. Repeat each condition **at least 30 times** (50 is better); randomise the order of conditions; keep a lab notebook.

### Recorded session (E1 pilots — 22 Dec 2026)
- Date / time: 2026-12-22, ~20:35–22:00 +03
- Location: Jadriyah, Baghdad (indoors, line of sight)
- Distances: ~2 m / 2 m (field-relay / relay-center; differs from 1 m + 1 m protocol reference)
- Firmware version: `1626e40` on branch `e1-pilot-logs` (root commit `45e60a9` + `ECHO_Field.ino` `GPIO15` ACK remap; checklist PDF at `66923ee`)
- Boards & ports: Center ESP32-Dev (ID 1, `EC:E3:34:1B:28:18`, `COM5` noted on checklist), Relay ESP32-CAM (ID 2, `FC:E8:C0:A1:F3:04`, 470 µF cap), Field ESP32-S3 (`80:B5:4E:C5:DD:10`, `COM8` logged)
- Power & RF notes: 5 V supply, Wi-Fi channel 1 (no routers); `macBlocked,0`, `lineBlocked,0`, `queueDrop,0` on logged `STAT` lines
- Scope caveat: Field (`COM8`) logs only; post-fix captures are short pilots (2–4 alerts each, 10 alerts total), not full 30-trial runs

## 2. Metrics
| Metric | Definition | Source |
|---|---|---|
| Delivery ratio | alerts that received a receipt within 30 s / alerts pressed | field log: `ALERT`, `DELIVERED` |
| First-attempt success | `DELIVERED` with `tries = 1` / alerts pressed | field log |
| Delivery delay | button press -> receipt (ms), median and 95th percentile | field log `DELIVERED,...,delay_ms` |
| Alert-to-screen latency | field press -> center `ALERTRX` | `.ts.log` of field and center |
| ACK latency | center `ACKTX` -> field `ACKED` | `.ts.log` of center and field |
| Ping delivery / RTT / RSSI | 100 pings (type `p`), round-trip delivery, time, signal | `tools/analyze.py` |
| OFFLINE detection delay | node powered off -> center `OFFLINE` | `.ts.log` + notebook time |
| Overhead | packets transmitted per alert | difference of `tx` in consecutive `STAT` lines |

Report proportions with a Wilson 95 % interval and delays with median, 95th percentile and a bootstrap interval
(`tools/stats_helpers.py`). Show distributions (box plot or ECDF), not only means.

## 3. Experiments
Note: in firmware v2 the field board sends everything for the center **as unicast to the relay's MAC**; the relay forwards it. A true
"direct link" test is therefore not possible with this firmware (use `firmware/baseline-v1`, which broadcasts, or change the line that
selects `RELAY_MAC` in `txRaw()` to compare unicast and broadcast first hops).

| ID | Question | Conditions | Notes |
|---|---|---|---|
| E1 | Standard path, short range | field-relay 1 m, relay-center 1 m, line of sight | reference condition |
| E2 | Longer first hop | field-relay 5, 10, 20 m (relay-center 1 m) | then swap: long second hop |
| E3 | Hop limit | `START_TTL` 1, 2, 4 | TTL 1 must fail (the relay cannot forward) |
| E4 | Distance and obstacles | walls between field-relay and between relay-center; one and two walls | alerts and the 100-ping test; RSSI needs core 3.x |
| E5 | Interference | phone hotspot or router streaming nearby; `WIFI_CHANNEL` 1, 6, 11 | record channel occupancy with a Wi-Fi scanner app |
| E6 | Reliability mechanisms (ablation) | baseline-v1; v2; v2 without the 3-copy burst; v2 without keep-alive; v2 with a broadcast first hop instead of unicast | same place, same conditions, interleaved runs |
| E7 | Reboot safety | power-cycle the field board 20 times (then the center, then the relay), press RED 1 s after each reboot | v1 vs v2; the duplicate-filter failure |
| E8 | Failures and recovery | switch off the relay; the field board; the center; return each | field "searching", relay LINK LED, center OFFLINE, field "no network"; recovery times |
| E9 | Load | shorter `TELEMETRY_MS`; more field boards if available | alert success and delay vs load |
| E10 | Operator path | ACK pressed 0.3 s after each alert | ACK latency and ACK repair after loss |

## 4. Measurement tables

### 4.1 Experiment results log (E1–E10)
Fill in measured values only (include Wilson 95% CI for proportions and median / p95 / bootstrap CI for delays; export aggregated rows to `results/*.csv`).

| Exp | Condition / Parameter | N (alerts / pings) | Delivery Ratio (Wilson 95% CI) | 1st-Attempt Success (Wilson 95% CI) | Delivery Delay Median / p95 (ms, Bootstrap CI) | Alert-to-Screen / ACK Latency (ms) | TX Overhead / Notes |
|---|---|---|---|---|---|---|---|
| E1 | ~2 m + 2 m LOS (`lab_E1_run03_field.log`, latest clean pilot) | 4 / — | 100.0% (4/4; CI: —) | 100.0% (CI: —) | 9.0 / 9.0 (mean 8.8, max 10.0; CI: —) | ACK med 17924.0 (mean 17918.5, max 46988.0) | Partial pilot; see pilot notes below |
| E2 | First hop 5 / 10 / 20 m; second hop 5 / 10 / 20 m | — | — | — | — | — | Not measured |
| E3 | `START_TTL` = 1, 2, 4 | — | — | — | — | — | Not measured |
| E4 | 0, 1, 2 walls (field-relay / relay-center) | — | — | — | — | — | Not measured |
| E5 | Wi-Fi Ch 1, 6, 11 under active traffic | — | — | — | — | — | Not measured |
| E6 | Ablation (v1, v2, no-burst, no-keepalive, bcast-1st-hop) | — | — | — | — | — | Not measured |
| E7 | 20 reboots per node (field, center, relay), RED at +1 s | — | — | — | — | — | Not measured |
| E8 | Outage & recovery (relay, field, center) | — | — | — | — | — | Not measured |
| E9 | Load (`TELEMETRY_MS` / active field nodes) | — | — | — | — | — | Not measured |
| E10 | Operator ACK at +0.3 s (with/without packet loss) | — | — | — | — | — | Not measured |

Pilot runs in `data/` (not merged into headline E1):
- `aborted_run01_field.log` (44,382 B, pre-`GPIO15` fix): 10 pressed, 9/90.0% delivered, 77.8% 1st attempt, mean tries 4.33, delay 6120.2 / 8.0 / 20136.0 / 34891.0 ms (mean/med/p95/max), ACK mean 8762.3 / med 3051.0 ms
- `lab_E1_run01_field.log` (pilot, 2,174 B): 4 pressed, 3/75.0% delivered, 100.0% 1st attempt, delay 9.0 / 9.0 / 9.0 / 10.0 ms, ACK med 17379.0 ms
- `lab_E1_run01_field.log` (clean, 1,840 B): 4 pressed, 4/100.0% delivered, 100.0% 1st attempt, delay 14.2 / 14.0 / 14.0 / 28.0 ms, ACK med 2866.0 ms
- `lab_E1_run02_field.log` (1,424 B): 2 pressed, 2/100.0% delivered, 0.0% 1st attempt, mean tries 8.00, 1 alert needed 6+ attempts, delay 10447.5 / 20124.0 / 771.0* / 20124.0 ms (`57083` entered `SEARCHING`, 13 tries; *`p95` skewed at `n = 2`)
- `lab_E1_run03_field.log` (6,075 B): 4 pressed, 4/100.0% delivered, 100.0% 1st attempt, 0 needed 6+ attempts, delay 8.8 / 9.0 / 9.0 / 10.0 ms, ACK mean 17918.5 / med 17924.0 / max 46988.0 ms

### 4.2 Range, ping RTT, and RSSI table (5 m, 10 m, 20 m)

| Distance (m) | Path / Obstacles | Wi-Fi Channel & Occupancy | Ping Delivery % (100 pings) | RTT Median / p95 (ms) | Mean / Median RSSI (dBm, Core 3.x) | Alert Delivery % (Wilson 95% CI) |
|---|---|---|---|---|---|---|
| 5 m | Not measured | — | — | — | — | — |
| 10 m | Not measured | — | — | — | — | — |
| 20 m | Not measured | — | — | — | — | — |

### 4.3 Power consumption table (5 V supply)

| Node | Board & ID | Supply Voltage & Cap | Idle / Standby Current (mA) | Active TX / Alarm Current (mA) | Measurement Method & Notes |
|---|---|---|---|---|---|
| Center | ESP32-Dev (ID 1) | 5 V | Not measured | Not measured | OLED + buzzer + LEDs (no inline meter logged) |
| Relay | ESP32-CAM (ID 2) | 5 V + 470 µF cap | Not measured | Not measured | `T_HELLO` / forwarding bursts (no inline meter logged) |
| Field | ESP32-S3-CAM (ID 3) | 5 V | Not measured | Not measured | DHT11 + `T_ALERT` retries + LEDs (no inline meter logged) |

### 4.4 Failure, reboot, and recovery timing table (E7 & E8)

| Scenario | Trigger / Fault Injected | Expected State / Indicator | Measured Time to Detect / Flag (s) | Measured Recovery Time After Restore (s) | Notes / Failures Observed |
|---|---|---|---|---|---|
| E7 Reboot | Power cycle Field / Center / Relay (20x) | Unique alert ID, no stale drop | — | — | Not run as 20x E7 test; pre-fix `GPIO2` false triggers resolved by `GPIO15` remap |
| E8 Relay off | Power off Relay (ID 2), then restore | Field "searching", Relay LINK LED, Center `OFFLINE` | — | — | Not timed; `SEARCHING` / retry observed once on `lab_E1_run02_field.log` (`57083`) |
| E8 Field off | Power off Field (ID 3), then restore | Center `OFFLINE` (~26 s window) | — | — | Not measured |
| E8 Center off | Power off Center (ID 1), then restore | Field "no network" (10 s link timeout) | — | — | Not measured |

## 5. Analysis commands
```bash
python tools/analyze.py data/lab_E1_run03_field.log     # latest clean E1 pilot (also run01, run02)
python tools/stats_helpers.py                           # demo of the confidence-interval helpers
