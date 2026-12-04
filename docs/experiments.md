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
| E1 | 1 m + 1 m LOS (baseline) | | | | | | |
| E2 | First hop 5 / 10 / 20 m; second hop 5 / 10 / 20 m | | | | | | |
| E3 | `START_TTL` = 1, 2, 4 | | | | | | |
| E4 | 0, 1, 2 walls (field-relay / relay-center) | | | | | | |
| E5 | Wi-Fi Ch 1, 6, 11 under active traffic | | | | | | |
| E6 | Ablation (v1, v2, no-burst, no-keepalive, bcast-1st-hop) | | | | | | |
| E7 | 20 reboots per node (field, center, relay), RED at +1 s | | | | | | |
| E8 | Outage & recovery (relay, field, center) | | | | | | |
| E9 | Load (`TELEMETRY_MS` / active field nodes) | | | | | | |
| E10 | Operator ACK at +0.3 s (with/without packet loss) | | | | | | |

### 4.2 Range, ping RTT, and RSSI table (5 m, 10 m, 20 m)

| Distance (m) | Path / Obstacles | Wi-Fi Channel & Occupancy | Ping Delivery % (100 pings) | RTT Median / p95 (ms) | Mean / Median RSSI (dBm, Core 3.x) | Alert Delivery % (Wilson 95% CI) |
|---|---|---|---|---|---|---|
| 5 m | | | | | | |
| 10 m | | | | | | |
| 20 m | | | | | | |

### 4.3 Power consumption table (5 V supply)

| Node | Board & ID | Supply Voltage & Cap | Idle / Standby Current (mA) | Active TX / Alarm Current (mA) | Measurement Method & Notes |
|---|---|---|---|---|---|
| Center | ESP32-Dev (ID 1) | 5 V | | | OLED + buzzer + LEDs |
| Relay | ESP32-CAM (ID 2) | 5 V + 470 µF cap | | | `T_HELLO` / forwarding bursts |
| Field | ESP32-S3-CAM (ID 3) | 5 V | | | DHT11 + `T_ALERT` retries + LEDs |

### 4.4 Failure, reboot, and recovery timing table (E7 & E8)

| Scenario | Trigger / Fault Injected | Expected State / Indicator | Measured Time to Detect / Flag (s) | Measured Recovery Time After Restore (s) | Notes / Failures Observed |
|---|---|---|---|---|---|
| E7 Reboot | Power cycle Field / Center / Relay (20x) | Unique alert ID, no stale drop | | | Compare v1 vs v2 |
| E8 Relay off | Power off Relay (ID 2), then restore | Field "searching", Relay LINK LED, Center `OFFLINE` | | | |
| E8 Field off | Power off Field (ID 3), then restore | Center `OFFLINE` (~26 s window) | | | |
| E8 Center off | Power off Center (ID 1), then restore | Field "no network" (10 s link timeout) | | | |

## 5. Analysis commands
```bash
python tools/analyze.py data/lab_E2_1relay_run03_field.log     # ping and alert statistics of one run
python tools/stats_helpers.py                                  # demo of the confidence-interval helpers
