/*
  ECHO-Net  -  FIELD node   (village or patient room)
  Board: ESP32 Dev Module        MAC FC:E8:C0:A1:F3:04        Node ID: 3 (use a unique number 2..16 per room)

  What it does: three alert buttons (RED medical, YELLOW supplies/help, GREEN I am safe). An alert is repeated
  until the center confirms receipt; the LED of the pressed colour shows the state:
      fast blink = sending   slow blink = delivered, waiting for the operator   solid = acknowledged (help coming)
      all three LEDs blinking = FAILED (no receipt after all attempts)
  It also sends temperature and humidity to the center every 10 seconds.
  Wiring:  DHT11 data=GPIO4 | buttons to GND: RED=GPIO13 YELLOW=GPIO14 GREEN=GPIO18
           LEDs (each via 220R): red=GPIO19 yellow=GPIO23 green=GPIO27   (edit the PIN_LED lines if you wired others)
  Libraries (Library Manager): DHT sensor library, Adafruit Unified Sensor.  ESP32 Arduino core 2.x or 3.x.
  Serial Monitor: 115200 baud. Type 1, 2 or 3 to simulate RED / YELLOW / GREEN, and p for a 100-ping test.
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <DHT.h>

// ================= THIS BOARD =================
#define NODE_ID          3          // unique number 2..16 (not 1: that is the center)
#define ROOM_LABEL       ""         // optional short text sent with alerts, e.g. "ICU-2" (no patient names!)
#define TELEMETRY_MS     10000      // temperature and humidity are sent this often
#define RETRY_MS         3000       // an alert is re-sent this often until the center confirms receipt
#define MAX_RETRIES      8
#define PING_TARGET      CENTER_ID
#define PING_INTERVAL_MS 2000
#define PING_COUNT       100

// ================= NETWORK SETTINGS (identical in all 3 sketches) =================
#define CENTER_ID        1          // the center is always node 1
#define MAX_NODES        16
#define WIFI_CHANNEL     1
#define START_TTL        4          // hop limit of a new packet
#define FWD_DELAY_MIN    5          // random wait before forwarding (ms)
#define FWD_DELAY_MAX    30
#define EMULATE_LINE     1          // bench test only: 1 = pretend ids 1-2-3 form a line (nodes 1 and 3 ignore
                                    // each other, so every message needs 2 hops). Same value on all 3 boards!

// ================= PINS (ESP32 Dev Module) =================
#define PIN_DHT     16
#define PIN_BTN1    12   // RED    (medical)
#define PIN_BTN2    13   // YELLOW (supplies / help)
#define PIN_BTN3    14   // GREEN  (I am safe)
#define PIN_LED_RED 15   // field LEDs: different from the center's pins
#define PIN_LED_YEL 2
#define PIN_LED_GRN 4

// ================= ONLY ACCEPT PACKETS FROM YOUR OWN BOARDS =================
// ECHO-Net works without MAC addresses (it uses broadcast). With USE_MAC_ALLOWLIST 1 this board ignores
// ESP-NOW packets from any other device. This is a filter, not security: MAC addresses can be spoofed.
// Adding a new room? Add its MAC here too (or set USE_MAC_ALLOWLIST to 0). The same table is in all 3 sketches.
#define USE_MAC_ALLOWLIST 1
const uint8_t ALLOWED_MACS[][6] = {
  {0xec, 0xe3, 0x34, 0x1b, 0x28, 0x18},   // center  EC:E3:34:1B:28:18  (ESP32 Dev)
  {0x80, 0xb5, 0x4e, 0xc5, 0xdd, 0x10},   // relay   80:B5:4E:C5:DD:10  (ESP32-S3 Dev)
  {0xfc, 0xe8, 0xc0, 0xa1, 0xf3, 0x04},   // field   FC:E8:C0:A1:F3:04  (ESP32 Dev)
};

// ================= PACKET (identical in all 3 sketches) =================
enum PacketType : uint8_t { T_TELEM = 1, T_ALERT = 2, T_RCPT = 3, T_ACK = 4, T_PING = 5, T_PONG = 6 };
#define CODE_MED  1      // medical emergency        (RED button)
#define CODE_SUP  2      // need supplies / help     (YELLOW button)
#define CODE_SAFE 3      // I am safe / call cancel  (GREEN button)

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
  uint8_t  code;     // alert code 1..3
  char     text[20];
};

struct RxItem { Packet p; int8_t rssi; };

struct PendingFwd {
  bool active;
  uint32_t dueMs;
  Packet f;
};

// State of the alert being sent
enum AlState { AL_NONE, AL_SENDING, AL_DELIVERED, AL_ACKED, AL_FAILED };

// ================= GLOBALS =================
DHT dht(PIN_DHT, DHT11);

const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
QueueHandle_t rxQueue;

struct SeenKey { uint8_t src; uint16_t id; };
SeenKey seen[64];
uint8_t seenIdx = 0;

uint32_t rxCount = 0, txCount = 0, fwdCount = 0;

#define MAX_PENDING_FWD 16
PendingFwd pendingFwd[MAX_PENDING_FWD];

AlState alState = AL_NONE;
uint8_t alCode = 0, alTries = 0;
uint16_t alSeq = 0, alertCounter = 0;
uint32_t alStart = 0, alNextRetry = 0, alUntil = 0, nextTelem = 0;

struct Btn { uint8_t pin; bool last; uint32_t t; };
Btn b1 = {PIN_BTN1, HIGH, 0};
Btn b2 = {PIN_BTN2, HIGH, 0};
Btn b3 = {PIN_BTN3, HIGH, 0};

bool pressed(Btn &b) {
  bool now = digitalRead(b.pin);
  bool fired = false;
  if (now != b.last && millis() - b.t > 40) {
    b.t = millis();
    if (now == LOW) fired = true;
    b.last = now;
  }
  return fired;
}

// ================= HELPERS =================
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

bool alreadySeen(uint8_t src, uint16_t id) {
  for (uint8_t i = 0; i < 64; i++) if (seen[i].src == src && seen[i].id == id) return true;
  return false;
}

void markSeen(uint8_t src, uint16_t id) {
  seen[seenIdx].src = src;
  seen[seenIdx].id = id;
  seenIdx = (seenIdx + 1) % 64;
}

bool heardFromNeighbor(uint8_t relay) {
#if EMULATE_LINE
  return abs((int)relay - (int)NODE_ID) == 1;
#else
  return true;
#endif
}

uint16_t seqNo = 0;

Packet makePacket(uint8_t type, uint8_t dst) {
  Packet p;
  memset(&p, 0, sizeof(p));
  p.type = type; p.src = NODE_ID; p.dst = dst;
  p.ttl = START_TTL; p.hops = 0; p.id = ++seqNo;
  return p;
}

void sendPacket(Packet &p) {
  p.relay = NODE_ID;
  esp_now_send(BCAST, (uint8_t*)&p, sizeof(p));
}

void scheduleForward(const Packet &f) {
  uint32_t due = millis() + (uint32_t)random(FWD_DELAY_MIN, FWD_DELAY_MAX);
  for (uint8_t i = 0; i < MAX_PENDING_FWD; i++) {
    if (!pendingFwd[i].active) {
      pendingFwd[i].active = true;
      pendingFwd[i].dueMs = due;
      pendingFwd[i].f = f;
      return;
    }
  }
  uint8_t oldestIdx = 0;
  for (uint8_t i = 1; i < MAX_PENDING_FWD; i++) {
    if ((int32_t)(pendingFwd[i].dueMs - pendingFwd[oldestIdx].dueMs) < 0) {
      oldestIdx = i;
    }
  }
  pendingFwd[oldestIdx].active = true;
  pendingFwd[oldestIdx].dueMs = due;
  pendingFwd[oldestIdx].f = f;
}

void processPendingForwards() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < MAX_PENDING_FWD; i++) {
    if (pendingFwd[i].active && (int32_t)(now - pendingFwd[i].dueMs) >= 0) {
      Packet f = pendingFwd[i].f;
      pendingFwd[i].active = false;
      sendPacket(f);
      fwdCount++;
      Serial.printf("FWD,%lu,%u,%u,%u\n", millis(), f.type, f.src, f.id);
    }
  }
}

// ================= RECEIVE CALLBACK (runs in the Wi-Fi task: keep it tiny) =================
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  int8_t rssi = (info && info->rx_ctrl) ? info->rx_ctrl->rssi : 0;
  const uint8_t *mac = info ? info->src_addr : NULL;
#else
void onReceive(const uint8_t *mac, const uint8_t *data, int len) {
  int8_t rssi = 0;   // RSSI is not exposed by the 2.x callback
#endif
  if (!macAllowed(mac)) return;
  if (len != (int)sizeof(Packet)) return;
  RxItem it;
  memcpy(&it.p, data, sizeof(Packet));
  it.rssi = rssi;
  xQueueSend(rxQueue, &it, 0);
}

// ================= SENDING =================
uint32_t pingSent[128];
bool testMode = false;
uint16_t pingsSent = 0, pongsRecv = 0;
uint32_t lastPing = 0;

void logTx(const Packet &p) {
  txCount++;
  Serial.printf("TX,%lu,%u,%u\n", millis(), p.type, p.id);
}

void sendPing() {
  Packet p = makePacket(T_PING, PING_TARGET);
  pingSent[p.id % 128] = micros();
  sendPacket(p);
  logTx(p);
  pingsSent++;
}

void sendTelemetry() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  Packet p = makePacket(T_TELEM, CENTER_ID);
  p.tempX10 = isnan(t) ? -999 : (int16_t)(t * 10);
  p.hum = isnan(h) ? 255 : (uint8_t)h;
  sendPacket(p);
  logTx(p);
  nextTelem = millis() + TELEMETRY_MS + random(0, 2000);   // random offset so many rooms do not transmit together
}

// ================= ALERT SENDING WITH RETRIES =================
void sendAlertPacket() {
  Packet p = makePacket(T_ALERT, CENTER_ID);
  p.ref = alSeq;
  p.code = alCode;
  snprintf(p.text, sizeof(p.text), "%s", ROOM_LABEL);
  sendPacket(p);
  alTries++;
  alNextRetry = millis() + RETRY_MS + random(0, 500);
  Serial.printf("ALERT,%lu,%u,%u,%u\n", millis(), alCode, alSeq, alTries);
}

void startAlert(uint8_t code) {
  if ((alState == AL_SENDING || alState == AL_DELIVERED) && code == CODE_SAFE) {
    Serial.println("INFO,SAFE ignored while an alert is still pending");
    return;
  }
  if ((alState == AL_SENDING || alState == AL_DELIVERED) && code == alCode) {
    Serial.println("INFO,this alert is already on its way");
    return;
  }
  alCode = code;
  alSeq = ++alertCounter;
  alTries = 0;
  alStart = millis();
  alState = AL_SENDING;
  sendAlertPacket();
}

void alertTick() {
  uint32_t now = millis();
  if (pressed(b1)) startAlert(CODE_MED);
  if (pressed(b2)) startAlert(CODE_SUP);
  if (pressed(b3)) startAlert(CODE_SAFE);

  if (alState == AL_SENDING && now >= alNextRetry) {
    if (alTries >= MAX_RETRIES) {
      alState = AL_FAILED; alUntil = now + 5000;
      Serial.printf("FAILED,%lu,%u\n", now, alSeq);
    } else {
      sendAlertPacket();
    }
  }
  if ((alState == AL_ACKED || alState == AL_FAILED) && now > alUntil) {
    alState = AL_NONE;
    alCode = 0;
  }

  // LEDs: the colour of the pressed button shows the state of that alert
  uint8_t pin = (alCode == CODE_MED) ? PIN_LED_RED : (alCode == CODE_SUP) ? PIN_LED_YEL : PIN_LED_GRN;
  digitalWrite(PIN_LED_RED, LOW); digitalWrite(PIN_LED_YEL, LOW); digitalWrite(PIN_LED_GRN, LOW);
  if (alState == AL_SENDING) digitalWrite(pin, (now / 150) % 2);
  else if (alState == AL_DELIVERED) digitalWrite(pin, (now / 1000) % 2);
  else if (alState == AL_ACKED) digitalWrite(pin, HIGH);
  else if (alState == AL_FAILED) {
    bool on = (now / 200) % 2;
    digitalWrite(PIN_LED_RED, on); digitalWrite(PIN_LED_YEL, on); digitalWrite(PIN_LED_GRN, on);
  }
}

// ================= PACKET PROCESSING =================
void consume(const Packet &p) {
  switch (p.type) {
    case T_RCPT:                              // the center received our alert
      if (p.dst == NODE_ID && p.ref == alSeq && alState == AL_SENDING) {
        alState = AL_DELIVERED;
        Serial.printf("DELIVERED,%lu,%u,%lu,%u\n", millis(), alSeq, (unsigned long)(millis() - alStart), alTries);
      }
      break;
    case T_ACK:                               // the operator acknowledged: help is coming
      if (p.dst == NODE_ID && p.ref == alSeq && (alState == AL_SENDING || alState == AL_DELIVERED)) {
        if (alState == AL_SENDING)
          Serial.printf("DELIVERED,%lu,%u,%lu,%u\n", millis(), alSeq, (unsigned long)(millis() - alStart), alTries);
        alState = AL_ACKED;
        alUntil = millis() + 10000;
        Serial.printf("ACKED,%lu,%u,%lu\n", millis(), alSeq, (unsigned long)(millis() - alStart));
      }
      break;
    case T_PING:
      if (p.dst == NODE_ID) {                   // answer a ping addressed to this board
        Packet r = makePacket(T_PONG, p.src);
        r.ref = p.id;
        sendPacket(r);
        logTx(r);
      }
      break;
    case T_PONG:
      if (p.dst == NODE_ID) {
        uint32_t rtt = micros() - pingSent[p.ref % 128];
        pongsRecv++;
        Serial.printf("RTT,%lu,%u,%lu\n", millis(), p.ref, (unsigned long)rtt);
      }
      break;
  }
}

void handleRx(const RxItem &it) {
  Packet p = it.p;
  if (p.src < 1 || p.src > MAX_NODES) return;   // not one of our nodes
  if (p.src == NODE_ID) return;                 // my own packet came back
  if (!heardFromNeighbor(p.relay)) return;      // emulated "out of range"
  if (alreadySeen(p.src, p.id)) return;         // duplicate (flooding)
  markSeen(p.src, p.id);

  rxCount++;
  Serial.printf("RX,%lu,%u,%u,%u,%u,%u,%d\n", millis(), p.type, p.src, p.relay, p.id, p.hops, it.rssi);

  if (p.dst == 0 || p.dst == NODE_ID) consume(p);

  if (p.dst != NODE_ID && p.ttl > 1) {          // forward: flooding with TTL
    Packet f = p;
    f.ttl--;
    f.hops++;
    scheduleForward(f);
  }
}

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(PIN_BTN1, INPUT_PULLUP);
  pinMode(PIN_BTN2, INPUT_PULLUP);
  pinMode(PIN_BTN3, INPUT_PULLUP);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_LED_YEL, OUTPUT);
  pinMode(PIN_LED_GRN, OUTPUT);
  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    while (true) { digitalWrite(PIN_LED_RED, !digitalRead(PIN_LED_RED)); delay(500); }
  }
  esp_now_register_recv_cb(onReceive);

  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  esp_now_add_peer(&peer);

  rxQueue = xQueueCreate(16, sizeof(RxItem));
  randomSeed(esp_random());
  memset(pendingFwd, 0, sizeof(pendingFwd));
  alertCounter = (uint16_t)random(1, 60000);   // so a rebooted node never reuses an old alert number

  Serial.printf("# ECHO-Net FIELD  node %d  chip %s  MAC %s  EMULATE_LINE:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), EMULATE_LINE);
  sendTelemetry();
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  processPendingForwards();

  alertTick();
  if ((int32_t)(millis() - nextTelem) >= 0) sendTelemetry();

  // Serial commands for testing: p = start/stop a 100-ping test, and 1/2/3 = simulate a button press
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'p') {
      if (testMode) { testMode = false; Serial.println("TEST,STOP"); }
      else {
        testMode = true; pingsSent = 0; pongsRecv = 0;
        lastPing = millis() - PING_INTERVAL_MS;
        Serial.println("TEST,START");
      }
    }
    if (c >= '1' && c <= '3') startAlert(c - '0');
  }
  if (testMode && millis() - lastPing >= PING_INTERVAL_MS) {
    lastPing = millis();
    if (pingsSent < PING_COUNT) sendPing();
    else {
      testMode = false;
      Serial.printf("SUMMARY,%lu,%u,%u\n", millis(), pingsSent, pongsRecv);
    }
  }
}