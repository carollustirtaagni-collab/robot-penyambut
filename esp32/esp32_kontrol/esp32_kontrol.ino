// ESP32 kontrol (dibawa operator): PS4 controller -> Packet -> ESP-NOW (Long Range) ke esp32_robot tiap 20 ms.
// Perubahan Packet juga dicetak ke Serial Monitor (115200), plus statistik kirim tiap detik.
// Board: esp32-bluepad32:esp32:esp32 (core Bluepad32, BUKAN esp32:esp32).
// Pairing pertama: tahan SHARE + PS di stik sampai lampu berkedip cepat.
#include <Bluepad32.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <uni.h>

static const char *PS4_MAC = "8C:41:F2:83:74:41";  // hanya stik ini yang boleh konek (2026-11-27; dulu BD:4D:DF:9D:66:E5)
static const uint8_t ROBOT_MAC[6] = {0x68, 0x25, 0xDD, 0xE7, 0xE1, 0x04};  // WiFi MAC esp32_robot (DevKitC V4)
static const uint8_t CHANNEL = 11;                  // harus sama dengan esp32_robot (2026-11-28: ch 1 bentrok router "551")
static const int DEADZONE = 40;                     // dari 512; naikkan kalau robot merayap saat stik dilepas
static const uint32_t PRINT_MS = 50;                // maks 20 baris/detik di Serial Monitor
static const uint32_t SEND_MS = 20;                 // 50 paket/detik

struct __attribute__((packed)) Packet {
  uint8_t dpad;    // bit DPAD_UP/DOWN/RIGHT/LEFT dari Bluepad32
  int8_t maju;     // -100..100, joystick kiri Y (dorong ke depan = +)
  int8_t rotasi;   // -100..100, joystick kanan X (kanan = +)
  uint8_t visual;  // 1..10 tombol visual terakhir (lihat VISUAL_BTN), 0 = belum ada
  uint8_t seq;     // +1 tiap tombol visual ditekan; penerima memicu saat seq berubah,
                   // jadi paket hilang tidak membuat visual hilang/terpicu dua kali
  uint8_t online;  // 1 = stik terhubung
};
static_assert(sizeof(Packet) == 6, "Packet harus sama dengan esp32_robot");

volatile uint32_t sentOk = 0, sentFail = 0;
volatile bool inFlight = false;  // paket sebelumnya belum selesai (ACK/gagal)
void onSent(const uint8_t *, esp_now_send_status_t s) {  // ACK dari robot = paket sampai
  if (s == ESP_NOW_SEND_SUCCESS) sentOk++;
  else sentFail++;
  inFlight = false;
}

// tombol -> visual 1..10 (index + 1). Bluepad32 di PS4: A=Silang, B=Bulat, X=Kotak, Y=Segitiga,
// SHOULDER=R1/L1, TRIGGER=R2/L2, THUMB=klik stik R3/L3. Robot: 1..8 = suara, 9 = video idle (failsafe), 10 = video loop2.
static const int N_VISUAL = 10;
static const uint16_t VISUAL_BTN[N_VISUAL] = {BUTTON_A,          BUTTON_X,         BUTTON_Y,          BUTTON_B,
                                              BUTTON_SHOULDER_R, BUTTON_TRIGGER_R, BUTTON_SHOULDER_L, BUTTON_TRIGGER_L,
                                              BUTTON_THUMB_R,    BUTTON_THUMB_L};
static const char *VISUAL_NAME[N_VISUAL] = {"SILANG", "KOTAK", "SEGITIGA", "BULAT", "R1",
                                            "R2",     "L1",    "L2",       "R3",    "L3"};

ControllerPtr ps4 = nullptr;
Packet pkt = {}, shown = {};
uint16_t prevButtons = 0;
uint32_t lastPrint = 0;

int8_t axis(int32_t v) {  // -512..511 -> -100..100, dengan deadzone
  if (abs(v) <= DEADZONE) return 0;
  int32_t m = map(min(abs(v), (int32_t)511), DEADZONE, 511, 1, 100);
  return v > 0 ? m : -m;
}

void neutral() {  // stik putus = semua gerak nol (failsafe)
  pkt.dpad = 0;
  pkt.maju = pkt.rotasi = 0;
  pkt.online = 0;
  prevButtons = 0;
}

