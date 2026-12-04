/*
  ECHO-Net  -  CENTER node   (help center / nurse station)
  Board: ESP32 Dev Module        MAC EC:E3:34:1B:28:18        Node ID: 1

  What it does: receives alerts and temperatures, sounds a latched alarm, shows the room on the OLED,
  confirms every alert with an automatic receipt, and lets the operator ACKNOWLEDGE, CLEAR or SILENCE.
  Wiring:  OLED SDA=GPIO21 SCL=GPIO22 | buzzer=GPIO25 | LEDs red=26 yellow=33 green=32 (each via 220R)
           buttons to GND: ACK=GPIO13  CLEAR=GPIO14  SILENCE=GPIO18
  Libraries (Library Manager): Adafruit SSD1306, Adafruit GFX Library.  ESP32 Arduino core 2.x or 3.x.
  Serial Monitor: 115200 baud. Type  p  to start/stop a 100-ping test towards the field node (ID 3).
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ================= THIS BOARD =================
#define NODE_ID          1          // center = 1 (do not change)
#define OFFLINE_MS       35000      // flag a room OFFLINE if it was silent this long
#define PING_TARGET      3          // field node id used by the ping test
#define PING_INTERVAL_MS 2000
#define PING_COUNT       100
#define BUZZ_ACTIVE_HIGH 1          // set to 0 if your buzzer module sounds when the pin is LOW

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
#define PIN_SDA     21   // OLED
#define PIN_SCL     22
#define PIN_BTN1    13   // ACK
#define PIN_BTN2    14   // CLEAR
#define PIN_BTN3    18   // SILENCE
#define PIN_BUZZ    25   // active buzzer
#define PIN_LED_RED 26
#define PIN_LED_YEL 33
#define PIN_LED_GRN 32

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

// One record per room
struct Room {
  uint8_t  code, status;    // status: 0 none, 1 pending (not acknowledged), 2 acknowledged
  uint16_t seq;
  uint32_t since;
  uint8_t  hops;
  float    temp;
  uint8_t  hum;
  uint32_t seen;
  bool     offline;
};

// ================= GLOBALS =================
Adafruit_SSD1306 display(128, 64, &Wire, -1);
bool hasOLED = false;

const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
QueueHandle_t rxQueue;

struct SeenKey { uint8_t src; uint16_t id; };
SeenKey seen[64];
uint8_t seenIdx = 0;

uint32_t rxCount = 0, txCount = 0, fwdCount = 0;

Room room[MAX_NODES + 1];
uint32_t muteUntil = 0, chirpUntil = 0, safeUntil = 0, lastOfflineCheck = 0, lastDraw = 0;

#define MAX_PENDING_FWD 16
PendingFwd pendingFwd[MAX_PENDING_FWD];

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
void buzz(bool on) { digitalWrite(PIN_BUZZ, (on == BUZZ_ACTIVE_HIGH) ? HIGH : LOW); }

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

const char* codeName(uint8_t c) {
  if (c == CODE_MED) return "MED";
  if (c == CODE_SUP) return "SUP";
  if (c == CODE_SAFE) return "SAFE";
  return "?";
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

void sendToRoom(uint8_t type, uint8_t roomId, uint16_t ref) {
  Packet p = makePacket(type, roomId);
  p.ref = ref;
  sendPacket(p);
  logTx(p);
}

// ================= ALERT LIST =================
int countStatus(uint8_t st) {
  int n = 0;
  for (int r = 1; r <= MAX_NODES; r++) if (room[r].status == st) n++;
  return n;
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

void handleAlert(const Packet &p) {
  if (p.code < CODE_MED || p.code > CODE_SAFE) return;
  Room &R = room[p.src];
  if (p.code == CODE_SAFE) {              // check-in: confirm at once, nothing is latched
    safeUntil = millis() + 3000;
    chirpUntil = millis() + 60;
    Serial.printf("ALERTRX,%lu,%u,%u,%u,%u,%s\n", millis(), p.src, p.code, p.ref, p.hops, p.text);
    sendToRoom(T_RCPT, p.src, p.ref);
    sendToRoom(T_ACK, p.src, p.ref);
    return;
  }
  bool retry = (R.status != 0 && R.seq == p.ref && R.code == p.code);
  if (!retry) {                           // a new alert
    R.code = p.code; R.seq = p.ref; R.status = 1; R.since = millis(); R.hops = p.hops;
    Serial.printf("ALERTRX,%lu,%u,%u,%u,%u,%s\n", millis(), p.src, p.code, p.ref, p.hops, p.text);
  }
  sendToRoom(T_RCPT, p.src, p.ref);       // automatic delivery receipt (the field node stops retrying)
  if (R.status == 2) sendToRoom(T_ACK, p.src, p.ref);   // repeat of an alert that was already acknowledged
}

// ================= OUTPUTS =================
void updateAlarmOutputs() {
  bool pendMed = false, pendSup = false, anyMed = false, anySup = false;
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].status == 0) continue;
    if (room[r].code == CODE_MED) { anyMed = true; if (room[r].status == 1) pendMed = true; }
    if (room[r].code == CODE_SUP) { anySup = true; if (room[r].status == 1) pendSup = true; }
  }
  uint32_t now = millis();
  // LEDs: solid = pending (not acknowledged), slow blink = acknowledged but not cleared
  digitalWrite(PIN_LED_RED, pendMed ? HIGH : (anyMed ? (now / 500) % 2 : LOW));
  digitalWrite(PIN_LED_YEL, pendSup ? HIGH : (anySup ? (now / 500) % 2 : LOW));
  digitalWrite(PIN_LED_GRN, now < safeUntil ? HIGH : ((now % 2000) < 80));     // heartbeat / safe check-in

  // buzzer: keeps sounding until the alert is acknowledged (or silenced for 30 s)
  bool on = false;
  if (now >= muteUntil) {
    if (pendMed) on = (now % 500) < 300;
    else if (pendSup) { uint32_t m = now % 4000; on = (m < 80) || (m >= 200 && m < 280); }
  }
  if (now < chirpUntil) on = true;
  buzz(on);
}

void checkOffline() {
  uint32_t now = millis();
  for (int r = 1; r <= MAX_NODES; r++) {
    if (room[r].seen == 0) continue;
    bool off = (now - room[r].seen > OFFLINE_MS);
    if (off && !room[r].offline) {
      chirpUntil = now + 300;
      Serial.printf("OFFLINE,%lu,%d\n", now, r);
    }
    room[r].offline = off;
  }
}

void operatorButtons() {
  uint32_t now = millis();
  if (pressed(b1)) {                      // ACK: most urgent pending alert
    int r = pickPending();
    if (r) {
      sendToRoom(T_ACK, r, room[r].seq);
      room[r].status = 2;
      Serial.printf("ACKTX,%lu,%d,%u\n", now, r, room[r].seq);
    }
  }
  if (pressed(b2)) {                      // CLEAR: remove the oldest acknowledged alert
    int r = pickOldestAcked();
    if (r) {
      room[r].status = 0;
      room[r].code = 0;
      room[r].seq = 0;
      Serial.printf("CLEARED,%lu,%d\n", now, r);
    }
  }
  if (pressed(b3)) {                      // SILENCE: toggle a 30 s mute (LEDs stay on)
    muteUntil = (now < muteUntil) ? 0 : now + 30000;
  }
}

void drawScreen() {
  if (!hasOLED) return;
  char b[32];
  uint32_t now = millis();
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  snprintf(b, sizeof(b), "CMD P:%d A:%d%s", countStatus(1), countStatus(2), now < muteUntil ? " MUTE" : "");
  display.print(b);

  int top = pickPending();
  int ackTop = pickOldestAcked();
  display.setTextSize(2);
  display.setCursor(0, 10);
  if (top) snprintf(b, sizeof(b), "HELP RM%d %s", top, codeName(room[top].code));
  else if (now < safeUntil) snprintf(b, sizeof(b), "SAFE IN");
  else if (ackTop) snprintf(b, sizeof(b), "ACK RM%d %s", ackTop, codeName(room[ackTop].code));
  else snprintf(b, sizeof(b), "ECHO-NET");
  display.print(b);

  display.setTextSize(1);
  display.setCursor(0, 28);
  if (top) snprintf(b, sizeof(b), "via relay %uh %lus",
                    room[top].hops, (unsigned long)((now - room[top].since) / 1000));
  else if (ackTop) snprintf(b, sizeof(b), "help sent RM%d %uh", ackTop, room[ackTop].hops);
  else snprintf(b, sizeof(b), "mesh ready | off-grid");
  display.print(b);

  int shown = 0;
  for (int r = 1; r <= MAX_NODES && shown < 2; r++) {
    if (r == top || room[r].status == 0) continue;
    snprintf(b, sizeof(b), "RM%d %s %s %uh %lus", r, codeName(room[r].code),
             room[r].status == 1 ? "PEND" : "ACK", room[r].hops,
             (unsigned long)((now - room[r].since) / 1000));
    display.setCursor(0, 37 + shown * 9);
    display.print(b);
    shown++;
  }

  display.setCursor(0, 55);
  int off = 0, p = 0;
  b[0] = 0;
  for (int r = 1; r <= MAX_NODES; r++) {
    if (!room[r].offline) continue;
    if (off == 0) p += snprintf(b + p, sizeof(b) - p, "OFFLINE:");
    if (p < 24) p += snprintf(b + p, sizeof(b) - p, " %d", r);
    off++;
  }
  if (off == 0) {                         // otherwise rotate through the latest temperatures
    int k = (now / 3000) % MAX_NODES, found = 0;
    for (int i = 0; i < MAX_NODES; i++) {
      int r = 1 + (k + i) % MAX_NODES;
      if (room[r].seen == 0 || room[r].hum == 0) continue;
      if (isnan(room[r].temp)) snprintf(b, sizeof(b), "RM%d --", r);
      else snprintf(b, sizeof(b), "RM%d %.1fC %d%% %lus", r, room[r].temp, room[r].hum,
                    (unsigned long)((now - room[r].seen) / 1000));
      found = 1;
      break;
    }
    if (!found) snprintf(b, sizeof(b), "listening via relay...");
  }
  display.print(b);
  display.display();
}

// ================= PACKET PROCESSING =================
void consume(const Packet &p) {
  switch (p.type) {
    case T_TELEM: {
      Room &R = room[p.src];
      R.temp = (p.tempX10 == -999) ? NAN : p.tempX10 / 10.0f;
      R.hum = p.hum;
      break;
    }
    case T_ALERT:
      handleAlert(p);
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
  room[p.src].seen = millis() | 1;              // any packet proves the room is alive
  room[p.src].offline = false;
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
  pinMode(PIN_BUZZ, OUTPUT);
  buzz(false);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_LED_YEL, OUTPUT);
  pinMode(PIN_LED_GRN, OUTPUT);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  hasOLED = display.begin(SSD1306_SWITCHCAPVCC, 0x3C);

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
  memset(room, 0, sizeof(room));
  for (int r = 0; r <= MAX_NODES; r++) room[r].temp = NAN;

  Serial.printf("# ECHO-Net CENTER  node %d  chip %s  MAC %s  OLED:%d  EMULATE_LINE:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), hasOLED, EMULATE_LINE);
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  processPendingForwards();

  operatorButtons();
  if (millis() - lastOfflineCheck > 1000) { lastOfflineCheck = millis(); checkOffline(); }
  updateAlarmOutputs();

  // Serial commands for testing: p = start/stop a 100-ping test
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
  }
  if (testMode && millis() - lastPing >= PING_INTERVAL_MS) {
    lastPing = millis();
    if (pingsSent < PING_COUNT) sendPing();
    else {
      testMode = false;
      Serial.printf("SUMMARY,%lu,%u,%u\n", millis(), pingsSent, pongsRecv);
    }
  }

  if (millis() - lastDraw > 400) { lastDraw = millis(); drawScreen(); }
}