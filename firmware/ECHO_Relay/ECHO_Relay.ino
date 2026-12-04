/*
  ECHO-Net v2  -  RELAY node   (between the field and the center: school roof, tall pole, hilltop)
  Board: ESP32-CAM (AI Thinker)  MAC FC:E8:C0:A1:F3:04        Node ID: 2

  What it does: forwards packets (hop-bounded flooding, duplicate suppression). Alerts, receipts and
  acknowledgements are forwarded at once and sent twice; other packets get a short random delay.
  Every 10 s it sends a HELLO so the center can show that the relay is alive (and flag it if it dies).
  No sensors and no buttons. The small red LED on the ESP32-CAM board (GPIO33) is the status light.
      short blink every 2 s = alive and listening      flickers = receiving / forwarding a packet
  Two optional external LEDs (each GPIO -> 220R -> LED -> GND):
      GPIO13  ALIVE LED ... short blink once a second = the relay is powered and running
      GPIO14  LINK LED  ... SOLID = the relay hears BOTH the field board and the center board (all connected)
                            slow blink = it hears only ONE of them (field or center)      off = it hears neither
  Arduino IDE: Tools > Board > "AI Thinker ESP32-CAM" (PSRAM can stay enabled: the relay uses no other pins).
  Power it from a solid 5 V / 1 A supply (+ 470 uF across 5V/GND): Wi-Fi bursts brown out weak USB ports.
  The ESP32-CAM has no USB port: use the ESP32-CAM-MB adapter or a USB-serial adapter, and connect GPIO0 to GND
  only while uploading (then remove it and press reset).
  No extra libraries needed. ESP32 Arduino core 2.x or 3.x. Serial Monitor: 115200 baud.
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// ================= THIS BOARD =================
#define NODE_ID          2          // unique number 2..16 (not 1: that is the center)
#define HELLO_MS         10000
#define PIN_STATUS_LED   33         // small red LED on the ESP32-CAM, lit when the pin is LOW
#define PIN_LED_ALIVE    13         // external LED (via 220R to GND): blinks = relay is on
#define PIN_LED_LINK     14         // external LED (via 220R to GND): solid = field AND center are both connected
#define CENTER_TIMEOUT_MS 10000     // center sends a beacon every 3 s: nothing for this long = center not connected
#define FIELD_TIMEOUT_MS  25000     // field sends telemetry every ~8-9 s: nothing for this long = field not connected

// ================= NETWORK SETTINGS (identical in all 3 sketches) =================
#define CENTER_ID        1          // the center is always node 1
#define MAX_NODES        16
#define WIFI_CHANNEL     1
#define START_TTL        4          // hop limit of a new packet
#define FWD_DELAY_MIN    4          // normal packets: random wait before forwarding (ms). Urgent packets
#define FWD_DELAY_MAX    20         // (alert / receipt / ack) are forwarded at once and sent twice.
#define EMULATE_LINE     0          // 0 = NORMAL: every board hears every board (use this first!)
                                    // 1 = bench test of the relay: ids 1-2-3 behave like a line, so the center and the
                                    //     field node IGNORE each other and everything must pass through the relay
                                    //     (node 2). The relay must be powered and running. Same value on all 3 boards!
#define LOG_PACKETS      0          // 1 = print every RX/FWD line (printing takes time, keep 0 in real use)
#define DUP_WINDOW_MS    2000       // a packet number is only treated as a duplicate for this long

// Printing must never stall the buttons or the radio: a USB-serial port with nobody reading it can block for
// 100 ms per line. LOGF skips the line instead of waiting when the serial buffer is nearly full.
#define LOGF(...) do { int _a = Serial.availableForWrite(); if (_a < 0 || _a >= 100) Serial.printf(__VA_ARGS__); } while (0)

// ================= ONLY ACCEPT PACKETS FROM YOUR OWN BOARDS =================
// ECHO-Net works without MAC addresses (broadcast). With USE_MAC_ALLOWLIST 1 this board ignores ESP-NOW packets
// from any other device. This is a filter, not security: MAC addresses can be spoofed.
// New room? Add its MAC to the table in ALL three sketches (or set USE_MAC_ALLOWLIST to 0).
#define USE_MAC_ALLOWLIST 1
const uint8_t ALLOWED_MACS[][6] = {
  {0xec, 0xe3, 0x34, 0x1b, 0x28, 0x18},   // center  EC:E3:34:1B:28:18  (ESP32 Dev)
  {0xfc, 0xe8, 0xc0, 0xa1, 0xf3, 0x04},   // relay   FC:E8:C0:A1:F3:04  (ESP32-CAM AI Thinker)
  {0x80, 0xb5, 0x4e, 0xc5, 0xdd, 0x10},   // field   80:B5:4E:C5:DD:10  (ESP32-S3 WROOM)
};

// ================= PACKET (identical in all 3 sketches) =================
enum PacketType : uint8_t {
  T_TELEM = 1,    // field -> center: temperature, humidity (also proves the room is alive)
  T_ALERT = 2,    // field -> center: RED / YELLOW alert, GREEN check-in, or CANCEL
  T_RCPT  = 3,    // center -> field: automatic delivery receipt
  T_ACK   = 4,    // center -> field: the operator acknowledged
  T_PING  = 5,    // measurement
  T_PONG  = 6,
  T_BEACON = 7,   // center -> everyone: "the network is alive"
  T_HELLO  = 8    // relay -> center: "relay is alive"
};
#define CODE_MED    1      // medical emergency        (RED button)
#define CODE_SUP    2      // need supplies / help     (YELLOW button)
#define CODE_SAFE   3      // I am safe                (GREEN, short press)
#define CODE_CANCEL 4      // cancel my alert          (GREEN, long press)

struct __attribute__((packed)) Packet {
  uint8_t  type;     // PacketType
  uint8_t  src;      // original sender
  uint8_t  dst;      // 0 = everyone, otherwise a node id
  uint8_t  relay;    // node that transmitted this copy (last hop)
  uint8_t  ttl;      // remaining hops
  uint8_t  hops;     // relays used so far
  uint16_t id;       // per-source packet number (used for duplicate suppression)
  uint16_t ref;      // alert number (ALERT / RCPT / ACK) or ping id (PONG)
  int16_t  tempX10;  // temperature x10, -999 = invalid
  uint8_t  hum;      // humidity %, 255 = invalid
  uint8_t  code;     // alert code 1..4
  char     text[20];
};

struct RxItem { Packet p; int8_t rssi; };

// ================= RADIO LAYER (identical in all 3 sketches) =================
const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
QueueHandle_t rxQueue;

struct SeenKey { uint8_t src; uint16_t id; uint32_t t; };
SeenKey seen[64];
uint8_t seenIdx = 0;

uint16_t seqNo = 0;
uint32_t rxCount = 0, txCount = 0, fwdCount = 0, rxDropped = 0, lineBlocked = 0;
volatile uint32_t macBlocked = 0;
volatile uint8_t lastBlockedMac[6];

// Each board implements these three hooks
void noteHeard(const Packet &p, int8_t rssi);    // called for every new valid packet
void consume(const Packet &p, int8_t rssi);      // called for packets addressed to this board (or to everyone)
void statusBlink();                              // called when a packet is transmitted

bool macAllowed(const uint8_t *mac) {
#if USE_MAC_ALLOWLIST
  if (!mac) return false;
  for (size_t i = 0; i < sizeof(ALLOWED_MACS) / 6; i++)
    if (memcmp(mac, ALLOWED_MACS[i], 6) == 0) return true;
  return false;
#else
  (void)mac;
  return true;
#endif
}

// Duplicates (repeated copies, forwarded copies) arrive within milliseconds, so an entry only counts for
// DUP_WINDOW_MS. Without the time limit, a board that rebooted (packet numbers restart) would have its first
// packets thrown away as "duplicates" of its previous life, for minutes.
bool alreadySeen(uint8_t src, uint16_t id) {
  uint32_t now = millis();
  for (uint8_t i = 0; i < 64; i++)
    if (seen[i].t != 0 && seen[i].src == src && seen[i].id == id && (uint32_t)(now - seen[i].t) < DUP_WINDOW_MS) return true;
  return false;
}

void markSeen(uint8_t src, uint16_t id) {
  seen[seenIdx].src = src;
  seen[seenIdx].id = id;
  seen[seenIdx].t = millis() | 1;
  seenIdx = (seenIdx + 1) % 64;
}

bool heardFromNeighbor(uint8_t relay) {
#if EMULATE_LINE
  return abs((int)relay - (int)NODE_ID) == 1;
#else
  (void)relay;
  return true;
#endif
}

Packet makePacket(uint8_t type, uint8_t dst) {
  Packet p;
  memset(&p, 0, sizeof(p));
  p.type = type; p.src = NODE_ID; p.dst = dst;
  p.ttl = START_TTL; p.hops = 0; p.id = ++seqNo;
  return p;
}

bool isUrgent(uint8_t t) { return t == T_ALERT || t == T_RCPT || t == T_ACK; }

// ----- transmit scheduler: sends now, or a few milliseconds later, without ever blocking -----
#define TX_SLOTS 32
struct TxItem { bool used; uint8_t tries; uint32_t due; Packet p; };
TxItem txq[TX_SLOTS];

bool txRaw(Packet &p) {
  p.relay = NODE_ID;
  return esp_now_send(BCAST, (const uint8_t*)&p, sizeof(p)) == ESP_OK;
}

void txLater(const Packet &p, uint16_t delayMs) {
  for (uint8_t i = 0; i < TX_SLOTS; i++) {
    if (!txq[i].used) { txq[i].used = true; txq[i].tries = 0; txq[i].due = millis() + delayMs; txq[i].p = p; return; }
  }
}

void txNow(Packet &p) {                         // one transmission, retried by the scheduler if the radio is busy
  statusBlink();
  txCount++;
  Packet c = p;
  if (!txRaw(c)) txLater(p, 2);
}

void txUrgent(Packet &p) {                      // alert / receipt / ack: three copies a few ms apart
  txNow(p);                                     // (receivers drop the duplicates, so a lost copy costs nothing)
  txLater(p, 4 + random(0, 3));
  txLater(p, 11 + random(0, 4));
}

void txPump() {                                 // call this very often from loop()
  uint32_t now = millis();
  for (uint8_t i = 0; i < TX_SLOTS; i++) {
    if (!txq[i].used || (int32_t)(now - txq[i].due) < 0) continue;
    Packet c = txq[i].p;
    if (txRaw(c)) txq[i].used = false;
    else if (++txq[i].tries >= 6) txq[i].used = false;
    else txq[i].due = now + 3;
  }
}

void forwardPacket(const Packet &p) {           // hop-bounded flooding
  Packet f = p;
  f.ttl--;
  f.hops++;
  if (isUrgent(f.type)) { txLater(f, random(0, 3)); txLater(f, 5 + random(0, 4)); }   // at once, plus one repeat
  else txLater(f, random(FWD_DELAY_MIN, FWD_DELAY_MAX));
  fwdCount++;
#if LOG_PACKETS
  LOGF("FWD,%lu,%u,%u,%u\n", millis(), f.type, f.src, f.id);
#endif
}

// ----- receive callback (runs in the Wi-Fi task: keep it tiny) -----
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  int8_t rssi = (info && info->rx_ctrl) ? info->rx_ctrl->rssi : 0;
  const uint8_t *mac = info ? info->src_addr : NULL;
#else
void onReceive(const uint8_t *mac, const uint8_t *data, int len) {
  int8_t rssi = 0;   // RSSI is not exposed by the 2.x callback
#endif
  if (!macAllowed(mac)) { macBlocked++; if (mac) memcpy((void *)lastBlockedMac, mac, 6); return; }
  if (len != (int)sizeof(Packet)) return;
  RxItem it;
  memcpy(&it.p, data, sizeof(Packet));
  it.rssi = rssi;
  if (xQueueSend(rxQueue, &it, 0) != pdTRUE) rxDropped++;
}

void handleRx(const RxItem &it) {
  Packet p = it.p;
  if (p.src < 1 || p.src > MAX_NODES) return;   // not one of our nodes
  if (p.src == NODE_ID) return;                 // my own packet came back
  if (!heardFromNeighbor(p.relay)) { lineBlocked++; return; }   // emulated "out of range" (EMULATE_LINE 1)
  if (alreadySeen(p.src, p.id)) return;         // duplicate (flooding / repeated copies)
  markSeen(p.src, p.id);

  rxCount++;
  noteHeard(p, it.rssi);
#if LOG_PACKETS
  LOGF("RX,%lu,%u,%u,%u,%u,%u,%d\n", millis(), p.type, p.src, p.relay, p.id, p.hops, it.rssi);
#endif
  if (p.dst == 0 || p.dst == NODE_ID) consume(p, it.rssi);
  if (p.dst != NODE_ID && p.ttl > 1) forwardPacket(p);
}

void radioBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);                // no modem sleep: lowest receive latency
  esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) { ok = (esp_now_init() == ESP_OK); if (!ok) delay(100); }
  if (!ok) { Serial.println("ESP-NOW init failed - restarting"); delay(500); ESP.restart(); }
  esp_now_register_recv_cb(onReceive);

  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) { Serial.println("ESP-NOW add peer failed - restarting"); delay(500); ESP.restart(); }

  rxQueue = xQueueCreate(32, sizeof(RxItem));
  randomSeed(esp_random());
  seqNo = (uint16_t)random(1, 60000);          // a rebooted board must not restart at 1
}

// Diagnostics: one line every 5 s, plus a warning whenever packets from an unknown MAC are being ignored.
void statTick() {
  static uint32_t lastStat = 0, lastBlockedSeen = 0;
  uint32_t now = millis();
  if (now - lastStat < 5000) return;
  lastStat = now;
  LOGF("STAT,%lu,rx,%lu,tx,%lu,fwd,%lu,macBlocked,%lu,lineBlocked,%lu,queueDrop,%lu\n", (unsigned long)now,
                (unsigned long)rxCount, (unsigned long)txCount, (unsigned long)fwdCount, (unsigned long)macBlocked,
                (unsigned long)lineBlocked, (unsigned long)rxDropped);
  if (macBlocked != lastBlockedSeen) {
    lastBlockedSeen = macBlocked;
    LOGF("BLOCKED,ignoring packets from MAC %02X:%02X:%02X:%02X:%02X:%02X (not in ALLOWED_MACS)\n",
                  lastBlockedMac[0], lastBlockedMac[1], lastBlockedMac[2], lastBlockedMac[3], lastBlockedMac[4], lastBlockedMac[5]);
  }
  if (rxCount == 0 && now > 8000) {
    Serial.println("HINT,nothing received yet: check power on the other boards, same WIFI_CHANNEL, distance 1-3 m,");
    Serial.println("HINT,EMULATE_LINE (must match on all boards), and ALLOWED_MACS (set USE_MAC_ALLOWLIST 0 to test)");
  }
}

// ================= HOOKS (the relay only forwards) =================
uint32_t lastCenterHeard = 0, lastFieldHeard = 0;
void noteHeard(const Packet &p, int8_t rssi) {            // p.relay = the board that transmitted this copy to us
  (void)rssi;
  if (p.relay == CENTER_ID) lastCenterHeard = millis() | 1;                 // heard the center itself
  else if (p.relay != NODE_ID) lastFieldHeard = millis() | 1;               // heard a field board itself
}
void consume(const Packet &p, int8_t rssi) { (void)p; (void)rssi; }
void statusBlink() {}

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, HIGH);                     // off
  pinMode(PIN_LED_ALIVE, OUTPUT); digitalWrite(PIN_LED_ALIVE, LOW);
  pinMode(PIN_LED_LINK, OUTPUT);  digitalWrite(PIN_LED_LINK, LOW);
  radioBegin();
  LOGF("# ECHO-Net v2 RELAY  node %d  chip %s  MAC %s  EMULATE_LINE:%d  ALLOWLIST:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), EMULATE_LINE, USE_MAC_ALLOWLIST);
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  txPump();

  static uint32_t lastHello = 0, actUntil = 0, lastRx = 0, lastFwd = 0;
  uint32_t now = millis();
  if (now - lastHello >= HELLO_MS) { Packet h = makePacket(T_HELLO, CENTER_ID); txNow(h); lastHello = now; }
  if (rxCount != lastRx || fwdCount != lastFwd) { lastRx = rxCount; lastFwd = fwdCount; actUntil = now + 40; }
  bool alive = (now % 2000) < 40;                          // heartbeat blink
  digitalWrite(PIN_STATUS_LED, (alive || now < actUntil) ? LOW : HIGH);
  statTick();                                             // a status line every 5 s so you can see it is alive

  bool centerOk = (lastCenterHeard != 0 && now - lastCenterHeard < CENTER_TIMEOUT_MS);
  bool fieldOk  = (lastFieldHeard  != 0 && now - lastFieldHeard  < FIELD_TIMEOUT_MS);
  digitalWrite(PIN_LED_ALIVE, (now % 1000) < 100 ? HIGH : LOW);                   // alive: short blink every second
  if (centerOk && fieldOk) digitalWrite(PIN_LED_LINK, HIGH);                      // both connected: solid
  else if (centerOk || fieldOk) digitalWrite(PIN_LED_LINK, (now % 1000) < 500 ? HIGH : LOW);   // only one: slow blink
  else digitalWrite(PIN_LED_LINK, LOW);                                           // neither
  static uint32_t lastLinkLog = 0;
  if (now - lastLinkLog >= 5000) { lastLinkLog = now; LOGF("LINK,%lu,field,%d,center,%d\n", (unsigned long)now, fieldOk, centerOk); }
  txPump();
  delay(1);
}