void onConnected(ControllerPtr c) {
  if (ps4) {  // sudah ada satu stik
    c->disconnect();
    return;
  }
  ControllerProperties props = c->getProperties();  // by value: keep a copy, don't point into the temporary
  const uint8_t *a = props.btaddr;
  char mac[18];
  snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
  if (strcasecmp(mac, PS4_MAC)) {  // second check besides the Bluepad32 allowlist
    Serial.printf("Stik %s DITOLAK (bukan %s)\n", mac, PS4_MAC);
    c->disconnect();
    return;
  }
  ps4 = c;
  Serial.printf("PS4 terhubung: %s  MAC %s\n", c->getModelName().c_str(), mac);
  c->setColorLED(0, 0, 255);
  pkt.online = 1;
}

void onDisconnected(ControllerPtr c) {
  if (c != ps4) return;
  ps4 = nullptr;
  neutral();
  Serial.println("PS4 terputus -> netral");
}

String dpadName(uint8_t d) {
  String s;
  if (d & DPAD_UP) s += "ATAS ";
  if (d & DPAD_DOWN) s += "BAWAH ";
  if (d & DPAD_LEFT) s += "KIRI ";
  if (d & DPAD_RIGHT) s += "KANAN ";
  return s.length() ? s : "-";
}

void setup() {
  Serial.begin(115200);
  BP32.setup(&onConnected, &onDisconnected);
  BP32.enableVirtualDevice(false);  // touchpad PS4 tidak dipakai sebagai mouse

  bd_addr_t addr;
  sscanf_bd_addr(PS4_MAC, addr);
  uni_bt_allowlist_remove_all();    // allowlist tersimpan di NVS: buang stik lama saat PS4_MAC diganti
  uni_bt_allowlist_add_addr(addr);
  uni_bt_allowlist_set_enabled(true);

  WiFi.mode(WIFI_STA);
  // Tanpa Long Range: LR (rate rendah) makan waktu udara lama dan kalah berebut channel. Jarak antar-ESP dekat.
  esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
  esp_wifi_set_channel(CHANNEL, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW gagal init, restart");
    delay(1000);
    ESP.restart();
  }
  esp_now_register_send_cb(onSent);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, ROBOT_MAC, 6);
  peer.channel = CHANNEL;
  peer.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&peer);

  const uint8_t *me = BP32.localBdAddress();
  Serial.printf("\nESP32 kontrol siap. BT %02X:%02X:%02X:%02X:%02X:%02X, WiFi %s, hanya menerima stik %s\n",
                me[0], me[1], me[2], me[3], me[4], me[5], WiFi.macAddress().c_str(), PS4_MAC);
}

void loop() {
  if (BP32.update() && ps4 && ps4->isConnected() && ps4->hasData()) {
    pkt.dpad = ps4->dpad();
    pkt.maju = -axis(ps4->axisY());  // Bluepad32: atas = negatif
    pkt.rotasi = axis(ps4->axisRX());

    uint16_t b = ps4->buttons();
    uint16_t pressed = b & ~prevButtons;
    prevButtons = b;
    for (int i = 0; i < N_VISUAL; i++) {
      if (pressed & VISUAL_BTN[i]) {
        pkt.visual = i + 1;
        pkt.seq++;
        Serial.printf(">> VISUAL %d (%s) seq=%u\n", i + 1, VISUAL_NAME[i], pkt.seq);
      }
    }
  }

  if (memcmp(&pkt, &shown, sizeof pkt) && millis() - lastPrint >= PRINT_MS) {
    Serial.printf("dpad=%-12s maju=%+4d  rotasi=%+4d  visual=%u seq=%u\n", dpadName(pkt.dpad).c_str(), pkt.maju,
                  pkt.rotasi, pkt.visual, pkt.seq);
    shown = pkt;
    lastPrint = millis();
  }

  static uint32_t lastSend = 0, lastStat = 0;
  // Channel ramai (ruangan penuh orang): jangan antrekan paket. Kirim hanya saat paket sebelumnya selesai,
  // jadi yang sampai selalu keadaan stik terbaru, bukan antrean paket basi. 100 ms = pengaman kalau callback hilang.
  if (millis() - lastSend >= SEND_MS && (!inFlight || millis() - lastSend >= 100)) {
    lastSend = millis();
    inFlight = esp_now_send(ROBOT_MAC, (const uint8_t *)&pkt, sizeof pkt) == ESP_OK;
  }
  if (millis() - lastStat >= 1000) {  // uji jarak: gagal tinggi = robot di luar jangkauan / mati
    lastStat = millis();
    Serial.printf("ESP-NOW: %lu ok, %lu gagal /dtk\n", (unsigned long)sentOk, (unsigned long)sentFail);
    sentOk = sentFail = 0;
  }
  delay(1);  // beri waktu task lain/watchdog
}
