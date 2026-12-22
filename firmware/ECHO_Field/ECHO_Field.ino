/*
  ECHO-Net v2  -  FIELD node   (village or remote site in a disaster area)
  Board: ESP32-S3 CAM (ESP32-S3-WROOM-1 + camera)   MAC 80:B5:4E:C5:DD:10        Node ID: 3 (unique number 2..16 per site)

  Buttons    RED = medical emergency | YELLOW = supplies / help | GREEN short press = "I am safe"
             GREEN held for 1.5 s = CANCEL my alert (the GREEN LED fills up while you hold)
  Every alert is repeated until the center confirms (receipt), and the LED of the pressed colour shows the state:
      steady, then fast blink ..... sending           scanner sweep ... still searching for the network
      lub-dub heartbeat ........... delivered; waiting for the operator
      3 flashes, then solid ....... ACKNOWLEDGED: help is coming
  Idle: green breathing = network alive   |   yellow double-blink = no signal from the center
  A lower-priority button never replaces a pending emergency (YELLOW cannot overwrite RED); a quick double-blink
  means "ignored".

  ESP32-S3 notes
    - Tools > Board: "ESP32S3 Dev Module". Match the flash / PSRAM options to your module's marking
      (N8 = no PSRAM; R2 = quad PSRAM; R8 = octal PSRAM). A wrong PSRAM option makes the board boot-loop.
    - No Serial output? Use the port marked UART, or set Tools > "USB CDC On Boot" to Enabled for the USB port.
    - The pins below were chosen on purpose for an ESP32-S3 CAM board: all are plain GPIOs that are NOT used by
      the camera (4-13, 15-18), flash/PSRAM (26-37), the SD card slot (38-40), USB (19, 20), the UART (43, 44),
      boot straps (0, 3, 45, 46) or the on-board RGB LED (48). Only these 7 header pins are left free:
      1, 2, 14, 21, 41, 42, 47 - and this sketch uses exactly those.
  Field -> center traffic is sent ONLY to the relay board (unicast to its MAC); the relay forwards it to the center.
  Wiring:  DHT11 data=GPIO21 | buttons to GND: RED=GPIO1 YELLOW=GPIO2 GREEN=GPIO14
           LEDs (each via 220R to GND): red=GPIO41 yellow=GPIO42 green=GPIO47
  Libraries (Library Manager): DHT sensor library, Adafruit Unified Sensor.  ESP32 Arduino core 2.x or 3.x.
  Several villages? Give each field board its own NODE_ID (2..16), its own SITE_LABEL, and add its MAC to the
  allow-list of all three sketches. The center shows the label on its screen.
  Serial Monitor: 115200 baud. Type 1, 2 or 3 to simulate RED / YELLOW / GREEN, c = cancel, p = ping test,
  b = show the raw level of the three button pins. Every real press prints a BTN line: if you press a button and
  no BTN line appears, the problem is the wiring or the pin number, not the radio.
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <math.h>
#include <DHT.h>

// ================= THIS BOARD =================
#define NODE_ID           3          // unique number 2..16 (not 1: that is the center)
#define SITE_LABEL        "VILLAGE"  // name of THIS site, shown on the center screen (max 14 letters, no personal names)
#define TELEMETRY_MS      8000       // temperature and humidity are sent this often
#define KEEPALIVE_MS      2500       // while waiting for the operator the alert is repeated this often
#define LINK_TIMEOUT_MS   10000      // no signal from the center for this long = "no network"
#define ACK_SOLID_MS      15000      // how long the LED stays solid after the operator acknowledged
#define CANCEL_HOLD_MS    1500       // hold GREEN this long to cancel
#define PING_TARGET       CENTER_ID
#define PING_INTERVAL_MS  2000
#define PING_COUNT        100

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

// ================= PINS (ESP32-S3 CAM: camera-free, flash/PSRAM-free, strap-free) =================
#define PIN_DHT        21   // DHT11 data
#define PIN_BTN1       1    // RED    (rescue / medical)
#define PIN_BTN2       15    // YELLOW (supplies / help)
#define PIN_BTN3       14   // GREEN  (I am safe / cancel)
#define PIN_LED_RED    41
#define PIN_LED_YEL    42
#define PIN_LED_GRN    47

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

// Everything this board sends to the center goes ONLY to the relay (unicast to the relay's MAC), never straight to
// the center. The relay then forwards it to the center.
const uint8_t RELAY_MAC[6] = {0xfc, 0xe8, 0xc0, 0xa1, 0xf3, 0x04};   // relay   FC:E8:C0:A1:F3:04  (ESP32-CAM AI Thinker)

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

// ================= STATE =================
DHT dht(PIN_DHT, DHT11);

enum AlState { AL_NONE, AL_SENDING, AL_DELIVERED, AL_ACKED };
AlState alState = AL_NONE;
uint8_t alCode = 0, alTries = 0;
uint16_t alSeq = 0, alertCounter = 0;
uint32_t alStart = 0, alNextTx = 0, alUntil = 0, ackStart = 0, lastRcpt = 0;
uint32_t lastHeardCenter = 0, nextTelem = 0, denyUntil = 0, bootStart = 0, bootUntil = 0;
uint8_t denyIdx = 0;
bool greenArm = false;
float lastT = NAN, lastH = NAN;

uint8_t idxOf(uint8_t code) { return code == CODE_MED ? 0 : (code == CODE_SUP ? 1 : 2); }   // which LED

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
  const uint8_t *to = (p.dst == CENTER_ID) ? RELAY_MAC : BCAST;   // field -> center: only via the relay
  return esp_now_send(to, (const uint8_t*)&p, sizeof(p)) == ESP_OK;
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

  esp_now_peer_info_t relayPeer;                // the relay: every packet for the center is sent to this peer
  memset(&relayPeer, 0, sizeof(relayPeer));
  memcpy(relayPeer.peer_addr, RELAY_MAC, 6);
  relayPeer.channel = 0;
  relayPeer.encrypt = false;
  if (esp_now_add_peer(&relayPeer) != ESP_OK) { Serial.println("ESP-NOW add relay peer failed - restarting"); delay(500); ESP.restart(); }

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
void btnUpdate(Btn &b);
void btnUpdate(Btn &b) {
  b.pressedEv = b.releasedEv = false;
  bool now = (digitalRead(b.pin) == LOW);
  if (now != b.down && millis() - b.changedAt >= 15) {   // 15 ms debounce, reacts on the very first edge
    b.changedAt = millis();
    b.down = now;
    if (now) { b.pressedEv = true; b.downSince = millis(); }
    else b.releasedEv = true;
  }
}

// ================= SENDING =================
void sendTelemetry() {
  if (alState == AL_NONE || alState == AL_ACKED) {         // never read the sensor while an alert is active
    lastT = dht.readTemperature();
    lastH = dht.readHumidity();
  }
  Packet p = makePacket(T_TELEM, CENTER_ID);
  p.tempX10 = isnan(lastT) ? -999 : (int16_t)(lastT * 10);
  p.hum = isnan(lastH) ? 255 : (uint8_t)lastH;
  snprintf(p.text, sizeof(p.text), "%s", SITE_LABEL);        // so the center knows this site's name
  txNow(p);
  nextTelem = millis() + TELEMETRY_MS + random(0, 1500);   // random offset so many rooms do not transmit together
}

uint16_t retryDelay(uint8_t tries) {                       // quick at first, then gentler: never gives up
  static const uint16_t d[] = {300, 450, 650, 900, 1300, 1800, 2400};
  return d[(tries >= 1 ? tries - 1 : 0) > 6 ? 6 : (tries >= 1 ? tries - 1 : 0)];
}

void sendAlertPacket() {
  Packet p = makePacket(T_ALERT, CENTER_ID);
  p.ref = alSeq;
  p.code = alCode;
  snprintf(p.text, sizeof(p.text), "%s", SITE_LABEL);
  txUrgent(p);                                             // three copies a few ms apart
  if (alTries < 250) alTries++;
  LOGF("ALERT,%lu,%u,%u,%u\n", millis(), alCode, alSeq, alTries);
}

void startAlert(uint8_t code) {
  alCode = code;
  alSeq = ++alertCounter;
  alTries = 0;
  alStart = millis();
  lastRcpt = 0;
  alState = AL_SENDING;
  sendAlertPacket();                                       // goes out in this very loop pass
  alNextTx = millis() + retryDelay(alTries);
}

void deny(uint8_t ledIdx) { denyIdx = ledIdx; denyUntil = millis() + 400; }

void tryAlert(uint8_t code) {
  bool busy = (alState == AL_SENDING || alState == AL_DELIVERED);
  if (busy && alCode != CODE_SAFE && alCode != CODE_CANCEL) {   // an emergency alert is already on its way
    if (code == alCode) { deny(idxOf(alCode)); Serial.println("INFO,this alert is already on its way"); return; }
    if (code > alCode)  { deny(idxOf(alCode)); Serial.println("INFO,lower priority ignored (hold GREEN to cancel)"); return; }
  }
  startAlert(code);                                        // an upgrade (YELLOW -> RED) is allowed
}

// ================= PACKET PROCESSING =================
void noteHeard(const Packet &p, int8_t rssi) {
  (void)rssi;
  if (p.src == CENTER_ID) lastHeardCenter = millis() | 1;  // beacon, receipt, ack... all prove the link is alive
}

void consume(const Packet &p, int8_t rssi) {
  uint32_t now = millis();
  switch (p.type) {
    case T_RCPT:                                           // the center received our alert
      if (p.dst == NODE_ID && p.ref == alSeq) {
        lastRcpt = now;
        if (alState == AL_SENDING) {
          alState = AL_DELIVERED;
          alNextTx = now + KEEPALIVE_MS;
          LOGF("DELIVERED,%lu,%u,%lu,%u\n", (unsigned long)now, alSeq, (unsigned long)(now - alStart), alTries);
        }
      }
      break;
    case T_ACK:                                            // the operator acknowledged: help is coming
      if (p.dst == NODE_ID && p.ref == alSeq && (alState == AL_SENDING || alState == AL_DELIVERED)) {
        if (alState == AL_SENDING)
          LOGF("DELIVERED,%lu,%u,%lu,%u\n", (unsigned long)now, alSeq, (unsigned long)(now - alStart), alTries);
        alState = AL_ACKED;
        ackStart = now;
        alUntil = now + ((alCode == CODE_MED || alCode == CODE_SUP) ? ACK_SOLID_MS : 3000);
        LOGF("ACKED,%lu,%u,%lu\n", (unsigned long)now, alSeq, (unsigned long)(now - alStart));
      }
      break;
    case T_PING:
    case T_PONG: pingConsume(p, rssi); break;
    default: break;
  }
}

// ================= ALERT LOGIC =================
void alertTick() {
  uint32_t now = millis();
  if (alState == AL_SENDING && now >= alNextTx) {          // no receipt yet: try again, quickly
    sendAlertPacket();
    alNextTx = now + retryDelay(alTries) + random(0, 80);
    if (alTries == 6) LOGF("SEARCHING,%lu,%u\n", (unsigned long)now, alSeq);
  }
  if (alState == AL_DELIVERED) {
    if (now >= alNextTx) { sendAlertPacket(); alNextTx = now + KEEPALIVE_MS + random(0, 200); }   // keep-alive: lets the
    if (now - lastRcpt > 9000) { alState = AL_SENDING; alTries = 1; alNextTx = now + 300; }       // center re-send a lost ACK
  }
  if (alState == AL_ACKED && now > alUntil) alState = AL_NONE;
}

void fieldButtons() {
  btnUpdate(b1); btnUpdate(b2); btnUpdate(b3);
  uint32_t now = millis();
  if (b1.pressedEv) { LOGF("BTN,%lu,RED\n", (unsigned long)now); tryAlert(CODE_MED); }   // RED and YELLOW act on the very
  if (b2.pressedEv) { LOGF("BTN,%lu,YELLOW\n", (unsigned long)now); tryAlert(CODE_SUP); } // first edge: no waiting
  if (b3.pressedEv) { LOGF("BTN,%lu,GREEN\n", (unsigned long)now); greenArm = true; }
  if (greenArm && b3.down && now - b3.downSince >= CANCEL_HOLD_MS) { greenArm = false; startAlert(CODE_CANCEL); }
  if (greenArm && b3.releasedEv) { greenArm = false; tryAlert(CODE_SAFE); }      // short press
}

// ================= LIGHTS =================
void fieldLeds(uint32_t now) {
  uint8_t v[3] = {0, 0, 0};
  if (now < bootUntil) {
    for (uint8_t i = 0; i < 3; i++) v[i] = wKitt(i, now - bootStart, 700);        // start-up scanner
  } else {
    uint8_t idx = idxOf(alCode);
    bool link = (lastHeardCenter != 0 && now - lastHeardCenter < LINK_TIMEOUT_MS);
    if (greenArm && b3.down) {                                                    // holding GREEN: fills up to "cancel"
      uint32_t held = now - b3.downSince;
      v[2] = held >= CANCEL_HOLD_MS ? 255 : (uint8_t)(held * 255 / CANCEL_HOLD_MS);
    } else if (alState == AL_SENDING) {
      uint32_t t = now - alStart;
      if (alTries >= 6) { for (uint8_t i = 0; i < 3; i++) v[i] = wKitt(i, now, 900); }      // scanner: still searching
      else v[idx] = (t < 250) ? 255 : (wStrobe(t, 80, 80) ? 255 : 0);                       // steady, then fast blink
    } else if (alState == AL_DELIVERED) {
      uint32_t t = now - alStart;
      v[idx] = (t < 300) ? 255 : wHeartbeat(t, 1400);                                       // solid at once, then lub-dub
    } else if (alState == AL_ACKED) {
      uint32_t t = now - ackStart;
      if (t < 600) v[idx] = wStrobe(t, 100, 100) ? 255 : 0;                                 // three quick flashes
      else if (alUntil - now < 1500) v[idx] = (uint8_t)((alUntil - now) * 255 / 1500);      // fade out
      else v[idx] = 255;                                                                    // solid
    } else if (link) {
      v[2] = wBreathe(now, 3200, 3, 70);                                                    // calm breathing: network alive
    } else {
      uint32_t c = now % 3000;                                                              // yellow double blink: no network
      v[1] = (c < 90 || (c >= 250 && c < 340)) ? 140 : 0;
    }
    if (now < denyUntil) v[denyIdx] = wStrobe(denyUntil - now, 50, 50) ? 255 : 0;          // "ignored": quick double blink
  }
  for (uint8_t i = 0; i < 3; i++) ledSet(i, v[i]);
}

void serialCommands() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'p') pingToggle();
    if (c == '1') tryAlert(CODE_MED);
    if (c == '2') tryAlert(CODE_SUP);
    if (c == '3') tryAlert(CODE_SAFE);
    if (c == 'c') startAlert(CODE_CANCEL);
    if (c == 'b') LOGF("PINS,RED(GPIO%d)=%d YELLOW(GPIO%d)=%d GREEN(GPIO%d)=%d   (1 = released, 0 = pressed)\n",
                       PIN_BTN1, digitalRead(PIN_BTN1), PIN_BTN2, digitalRead(PIN_BTN2), PIN_BTN3, digitalRead(PIN_BTN3));
  }
}

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  delay(200);
  pinMode(PIN_BTN1, INPUT_PULLUP);
  pinMode(PIN_BTN2, INPUT_PULLUP);
  pinMode(PIN_BTN3, INPUT_PULLUP);
  ledInit();
  dht.begin();
  radioBegin();
  alertCounter = (uint16_t)random(1, 60000);               // so a rebooted node never reuses an old alert number
  bootStart = millis();
  bootUntil = bootStart + 1200;
  nextTelem = millis() + 1500;
  LOGF("# ECHO-Net v2 FIELD  node %d  chip %s  MAC %s  EMULATE_LINE:%d  ALLOWLIST:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), EMULATE_LINE, USE_MAC_ALLOWLIST);
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  txPump();

  fieldButtons();
  alertTick();
  uint32_t now = millis();
  if ((int32_t)(now - nextTelem) >= 0) sendTelemetry();
  fieldLeds(now);
  pingTick();
  serialCommands();
  statTick();
  txPump();
  delay(1);
}