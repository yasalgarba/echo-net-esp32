/*
  ECHO-Net v2  -  CENTER node   (disaster help center / relief post)
  Board: ESP32 Dev Module        MAC EC:E3:34:1B:28:18        Node ID: 1

  What it does
    - Receives alerts and temperatures. Every alert gets an automatic receipt at once (3 copies, few ms apart).
    - Latched alarm: lights and buzzer keep going until the operator acknowledges (ACK).
    - OLED: idle = animated radar + a scrolling message about why the network exists;
      alert = icon + the NAME OF THE SITE that is calling (each field node names itself, e.g. VILLAGE),
      what it needs (RESCUE NOW / NEEDS SUPPLIES), how long it has waited and how many relay hops it took;
      a strip of all sites; button hints at the bottom (every zone has its own area: no overlapping text).
    - The screen runs in its own task on core 0, so drawing can never delay the radio.
  LEDs: idle = green heartbeat | MED pending = red strobe | SUP pending = yellow pulse | acknowledged = slow glow
  Wiring:  OLED SDA=GPIO21 SCL=GPIO22 | buzzer=GPIO25 | LEDs red=26 yellow=33 green=32 (each via 220R)
           buttons to GND: ACK=GPIO13  CLEAR=GPIO14  MUTE=GPIO18
  Libraries (Library Manager): Adafruit SSD1306, Adafruit GFX Library.  ESP32 Arduino core 2.x or 3.x.
  Serial Monitor: 115200 baud. Type  p  to start/stop a 100-ping test towards the field node (ID 3).
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Wire.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ================= THIS BOARD =================
#define NODE_ID           1          // center = 1 (do not change)
#define BEACON_MS         3000       // "network alive" beacon, so field nodes can show their link status
#define OFFLINE_FIELD_MS  26000      // flag a field node OFFLINE if silent this long (it reports every ~8 s)
#define OFFLINE_RELAY_MS  32000      // relays report every 10 s
#define MUTE_MS           30000
#define PING_TARGET       3          // field node id used by the ping test
#define PING_INTERVAL_MS  2000
#define PING_COUNT        100
#define BUZZ_ACTIVE_HIGH  1          // set to 0 if your buzzer module sounds when the pin is LOW
#define UI_ON_SEPARATE_CORE 1        // 1 = screen task on core 0 (recommended)

// ---- what the screen says (edit freely) ----
#define EVENT_NAME   "FLOOD"                 // shown on the idle screen, max 7 chars: FLOOD, QUAKE, STORM, BLACKOUT
#define NEED_RED     "RESCUE NOW"            // meaning of the RED button, max 14 characters
#define NEED_YEL     "NEEDS SUPPLIES"        // meaning of the YELLOW button, max 14 characters
#define MARQUEE_TEXT "Disasters and blackouts take down cell towers and the internet in the first critical hours. " \
                     "ECHO-Net keeps people connected off-grid, hop by hop.      "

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

// ================= PINS (ESP32 Dev Module) =================
#define PIN_SDA     21   // OLED
#define PIN_SCL     22
#define PIN_BTN1    13   // ACK
#define PIN_BTN2    14   // CLEAR
#define PIN_BTN3    18   // MUTE
#define PIN_BUZZ    25   // active buzzer
#define PIN_LED_RED 26
#define PIN_LED_YEL 33
#define PIN_LED_GRN 32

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

// ================= SMOOTH PWM LEDs =================
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  #define PWM_ATTACH(pin, ch)       ledcAttach(pin, 5000, 8)
  #define PWM_WRITE(pin, ch, duty)  ledcWrite(pin, duty)
#else
  #define PWM_ATTACH(pin, ch)       do { ledcSetup(ch, 5000, 8); ledcAttachPin(pin, ch); } while (0)
  #define PWM_WRITE(pin, ch, duty)  ledcWrite(ch, duty)
#endif

const uint8_t LED_PINS[3] = {PIN_LED_RED, PIN_LED_YEL, PIN_LED_GRN};   // index 0 = red, 1 = yellow, 2 = green
uint8_t ledMax[3] = {255, 255, 255};                                    // per-LED brightness limit

void ledInit() {
  for (uint8_t i = 0; i < 3; i++) { PWM_ATTACH(LED_PINS[i], i); PWM_WRITE(LED_PINS[i], i, 0); }
}

void ledSet(uint8_t i, uint8_t v) {                                     // v = 0..255, gamma-corrected
  uint16_t g = ((uint16_t)v * v + 127) / 255;
  PWM_WRITE(LED_PINS[i], i, (uint8_t)(g * ledMax[i] / 255));
}

// Waveforms (all return 0..255)
uint8_t wBreathe(uint32_t t, uint32_t period, uint8_t lo, uint8_t hi) {      // smooth fade in / out
  float ph = (t % period) / (float)period;
  float s = 0.5f - 0.5f * cosf(ph * 6.2831853f);
  return lo + (uint8_t)((hi - lo) * s);
}
uint8_t wHeartbeat(uint32_t t, uint32_t period) {                            // "lub-dub"
  uint32_t m = t % period;
  float v = 0;
  if (m < 120) v = sinf(m / 120.0f * 3.14159f);
  else if (m >= 200 && m < 360) v = 0.8f * sinf((m - 200) / 160.0f * 3.14159f);
  return (uint8_t)(v * 255);
}
bool wStrobe(uint32_t t, uint32_t onMs, uint32_t offMs) { return (t % (onMs + offMs)) < onMs; }
uint8_t wKitt(uint8_t idx, uint32_t t, uint32_t period) {                    // scanner sweep across 3 LEDs
  float p = (t % period) / (float)period;
  float tri = (p < 0.5f) ? p * 2.0f : (1.0f - p) * 2.0f;
  float d = fabsf(tri * 2.0f - idx);
  return d >= 1.0f ? 0 : (uint8_t)((1.0f - d) * 255);
}

// ================= ROOM RECORDS =================
struct Room {
  uint8_t  code, status;       // status: 0 none, 1 pending (not acknowledged), 2 acknowledged
  uint16_t seq, clearedSeq;    // alert number, and the last alert the operator already closed
  uint32_t since;
  uint8_t  hops;
  float    temp;
  uint8_t  hum;
  uint32_t seen;               // last time anything was heard from this node (0 = never)
  uint32_t telemAt;            // last time a temperature report arrived (0 = never)
  bool     offline, isRelay;
  char     label[16];          // the site's own name, sent by the field node (e.g. "VILLAGE")
};
Room room[MAX_NODES + 1];

void setLabel(struct Room &R, const char *t) {              // keep only printable characters
  if (!t || !t[0]) return;
  int n = 0;
  for (; n < 15 && n < 20 && t[n]; n++) R.label[n] = (t[n] >= 32 && t[n] < 127) ? t[n] : '?';
  R.label[n] = 0;
}
void siteName(int r, char *out, size_t cap) {         // uppercase name for the screen; "SITE n" if none was sent
  const char *src = room[r].label;
  if (!src[0]) { snprintf(out, cap, "SITE %d", r); return; }
  size_t i = 0;
  for (; i + 1 < cap && src[i]; i++) out[i] = (src[i] >= 'a' && src[i] <= 'z') ? src[i] - 32 : src[i];
  out[i] = 0;
}

// ================= EFFECTS =================
enum { FX_NONE, FX_ACK, FX_SAFE, FX_OFFLINE, FX_CANCEL };
enum { BZ_NONE, BZ_ACK, BZ_CLEAR, BZ_SAFE, BZ_OFFLINE };
enum { TO_NONE, TO_ACKED, TO_CLEARED, TO_MUTED, TO_UNMUTED, TO_NOALERT, TO_NOCLEAR, TO_OFFLINE, TO_ONLINE, TO_SAFE, TO_CANCELLED };

uint8_t fxType = FX_NONE, bzType = BZ_NONE;
uint32_t fxStart = 0, bzStart = 0;
uint32_t newMedMs = 0, muteUntil = 0, lastOfflineCheck = 0;
volatile uint32_t lastBeaconTx = 0, flashStart = 0, flashUntil = 0, toastUntil = 0, bootStart = 0, bootUntil = 0;
volatile uint8_t toastType = TO_NONE, toastRoom = 0;

void fx(uint8_t t) { fxType = t; fxStart = millis(); }
void bz(uint8_t t) { bzType = t; bzStart = millis(); }
void toast(uint8_t type, uint8_t roomId) { toastRoom = roomId; toastType = type; toastUntil = millis() + 1600; }
void buzz(bool on) { digitalWrite(PIN_BUZZ, (on == BUZZ_ACTIVE_HIGH) ? HIGH : LOW); }
void statusBlink() {}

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

// ----- ping test (type p in the Serial Monitor): measures round-trip time and delivery -----
uint32_t pingSent[128];
bool testMode = false;
uint16_t pingsSent = 0, pongsRecv = 0;
uint32_t lastPing = 0;

void sendPing() {
  Packet p = makePacket(T_PING, PING_TARGET);
  pingSent[p.id % 128] = micros();
  txNow(p);
  LOGF("TX,%lu,%u,%u\n", millis(), p.type, p.id);
  pingsSent++;
}

void pingConsume(const Packet &p, int8_t rssi) {
  if (p.type == T_PING && p.dst == NODE_ID) {           // answer a ping addressed to this board
    Packet r = makePacket(T_PONG, p.src);
    r.ref = p.id;
    txNow(r);
  } else if (p.type == T_PONG && p.dst == NODE_ID) {
    uint32_t rtt = micros() - pingSent[p.ref % 128];
    pongsRecv++;
    LOGF("RX,%lu,%u,%u,%u,%u,%u,%d\n", millis(), p.type, p.src, p.relay, p.id, p.hops, rssi);
    LOGF("RTT,%lu,%u,%lu\n", millis(), p.ref, (unsigned long)rtt);
  }
}

void pingTick() {
  if (testMode && millis() - lastPing >= PING_INTERVAL_MS) {
    lastPing = millis();
    if (pingsSent < PING_COUNT) sendPing();
    else { testMode = false; LOGF("SUMMARY,%lu,%u,%u\n", millis(), pingsSent, pongsRecv); }
  }
}

void pingToggle() {
  if (testMode) { testMode = false; Serial.println("TEST,STOP"); }
  else { testMode = true; pingsSent = 0; pongsRecv = 0; lastPing = millis() - PING_INTERVAL_MS; Serial.println("TEST,START"); }
}

// ----- buttons: press and release events, fast debounce -----
struct Btn { uint8_t pin; bool down; bool pressedEv; bool releasedEv; uint32_t changedAt; uint32_t downSince; };
Btn b1 = {PIN_BTN1, false, false, false, 0, 0};
Btn b2 = {PIN_BTN2, false, false, false, 0, 0};
Btn b3 = {PIN_BTN3, false, false, false, 0, 0};

void btnUpdate(struct Btn &b)
 {
  b.pressedEv = b.releasedEv = false;
  bool now = (digitalRead(b.pin) == LOW);
  if (now != b.down && millis() - b.changedAt >= 15) {   // 15 ms debounce, reacts on the very first edge
    b.changedAt = millis();
    b.down = now;
    if (now) { b.pressedEv = true; b.downSince = millis(); }
    else b.releasedEv = true;
  }
}

// ================= ALERT LIST =================
struct Flags { bool pendMed, pendSup, anyMed, anySup; int pend, acked, online; };

struct Flags scanRooms() {
  Flags f = {false, false, false, false, 0, 0, 0};
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].seen != 0 && !room[r].offline && r != CENTER_ID) f.online++;
    if (room[r].status == 0) continue;
    if (room[r].status == 1) f.pend++; else f.acked++;
    if (room[r].code == CODE_MED) { f.anyMed = true; if (room[r].status == 1) f.pendMed = true; }
    if (room[r].code == CODE_SUP) { f.anySup = true; if (room[r].status == 1) f.pendSup = true; }
  }
  return f;
}

int pickPending() {                       // most urgent first, then the one waiting longest
  int best = 0;
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].status != 1) continue;
    if (best == 0 || room[r].code < room[best].code ||
        (room[r].code == room[best].code && room[r].since < room[best].since)) best = r;
  }
  return best;
}

int pickOldestAcked() {
  int best = 0;
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].status != 2) continue;
    if (best == 0 || room[r].since < room[best].since) best = r;
  }
  return best;
}

void sendToRoom(uint8_t type, uint8_t roomId, uint16_t ref) {
  Packet p = makePacket(type, roomId);
  p.ref = ref;
  txUrgent(p);
}

void handleAlert(const Packet &p) {
  Room &R = room[p.src];
  uint32_t now = millis();
  uint8_t c = p.code;
  setLabel(R, p.text);

  if (c == CODE_SAFE) {                                   // check-in: confirm at once, nothing is latched
    LOGF("ALERTRX,%lu,%u,%u,%u,%u,%s\n", (unsigned long)now, p.src, c, p.ref, p.hops, p.text);
    sendToRoom(T_RCPT, p.src, p.ref);
    sendToRoom(T_ACK, p.src, p.ref);
    fx(FX_SAFE); bz(BZ_SAFE); toast(TO_SAFE, p.src);
    return;
  }
  if (c == CODE_CANCEL) {                                 // the person cancelled their alert
    bool had = (R.status != 0);
    if (had) { R.clearedSeq = R.seq; R.status = 0; }
    LOGF("CANCELLED,%lu,%u,%d\n", (unsigned long)now, p.src, had);
    sendToRoom(T_RCPT, p.src, p.ref);
    sendToRoom(T_ACK, p.src, p.ref);
    if (had) { fx(FX_CANCEL); bz(BZ_CLEAR); toast(TO_CANCELLED, p.src); }
    return;
  }
  if (c != CODE_MED && c != CODE_SUP) return;

  if (p.ref == R.clearedSeq) {                            // already closed by the operator: just settle the field node
    sendToRoom(T_RCPT, p.src, p.ref);
    sendToRoom(T_ACK, p.src, p.ref);
    return;
  }
  bool retry = (R.status != 0 && R.seq == p.ref);
  if (!retry) {                                           // a new alert
    R.code = c; R.seq = p.ref; R.status = 1; R.since = now; R.hops = p.hops;
    if (c == CODE_MED) newMedMs = now;
    flashStart = now; flashUntil = now + 1200;            // screen flashes on arrival
    LOGF("ALERTRX,%lu,%u,%u,%u,%u,%s\n", (unsigned long)now, p.src, c, p.ref, p.hops, p.text);
  }
  sendToRoom(T_RCPT, p.src, p.ref);                       // receipt: the field node stops its fast retries
  if (R.status == 2) sendToRoom(T_ACK, p.src, p.ref);     // repeat of an alert that was already acknowledged
}

void noteHeard(const Packet &p, int8_t rssi) {
  (void)rssi;
  Room &R = room[p.src];
  bool wasOff = R.offline;
  R.seen = millis() | 1;
  R.offline = false;
  if (p.type == T_HELLO) R.isRelay = true;
  if (wasOff) { toast(TO_ONLINE, p.src); LOGF("ONLINE,%lu,%u\n", millis(), p.src); }
}

void consume(const Packet &p, int8_t rssi) {
  switch (p.type) {
    case T_TELEM: {
      Room &R = room[p.src];
      R.temp = (p.tempX10 == -999) ? NAN : p.tempX10 / 10.0f;
      R.hum = p.hum;
      R.telemAt = millis() | 1;
      setLabel(R, p.text);
      LOGF("TELEM,%lu,%u,%.1f,%u\n", millis(), p.src, R.temp, R.hum);
      break;
    }
    case T_ALERT: handleAlert(p); break;
    case T_PING:
    case T_PONG: pingConsume(p, rssi); break;
    default: break;
  }
}

void checkOffline() {
  uint32_t now = millis();
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].seen == 0) continue;
    bool off = (now - room[r].seen > (room[r].isRelay ? OFFLINE_RELAY_MS : OFFLINE_FIELD_MS));
    if (off && !room[r].offline) {
      fx(FX_OFFLINE); bz(BZ_OFFLINE); toast(TO_OFFLINE, r);
      LOGF("OFFLINE,%lu,%d\n", (unsigned long)now, r);
    }
    room[r].offline = off;
  }
}

void operatorButtons() {
  btnUpdate(b1); btnUpdate(b2); btnUpdate(b3);
  uint32_t now = millis();
  if (b1.pressedEv || b2.pressedEv || b3.pressedEv) LOGF("BTN,%lu,%s\n", (unsigned long)now, b1.pressedEv ? "ACK" : (b2.pressedEv ? "CLEAR" : "MUTE"));
  if (b1.pressedEv) {                                     // ACK: most urgent pending alert
    int r = pickPending();
    if (r) {
      sendToRoom(T_ACK, r, room[r].seq);
      room[r].status = 2;
      fx(FX_ACK); bz(BZ_ACK); toast(TO_ACKED, r);
      LOGF("ACKTX,%lu,%d,%u\n", (unsigned long)now, r, room[r].seq);
    } else toast(TO_NOALERT, 0);
  }
  if (b2.pressedEv) {                                     // CLEAR: close the oldest acknowledged alert
    int r = pickOldestAcked();
    if (r) {
      room[r].clearedSeq = room[r].seq; room[r].status = 0;
      bz(BZ_CLEAR); toast(TO_CLEARED, r);
      LOGF("CLEARED,%lu,%d\n", (unsigned long)now, r);
    } else toast(TO_NOCLEAR, 0);
  }
  if (b3.pressedEv) {                                     // MUTE: toggle 30 s (lights stay on)
    bool wasMuted = now < muteUntil;
    muteUntil = wasMuted ? 0 : now + MUTE_MS;
    toast(wasMuted ? TO_UNMUTED : TO_MUTED, 0);
  }
}

// ================= LEDs AND BUZZER =================
void centerLeds(uint32_t now) {
  uint8_t v[3] = {0, 0, 0};
  if (now < bootUntil) {
    for (uint8_t i = 0; i < 3; i++) v[i] = wKitt(i, now - bootStart, 700);        // start-up scanner
  } else {
    Flags f = scanRooms();
    if (f.pendMed) {
      uint32_t m = now - newMedMs;
      if (m < 1500) v[0] = wStrobe(m, 45, 45) ? 255 : 0;                          // arrival: rapid strobe
      else { uint32_t c = now % 700; v[0] = (c < 90 || (c >= 170 && c < 260)) ? 255 : 0; }   // then double flash
    } else if (f.anyMed) v[0] = wBreathe(now, 3000, 8, 110);                      // acknowledged: slow glow
    if (f.pendSup) v[1] = wBreathe(now, 1000, 25, 255);                           // supplies: pulse
    else if (f.anySup) v[1] = wBreathe(now, 3000, 8, 110);
    if (!f.pendMed && !f.pendSup) v[2] = (uint32_t)wHeartbeat(now, 2000) * 90 / 255;   // idle: heartbeat

    if (fxType != FX_NONE) {                                                      // one-shot overlays
      uint32_t t = now - fxStart;
      bool done = false;
      if (fxType == FX_ACK) { if (t < 540) v[t / 180] = 255; else done = true; }  // red -> yellow -> green wave
      else if (fxType == FX_SAFE) {
        if (t < 900) v[2] = (t < 600) ? (wStrobe(t, 100, 100) ? 255 : 0) : (uint8_t)(255 - (t - 600) * 255 / 300);
        else done = true;
      } else if (fxType == FX_OFFLINE) { if (t < 480) v[1] = wStrobe(t, 80, 80) ? 255 : 0; else done = true; }
      else if (fxType == FX_CANCEL) {
        if (t < 720) { bool a = (t / 120) % 2 == 0; v[0] = a ? 255 : 0; v[2] = a ? 0 : 255; } else done = true;
      }
      if (done) fxType = FX_NONE;
    }
  }
  for (uint8_t i = 0; i < 3; i++) ledSet(i, v[i]);
}

void centerBuzzer(uint32_t now) {
  Flags f = scanRooms();
  bool on = false;
  if (now >= muteUntil) {
    if (f.pendMed) {
      uint32_t m = now - newMedMs;
      on = (m < 1500) ? wStrobe(m, 100, 100) : wStrobe(now, 300, 250);            // urgent beeping until ACK
    } else if (f.pendSup) {
      uint32_t c = now % 3000;
      on = (c < 80) || (c >= 180 && c < 260);                                     // double beep every 3 s
    }
  }
  if (bzType != BZ_NONE) {                                                        // one-shots also sound when muted
    uint32_t t = now - bzStart;
    bool done = false;
    if (bzType == BZ_ACK)          { if (t < 160) on = on || (t < 40) || (t >= 80 && t < 120); else done = true; }
    else if (bzType == BZ_CLEAR)   { if (t < 80) on = on || (t < 50); else done = true; }
    else if (bzType == BZ_SAFE)    { if (t < 80) on = on || (t < 70); else done = true; }
    else if (bzType == BZ_OFFLINE) { if (t < 600) on = on || (t < 100) || (t >= 200 && t < 300) || (t >= 400 && t < 500); else done = true; }
    if (done) bzType = BZ_NONE;
  }
  buzz(on);
}

// ================= SCREEN =================
Adafruit_SSD1306 display(128, 64, &Wire, -1);
bool hasOLED = false;
bool lastInv = false;

// Text helpers: every string is clipped to the width it is given, so text can never run into another zone.
void txt(int x, int y, uint8_t size, const char *s, int maxW = 128) {
  char b[24];
  int maxChars = maxW / (6 * size);
  if (maxChars > 22) maxChars = 22;
  strncpy(b, s, maxChars);
  b[maxChars] = 0;
  display.setTextSize(size);
  display.setCursor(x, y);
  display.print(b);
}
void txtR(int xr, int y, uint8_t size, const char *s) { int w = (int)strlen(s) * 6 * size; txt(xr - w, y, size, s, w); }
void txtC(int x0, int x1, int y, uint8_t size, const char *s) {
  int w = (int)strlen(s) * 6 * size, room = x1 - x0 + 1;
  if (w > room) w = (room / (6 * size)) * 6 * size;          // clip to the zone
  txt(x0 + (room - w) / 2, y, size, s, w);
}
void setInvert(bool inv) { if (inv != lastInv) { display.invertDisplay(inv); lastInv = inv; } }

void iconMed(int cx, int cy, uint16_t c)   { display.fillRect(cx - 9, cy - 3, 19, 7, c); display.fillRect(cx - 3, cy - 9, 7, 19, c); }
void iconDrop(int cx, int cy, uint16_t c)  { display.fillTriangle(cx, cy - 11, cx - 7, cy + 1, cx + 7, cy + 1, c); display.fillCircle(cx, cy + 4, 7, c); }
void iconCheck(int cx, int cy, uint16_t c) {
  for (int d = 0; d < 3; d++) { display.drawLine(cx - 9, cy + d, cx - 3, cy + 6 + d, c); display.drawLine(cx - 3, cy + 6 + d, cx + 9, cy - 7 + d, c); }
}

void drawSplash(uint32_t now) {
  uint32_t t = now - bootStart;
  setInvert(false);
  display.clearDisplay();
  for (int k = 0; k < 3; k++) { int r = (int)(t / 12) - k * 18; if (r > 2 && r < 70) display.drawCircle(64, 32, r, SSD1306_WHITE); }
  display.fillRect(8, 10, 112, 44, SSD1306_BLACK);               // clear the area behind the text: rings never touch it
  display.setTextColor(SSD1306_WHITE);
  txtC(0, 127, 14, 3, "ECHO");
  txtC(0, 127, 42, 1, "when networks fail");
  display.display();
}

void drawHeader(uint32_t now, const struct Flags &f)
 {
  display.fillRect(0, 0, 128, 10, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK);
  txt(3, 1, 1, "ECHO-NET", 48);                                  // x 3..51
  if (f.pend > 1) {                                              // badge: how many alerts are waiting
    char b[12]; snprintf(b, sizeof(b), "x%d", f.pend);
    display.fillRoundRect(56, 1, 22, 8, 2, SSD1306_BLACK);
    display.setTextColor(SSD1306_WHITE);
    txtC(56, 77, 1, 1, b);
    display.setTextColor(SSD1306_BLACK);
  }
  uint32_t age = now - lastBeaconTx;                             // heartbeat ring pulses with every beacon sent
  display.fillCircle(86, 5, 1, SSD1306_BLACK);
  if (age < 600) display.drawCircle(86, 5, 1 + age / 150, SSD1306_BLACK);
  char r[12]; snprintf(r, sizeof(r), "%d UP", f.online);
  txtR(125, 1, 1, r);                                            // right edge, at most 5 chars = 30 px (x >= 95)
  display.setTextColor(SSD1306_WHITE);
}

void drawMarquee(uint32_t now, int x0, int x1, int y, const char *text) {   // scrolls inside [x0, x1], whole characters only
  int n = (int)strlen(text), span = x1 - x0 + 1;
  int total = n * 6 + span;
  int off = (int)((now * 38UL / 1000UL) % (uint32_t)total);                   // 38 pixels per second
  display.setTextSize(1);
  for (int i = 0; i < n; i++) {
    int x = x1 + 1 - off + i * 6;
    if (x >= x0 && x + 6 <= x1 + 1) { display.setCursor(x, y); display.write((uint8_t)text[i]); }
  }
}

bool telemOk(int r) { return r != CENTER_ID && room[r].telemAt != 0 && !room[r].isRelay && !room[r].offline; }

void drawThermo(float t) {                                       // thermometer icon; the level follows the temperature
  int level = isnan(t) ? 0 : (int)(t * 16.0f / 50.0f);           // 0 C .. 50 C  ->  0 .. 16 pixels
  if (level < 0) level = 0;
  if (level > 16) level = 16;
  display.drawRoundRect(14, 13, 9, 22, 4, SSD1306_WHITE);
  display.fillCircle(18, 38, 6, SSD1306_WHITE);
  if (level > 0) display.fillRect(16, 33 - level, 5, level + 3, SSD1306_WHITE);
}

void drawTelemetryView(uint32_t now, int r) {                    // temperature and humidity reported by a site
  Room &R = room[r];
  char name[16], s[16];
  siteName(r, name, sizeof(name));
  name[8] = 0;
  txt(44, 12, 1, name, 48);                                      // x 44..92
  uint32_t age = (now - R.telemAt) / 1000;
  if (age < 100) snprintf(s, sizeof(s), "%lus", (unsigned long)age);
  else snprintf(s, sizeof(s), "%lum", (unsigned long)(age / 60 > 99 ? 99 : age / 60));
  txtR(125, 12, 1, s);                                           // x >= 101
  if (isnan(R.temp)) snprintf(s, sizeof(s), "--.-C"); else snprintf(s, sizeof(s), "%.1fC", R.temp);
  txt(44, 22, 2, s, 84);                                         // big temperature
  if (R.hum == 255 || R.hum == 0) snprintf(s, sizeof(s), "HUMIDITY --"); else snprintf(s, sizeof(s), "%d%% HUMIDITY", R.hum);
  txt(44, 38, 1, s, 84);
  drawThermo(R.temp);
}

void drawIdle(uint32_t now, const struct Flags &f)
 {
  (void)f;
  int ids[MAX_NODES], n = 0;
  for (int r = 2; r <= MAX_NODES; r++) if (telemOk(r)) ids[n++] = r;
  uint32_t cycle = 4500UL + 3200UL * n;                          // headline 4.5 s, then each site's temperature 3.2 s
  uint32_t m = now % cycle;
  if (n > 0 && m >= 4500) { drawTelemetryView(now, ids[(m - 4500) / 3200]); return; }

  int a = 3 + (int)((now / 70) % 13), b = 3 + (int)(((now / 70) + 6) % 13);   // two expanding rings = "listening"
  display.drawCircle(18, 29, a, SSD1306_WHITE);
  display.drawCircle(18, 29, b, SSD1306_WHITE);
  display.fillCircle(18, 29, 2, SSD1306_WHITE);
  const char *page[3] = {"STANDBY", "MESH ON", EVENT_NAME};                   // headline changes every 1.5 s
  txt(44, 14, 2, page[(now / 1500) % 3], 84);
  drawMarquee(now, 44, 127, 36, MARQUEE_TEXT);                                // why this network exists
}

void drawAlert(uint32_t now, int r, bool pending) {
  Room &R = room[r];
  bool pulse = ((now / 160) % 2) == 0;                           // 3 Hz pulse
  uint16_t fg = SSD1306_WHITE;
  if (pending && pulse) { display.fillRoundRect(2, 12, 32, 32, 4, SSD1306_WHITE); fg = SSD1306_BLACK; }
  else display.drawRoundRect(2, 12, 32, 32, 4, SSD1306_WHITE);
  if (!pending) iconCheck(18, 28, fg);
  else if (R.code == CODE_MED) iconMed(18, 28, fg);
  else iconDrop(18, 28, fg);

  char name[16];
  siteName(r, name, sizeof(name));                               // e.g. VILLAGE
  if (strlen(name) <= 7) txt(40, 12, 2, name, 84);               // big: up to 7 letters
  else txt(40, 16, 1, name, 88);                                 // longer names: one line of up to 14 letters
  const char *need = pending ? (R.code == CODE_MED ? NEED_RED : NEED_YEL) : "ACKNOWLEDGED";
  txt(40, 30, 1, need, 88);                                      // RESCUE NOW / NEEDS SUPPLIES
  uint32_t secs = (now - R.since) / 1000;
  char tm[8];
  snprintf(tm, sizeof(tm), "%02lu:%02lu", (unsigned long)(secs / 60 > 99 ? 99 : secs / 60), (unsigned long)(secs % 60));
  txt(40, 38, 1, tm, 30);                                        // how long it has waited  (x 40..70)
  char rt[12];                                                   // right side rotates: route -> temperature -> humidity
  int phase = (int)((now / 1800) % 3);
  bool hasT = (R.telemAt != 0);
  if (phase == 1 && hasT) { if (isnan(R.temp)) snprintf(rt, sizeof(rt), "--.-C"); else snprintf(rt, sizeof(rt), "%.1fC", R.temp); }
  else if (phase == 2 && hasT) { if (R.hum == 255 || R.hum == 0) snprintf(rt, sizeof(rt), "-- RH"); else snprintf(rt, sizeof(rt), "%d%% RH", R.hum); }
  else if (R.hops == 0) snprintf(rt, sizeof(rt), "DIRECT");
  else snprintf(rt, sizeof(rt), "%d HOP%s", R.hops, R.hops == 1 ? "" : "S");
  txtR(125, 38, 1, rt);                                          // x 89..125
}

void drawMap(uint32_t now) {                                     // one box per node 2..16
  for (int id = 2; id <= MAX_NODES; id++) {
    int x = 4 + (id - 2) * 8, y = 47;
    Room &R = room[id];
    if (R.seen == 0) { display.drawPixel(x + 3, y + 3, SSD1306_WHITE); continue; }          // unused slot
    if (R.offline) {                                                                        // offline: blinking cross
      display.drawRect(x, y, 7, 7, SSD1306_WHITE);
      if ((now / 500) % 2) { display.drawLine(x, y, x + 6, y + 6, SSD1306_WHITE); display.drawLine(x + 6, y, x, y + 6, SSD1306_WHITE); }
      continue;
    }
    if (R.isRelay) { display.drawCircle(x + 3, y + 3, 3, SSD1306_WHITE); display.drawPixel(x + 3, y + 3, SSD1306_WHITE); continue; }
    if (R.status == 1) { if ((now / 125) % 2) display.fillRect(x, y, 7, 7, SSD1306_WHITE); else display.drawRect(x, y, 7, 7, SSD1306_WHITE); }
    else if (R.status == 2) display.fillRect(x, y, 7, 7, SSD1306_WHITE);
    else { display.drawRect(x, y, 7, 7, SSD1306_WHITE); display.drawPixel(x + 3, y + 3, SSD1306_WHITE); }
  }
}

void drawFooter(uint32_t now, const struct Flags &f)
 {
  if (now < toastUntil && toastType != TO_NONE) {                // a message temporarily replaces the three labels
    char s[32], nm[16];
    int r = toastRoom;
    siteName(r, nm, sizeof(nm));
    nm[8] = 0;                                                   // names are shortened to 8 letters in messages
    switch (toastType) {
      case TO_ACKED:     snprintf(s, sizeof(s), "%s ACK SENT", nm); break;
      case TO_CLEARED:   snprintf(s, sizeof(s), "%s CLEARED", nm); break;
      case TO_MUTED:     snprintf(s, sizeof(s), "MUTED 30 S"); break;
      case TO_UNMUTED:   snprintf(s, sizeof(s), "SOUND ON"); break;
      case TO_NOALERT:   snprintf(s, sizeof(s), "NO ALERT WAITING"); break;
      case TO_NOCLEAR:   snprintf(s, sizeof(s), "NOTHING TO CLEAR"); break;
      case TO_OFFLINE:   snprintf(s, sizeof(s), "%s OFFLINE", nm); break;
      case TO_ONLINE:    snprintf(s, sizeof(s), "%s BACK ONLINE", nm); break;
      case TO_SAFE:      snprintf(s, sizeof(s), "%s IS SAFE", nm); break;
      default:           snprintf(s, sizeof(s), "%s CANCELLED", nm); break;
    }
    display.fillRect(0, 55, 128, 9, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
    txtC(0, 127, 56, 1, s);
    display.setTextColor(SSD1306_WHITE);
    return;
  }
  bool muted = now < muteUntil;
  bool hiAck = f.pend > 0 && ((now / 300) % 2 == 0);             // ACK blinks while something is waiting
  bool hiClr = f.acked > 0;
  struct { int x0, x1; const char *label; bool hi; } L[3] = {
    {0, 41, "ACK", hiAck}, {43, 84, "CLEAR", hiClr}, {86, 127, muted ? "UNMUTE" : "MUTE", muted}
  };
  for (int i = 0; i < 3; i++) {
    if (L[i].hi) { display.fillRect(L[i].x0, 55, L[i].x1 - L[i].x0 + 1, 9, SSD1306_WHITE); display.setTextColor(SSD1306_BLACK); }
    txtC(L[i].x0, L[i].x1, 56, 1, L[i].label);
    display.setTextColor(SSD1306_WHITE);
  }
}

void uiRender() {
  uint32_t now = millis();
  if (now < bootUntil) { drawSplash(now); return; }
  Flags f = scanRooms();
  int top = pickPending();
  int ackd = pickOldestAcked();
  setInvert(now < flashUntil && ((now - flashStart) / 150) % 2 == 0);     // screen flashes when an alert arrives
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  drawHeader(now, f);
  if (top) drawAlert(now, top, true);
  else if (ackd) drawAlert(now, ackd, false);
  else drawIdle(now, f);
  drawMap(now);
  drawFooter(now, f);
  display.display();
}

uint16_t uiFrameMs() { return pickPending() == 0 ? 66 : 40; }   // 15 fps idle, 25 fps with an alert

#if UI_ON_SEPARATE_CORE
void uiTask(void *arg) {
  (void)arg;
  for (;;) { uiRender(); vTaskDelay(pdMS_TO_TICKS(uiFrameMs())); }
}
#endif

// ================= SETUP / LOOP =================
void serialCommands() {
  while (Serial.available()) { char c = Serial.read(); if (c == 'p') pingToggle(); }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  pinMode(PIN_BTN1, INPUT_PULLUP);
  pinMode(PIN_BTN2, INPUT_PULLUP);
  pinMode(PIN_BTN3, INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);
  buzz(false);
  ledInit();

  Wire.begin(PIN_SDA, PIN_SCL);
  hasOLED = display.begin(SSD1306_SWITCHCAPVCC, 0x3C);

  memset(room, 0, sizeof(room));
  for (int r = 0; r <= MAX_NODES; r++) room[r].temp = NAN;
  radioBegin();

  bootStart = millis();
  bootUntil = bootStart + 1600;
#if UI_ON_SEPARATE_CORE
  if (hasOLED) xTaskCreatePinnedToCore(uiTask, "ui", 6144, NULL, 1, NULL, 0);
#endif
  LOGF("# ECHO-Net v2 CENTER  node %d  chip %s  MAC %s  OLED:%d  EMULATE_LINE:%d  ALLOWLIST:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), hasOLED, EMULATE_LINE, USE_MAC_ALLOWLIST);
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  txPump();

  operatorButtons();
  uint32_t now = millis();
  if (now - lastBeaconTx >= BEACON_MS) { Packet b = makePacket(T_BEACON, 0); txNow(b); lastBeaconTx = now; }
  if (now - lastOfflineCheck > 1000) { lastOfflineCheck = now; checkOffline(); }
  centerLeds(now);
  centerBuzzer(now);
  pingTick();
  serialCommands();
  statTick();
#if !UI_ON_SEPARATE_CORE
  static uint32_t lastUi = 0;
  if (hasOLED && now - lastUi >= uiFrameMs()) { lastUi = now; uiRender(); }
#endif
  txPump();
  delay(1);
}
