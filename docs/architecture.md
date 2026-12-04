# ECHO-Net architecture (firmware v2)

## Roles
| Role | Board | Job |
|---|---|---|
| Field (node 3...16) | ESP32-S3 CAM | three alert buttons, DHT11, status LEDs; repeats an alert until the center confirms |
| Relay (node 2) | ESP32-CAM | forwards packets, sends a HELLO every 10 s, shows link status on two LEDs |
| Center (node 1) | ESP32 Dev | latched alarm, OLED console, receipts and acknowledgements, beacon, offline detection |

## Packet (34 bytes, ESP-NOW payload)
| Field | Bytes | Meaning |
|---|---|---|
| type | 1 | 1 TELEM, 2 ALERT, 3 RCPT, 4 ACK, 5 PING, 6 PONG, 7 BEACON, 8 HELLO |
| src, dst, relay | 3 | original sender, destination (0 = everyone), board that transmitted this copy |
| ttl, hops | 2 | remaining hop limit (starts at 4), relays used so far |
| id | 2 | per-source packet number (duplicate suppression); starts at a random value at boot |
| ref | 2 | alert number (ALERT / RCPT / ACK) or ping id (PONG) |
| tempX10, hum | 3 | temperature x 10 (-999 = invalid) and humidity (255 = invalid) |
| code | 1 | 1 MED (RED), 2 SUP (YELLOW), 3 SAFE (GREEN), 4 CANCEL (GREEN held) |
| text | 20 | site label (no personal names) |

## How an alert travels
1. RED or YELLOW pressed -> ALERT sent at once as **three copies** (0, 4-6 and 11-14 ms), addressed to the relay's MAC (unicast first hop).
2. The relay forwards it immediately (and once more 5-8 ms later); packets of other types wait 4-20 ms (random) to avoid collisions.
3. The center creates the alert, flashes the screen, starts the latched alarm and returns an automatic **receipt** (three copies, broadcast).
4. Until a receipt arrives the field node retries after 300, 450, 650, 900, 1300, 1800, 2400 ms (then every 2.4 s), forever; after 6 tries it shows "searching".
5. After the receipt the field node sends a keep-alive every 2.5 s. This lets the center rebuild the alert after a center reboot and repair a lost ACK.
   If no receipt arrives for 9 s the field node returns to fast retries.
6. The operator presses ACK -> ACK sent (three copies); the field LED turns solid for 15 s. CLEAR closes the alert; the center remembers the closed
   alert number so late keep-alives do not re-create it.

## Reliability and safety mechanisms
- Urgent packets (ALERT, RCPT, ACK): 3 copies, immediate forwarding, duplicates dropped by (source, id).
- Duplicate cache of 64 entries with a **2 s time window**: repeated copies are dropped, but a rebooted board is not blocked by its previous life.
- Priority rule at the field node: YELLOW never replaces a pending RED; GREEN held for 1.5 s cancels an alert.
- Center beacon every 3 s (the field node shows "network alive" or "no network"); relay HELLO every 10 s; OFFLINE flag after 26 s (field) or 32 s (relay).
- Serial logging never blocks (`LOGF` skips a line when the buffer is nearly full); the OLED runs in its own task on core 0.

## Known limitations
No encryption or authentication (MAC allow-list is only a filter); flooding does not scale to large networks; 2.4 GHz interference and walls limit
range; one center; indoor bench tests only until field trials are done; prototype, not a certified emergency system.
