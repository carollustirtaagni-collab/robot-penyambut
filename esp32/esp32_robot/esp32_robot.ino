// ESP32 robot: terima Packet via ESP-NOW dari esp32_kontrol, lalu
//   - Serial2 (GPIO16 RX, GPIO17 TX, 115200) -> STM32: "M <dpad> <maju> <rotasi>\n" tiap 20 ms
//   - Serial  (USB, 115200)                  -> Jetson: "PLAY <1..8>\n" (suara), "STOP\n" (R3), "VIDEO loop2\n" (L3)
// Failsafe: tidak ada paket > FAILSAFE_MS atau stik putus -> "M 0 0 0".
// Baris debug di USB diawali '#': player Jetson mengabaikan semua yang bukan PLAY/STOP.
// Board: esp32:esp32:esp32 (core esp32 3.x, BUKAN core Bluepad32).
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

static const uint8_t KONTROL_MAC[6] = {0x88, 0x57, 0x21, 0x8E, 0x4A, 0x8C};  // WiFi MAC esp32_kontrol (remote)
static const uint8_t CHANNEL = 11;          // harus sama di kedua ESP32; ganti kalau channel ini ramai di lokasi
                                            // (2026-11-28: ch 1 bentrok router "551" -> 17-40 paket/dtk)
static const uint32_t FAILSAFE_MS = 300;
static const uint32_t STM32_MS = 20;        // 50 Hz, sekaligus jadi heartbeat untuk STM32
static const int STM32_RX = 16, STM32_TX = 17;

struct __attribute__((packed)) Packet {  // SAMA PERSIS dengan esp32_kontrol
  uint8_t dpad;
  int8_t maju;
  int8_t rotasi;
  uint8_t visual;
  uint8_t seq;
  uint8_t online;
};
static_assert(sizeof(Packet) == 6, "Packet harus sama dengan esp32_kontrol");

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t lastRx = 0;
Packet rx = {};
uint32_t rxCount = 0;

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len != sizeof(Packet) || memcmp(info->src_addr, KONTROL_MAC, 6)) return;  // hanya dari esp32_kontrol
  portENTER_CRITICAL(&mux);
  memcpy(&rx, data, len);
  lastRx = millis();
  rxCount++;
  portEXIT_CRITICAL(&mux);
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, STM32_RX, STM32_TX);
  WiFi.mode(WIFI_STA);
  // Tanpa Long Range, harus sama di kontrol: LR makan waktu udara lama dan kalah berebut channel.
  esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
  esp_wifi_set_channel(CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("# ESP-NOW gagal init, restart");
    delay(1000);
    ESP.restart();
  }
  esp_now_register_recv_cb(onRecv);
  uint8_t m[6];
  esp_wifi_get_mac(WIFI_IF_STA, m);  // WiFi.macAddress() sometimes read 00:00:.. this early in boot
  Serial.printf("\n# ESP32 robot siap. MAC %02X:%02X:%02X:%02X:%02X:%02X, channel %u, menunggu esp32_kontrol\n",
                m[0], m[1], m[2], m[3], m[4], m[5], CHANNEL);
}

void loop() {
  static uint32_t lastSend = 0, lastStat = 0, lastCount = 0;
  static bool haveSeq = false, linkWasOk = false;
  static uint8_t lastSeq = 0;

  uint32_t now = millis();
  if (now - lastSend < STM32_MS) {
    delay(1);
    return;
  }
  lastSend = now;

  Packet p;
  uint32_t t, count;
  portENTER_CRITICAL(&mux);
  p = rx;
  t = lastRx;
  count = rxCount;
  portEXIT_CRITICAL(&mux);

  bool link = t && now - t <= FAILSAFE_MS;
  if (link != linkWasOk) {
    Serial.println(link ? "# link OK" : "# link HILANG -> failsafe M 0 0 0");
    linkWasOk = link;
  }

  if (link && p.online) {
    Serial2.printf("M %u %d %d\n", p.dpad, p.maju, p.rotasi);
  } else {
    Serial2.print("M 0 0 0\n");
  }

  if (link) {
    // paket pertama setelah boot hanya dicatat: jangan putar ulang tombol yang ditekan sebelum robot nyala
    if (haveSeq && p.seq != lastSeq) {
      if (p.visual >= 1 && p.visual <= 8) Serial.printf("PLAY %u\n", p.visual);  // suara, video tetap
      else if (p.visual == 9) Serial.print("STOP\n");                              // R3: video idle, suara mati
      else if (p.visual == 10) Serial.print("VIDEO loop2\n");                      // L3: video loop2, suara mati
    }
    lastSeq = p.seq;
    haveSeq = true;
  }

  if (now - lastStat >= 1000) {  // statistik untuk uji jarak
    Serial.printf("# %lu paket/dtk  dpad=%u maju=%d rotasi=%d online=%u\n", (unsigned long)(count - lastCount), p.dpad,
                  p.maju, p.rotasi, p.online);
    lastCount = count;
    lastStat = now;
  }
}
