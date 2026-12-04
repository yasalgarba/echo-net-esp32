/*
  ECHO-Net  -  RELAY node   (between the field and the center: school roof, pole, corridor)
  Board: ESP32S3 Dev Module      MAC 80:B5:4E:C5:DD:10        Node ID: 2

  What it does: only forwards packets (hop-bounded flooding with duplicate suppression). No sensors, no buttons.
  It uses NO pins by default, which matters on the ESP32-S3: GPIO22-25 do not exist and GPIO26-32 (and 33-37 on
  octal-PSRAM boards) are connected to the flash/PSRAM chips.
  Optional: set RELAY_LEDS to 1 and wire yellow LED = GPIO5 (flashes when forwarding) and
            green LED = GPIO6 (flashes when receiving), each via a 220R resistor to GND.
  Arduino IDE: Tools > Board > ESP32S3 Dev Module. Match the PSRAM setting to your module (e.g. N8R8 / N16R8).
               If the Serial Monitor stays empty, use the other USB port or set "USB CDC On Boot" to Enabled.
  No extra libraries needed. ESP32 Arduino core 2.x (2.0.5+) or 3.x. Serial Monitor: 115200 baud.
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// ================= THIS BOARD =================
#define NODE_ID          2          // unique number 2..16 (not 1: that is the center)
#define RELAY_LEDS       0          // 1 = activity LEDs are wired (see the note above)
#define PIN_LED_YEL      5          // ESP32-S3 safe pins
#define PIN_LED_GRN      6

// ================= NETWORK SETTINGS (identical in all 3 sketches) =================
#define CENTER_ID        1          // the center is always node 1
#define MAX_NODES        16
#define WIFI_CHANNEL     1
#define START_TTL        4          // hop limit of a new packet
#define FWD_DELAY_MIN    5          // random wait before forwarding (ms)
#define FWD_DELAY_MAX    30
#define EMULATE_LINE     1          // bench test only: 1 = pretend ids 1-2-3 form a line (nodes 1 and 3 ignore
                                    // each other, so every message needs 2 hops). Same value on all 3 boards!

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
  bool active = false;
  uint32_t dueMs = 0;
  Packet f;
};

// ================= GLOBALS =================
const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
QueueHandle_t rxQueue;

struct SeenKey { uint8_t src; uint16_t id; };
SeenKey seen[64];
uint8_t seenIdx = 0;

uint32_t rxCount = 0, txCount = 0, fwdCount = 0;
uint32_t ledGrnUntil = 0, ledYelUntil = 0;

#define MAX_PENDING_FWD 16
PendingFwd pendingFwd[MAX_PENDING_FWD];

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

void sendPacket(Packet &p) {
  p.relay = NODE_ID;
  esp_now_send(BCAST, (uint8_t*)&p, sizeof(p));
}

void scheduleForward(const Packet &f) {
  uint32_t waitMs = (uint32_t)random(FWD_DELAY_MIN, FWD_DELAY_MAX);
  uint32_t due = millis() + waitMs;
  for (uint8_t i = 0; i < MAX_PENDING_FWD; i++) {
    if (!pendingFwd[i].active) {
      pendingFwd[i].active = true;
      pendingFwd[i].dueMs = due;
      pendingFwd[i].f = f;
      return;
    }
  }
  // Buffer full: overwrite the entry that is due earliest so the packet isn't dropped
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
      ledYelUntil = millis() + 80;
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

// ================= FORWARDING =================
void handleRx(const RxItem &it) {
  Packet p = it.p;
  if (p.src < 1 || p.src > MAX_NODES) return;   // not one of our nodes
  if (p.src == NODE_ID) return;
  if (!heardFromNeighbor(p.relay)) return;      // emulated "out of range"
  if (alreadySeen(p.src, p.id)) return;         // duplicate (flooding)
  markSeen(p.src, p.id);

  rxCount++;
  ledGrnUntil = millis() + 80;
  Serial.printf("RX,%lu,%u,%u,%u,%u,%u,%d\n", millis(), p.type, p.src, p.relay, p.id, p.hops, it.rssi);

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
#if RELAY_LEDS
  pinMode(PIN_LED_YEL, OUTPUT);
  pinMode(PIN_LED_GRN, OUTPUT);
#endif

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    while (true) {  delay(500); }
  }
  esp_now_register_recv_cb(onReceive);

  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("ESP-NOW add peer failed");
  }

  rxQueue = xQueueCreate(16, sizeof(RxItem));
  randomSeed(esp_random());
  for (uint8_t i = 0; i < MAX_PENDING_FWD; i++) pendingFwd[i].active = false;

  Serial.printf("# ECHO-Net RELAY  node %d  chip %s  MAC %s  EMULATE_LINE:%d\n", NODE_ID,
                ESP.getChipModel(), WiFi.macAddress().c_str(), EMULATE_LINE);
}

void loop() {
  RxItem it;
  while (xQueueReceive(rxQueue, &it, 0) == pdTRUE) handleRx(it);
  processPendingForwards();
#if RELAY_LEDS
  digitalWrite(PIN_LED_GRN, millis() < ledGrnUntil);
  digitalWrite(PIN_LED_YEL, millis() < ledYelUntil);
#endif

  static uint32_t lastStat = 0;                 // a status line every 10 s so you can see it is alive
  if (millis() - lastStat >= 10000) {
    lastStat = millis();
    Serial.printf("STAT,%lu,rx,%lu,fwd,%lu\n", millis(), (unsigned long)rxCount, (unsigned long)fwdCount);
  }
}