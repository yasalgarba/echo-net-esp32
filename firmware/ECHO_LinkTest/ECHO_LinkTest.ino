/*
  ECHO-Net LinkTest  -  the SAME sketch goes on all three boards (center, relay, field).
  Purpose: find out whether the boards can hear each other at all, before blaming the ECHO-Net logic.
  Every board broadcasts a small hello twice a second and prints who it hears, with the sender's MAC address
  and signal strength. No allow-list, no relay emulation, no pins used: nothing to wire.

  How to use
    1. Upload this sketch to all three boards (Tools > Board: ESP32 Dev Module / ESP32S3 Dev Module / AI Thinker ESP32-CAM).
    2. Power all three, put them 1-3 metres apart, open the Serial Monitor (115200) of one of them.
    3. Every 2 seconds you get a table. You should see the other two boards listed with a rising count.
  Reading the result
    - Both other boards listed, count rising ........ the radio link is fine: the problem is in the ECHO-Net settings
                                                       (EMULATE_LINE, ALLOWED_MACS, NODE_ID, mixed old/new sketches).
    - Only one of them listed ....................... the missing board is off, resetting (weak power) or on another channel.
    - Nobody listed ................................. check power, the antenna (ESP32-CAM), distance, and the channel below.
    - A MAC shown that is not in your list ......... copy the real MAC into ALLOWED_MACS in the ECHO-Net sketches.
  Works with the ESP32 Arduino core 2.x and 3.x. No libraries needed.
*/
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#define WIFI_CHANNEL 1          // must be the same as WIFI_CHANNEL in the ECHO-Net sketches
#define SEND_MS      500
#define MAX_SENDERS  6

struct __attribute__((packed)) Hello { char tag[6]; uint16_t n; uint32_t ms; };
struct Sender { bool used; uint8_t mac[6]; uint32_t count, lastMs; int rssi; };

const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t KNOWN[][6] = {
  {0xec, 0xe3, 0x34, 0x1b, 0x28, 0x18},   // center  (ESP32 Dev)
  {0xfc, 0xe8, 0xc0, 0xa1, 0xf3, 0x04},   // relay   (ESP32-CAM)
  {0x80, 0xb5, 0x4e, 0xc5, 0xdd, 0x10},   // field   (ESP32-S3)
};
const char *KNOWN_NAME[] = {"center", "relay (ESP32-CAM)", "field (ESP32-S3)"};

Sender senders[MAX_SENDERS];
volatile uint32_t rxAll = 0, rxOther = 0;
uint16_t txN = 0;
uint32_t lastSend = 0, lastPrint = 0;
uint8_t myMac[6];

const char *nameOf(const uint8_t *mac) {
  for (int i = 0; i < 3; i++) if (memcmp(mac, KNOWN[i], 6) == 0) return KNOWN_NAME[i];
  return "UNKNOWN - not in your list";
}

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  const uint8_t *mac = info ? info->src_addr : NULL;
  int rssi = (info && info->rx_ctrl) ? info->rx_ctrl->rssi : 0;
#else
void onReceive(const uint8_t *mac, const uint8_t *data, int len) {
  int rssi = 0;                  // RSSI is only available on core 3.x
#endif
  rxAll++;
  if (!mac || len != (int)sizeof(Hello) || memcmp(data, "ECHOLT", 6) != 0) { rxOther++; return; }
  for (int i = 0; i < MAX_SENDERS; i++) {
    if (senders[i].used && memcmp(senders[i].mac, mac, 6) == 0) { senders[i].count++; senders[i].lastMs = millis(); senders[i].rssi = rssi; return; }
  }
  for (int i = 0; i < MAX_SENDERS; i++) {
    if (!senders[i].used) { senders[i].used = true; memcpy(senders[i].mac, mac, 6); senders[i].count = 1; senders[i].lastMs = millis(); senders[i].rssi = rssi; return; }
  }
}

void setup() {
  Serial.begin(115200);
  delay(400);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_err_t chErr = esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_get_mac(WIFI_IF_STA, myMac);
  if (esp_now_init() != ESP_OK) { Serial.println("ESP-NOW init FAILED - restarting"); delay(500); ESP.restart(); }
  esp_now_register_recv_cb(onReceive);
  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  esp_err_t peerErr = esp_now_add_peer(&peer);
  Serial.printf("\n# ECHO-Net LinkTest  chip %s  channel %d (set: %s)  add-peer: %s\n", ESP.getChipModel(), WIFI_CHANNEL,
                chErr == ESP_OK ? "ok" : "FAILED", peerErr == ESP_OK ? "ok" : "FAILED");
  Serial.printf("# My MAC: %02X:%02X:%02X:%02X:%02X:%02X  = %s\n", myMac[0], myMac[1], myMac[2], myMac[3], myMac[4], myMac[5], nameOf(myMac));
}

void loop() {
  uint32_t now = millis();
  if (now - lastSend >= SEND_MS) {
    lastSend = now;
    Hello h;
    memcpy(h.tag, "ECHOLT", 6);
    h.n = ++txN;
    h.ms = now;
    esp_now_send(BCAST, (const uint8_t *)&h, sizeof(h));
  }
  if (now - lastPrint >= 2000) {
    lastPrint = now;
    Serial.printf("--- t=%lus  sent %u  heard-anything %lu ---\n", (unsigned long)(now / 1000), txN, (unsigned long)rxAll);
    int n = 0;
    for (int i = 0; i < MAX_SENDERS; i++) {
      if (!senders[i].used) continue;
      n++;
      Serial.printf("  heard %02X:%02X:%02X:%02X:%02X:%02X  %-28s count %lu  rssi %d dBm  last %.1fs ago\n",
                    senders[i].mac[0], senders[i].mac[1], senders[i].mac[2], senders[i].mac[3], senders[i].mac[4], senders[i].mac[5],
                    nameOf(senders[i].mac), (unsigned long)senders[i].count, senders[i].rssi, (now - senders[i].lastMs) / 1000.0);
    }
    if (n == 0 && now > 6000) Serial.println("  nobody heard yet: check power, distance (1-3 m), antenna, and that all boards run this sketch");
  }
  delay(2);
}
