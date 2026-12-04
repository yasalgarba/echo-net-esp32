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

## 4. Analysis commands
```bash
python tools/analyze.py data/lab_E2_1relay_run03_field.log     # ping and alert statistics of one run
python tools/stats_helpers.py                                  # demo of the confidence-interval helpers
```
Collect all runs of one condition into a table (a spreadsheet or pandas), then compute the metrics above and make the figures
with matplotlib. Commit the table (`results/*.csv`) and the plotting script so every figure can be regenerated.

## 5. Quality checklist
- [ ] Every run has notes (conditions, firmware commit) and a raw log in `data/`.
- [ ] At least 30 repetitions per condition; failures and outliers are kept and reported.
- [ ] Conditions interleaved or randomised, not run in one block per condition.
- [ ] Wi-Fi activity around the test site recorded.
- [ ] Figures regenerate from `data/` with one script.
- [ ] Simulation results (if any) are clearly labelled as simulation.
