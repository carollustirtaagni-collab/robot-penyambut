# Protokol Komunikasi — Robot Penyambut

Status: sudah diuji end-to-end 2026-11-20 (stik PS4 → ESP32 kontrol → ESP32 robot → Jetson).
Sisi STM32: `stm32/stm32_receiver/stm32_receiver.ino` (omni 4 roda, sudah membaca format di bagian 1;
belum diuji di robot). Konversi di STM32: Y = maju × 100%, Z (putar) = rotasi × 60%, D-pad = 40 PWM
(atas/bawah = maju/mundur, kanan/kiri = geser), menimpa stik pada sumbunya.

```
Stik PS4 ──Bluetooth──> ESP32 KONTROL ──ESP-NOW──> ESP32 ROBOT ──UART (Serial2)──> STM32 (aktuator)
                                                        └──────USB serial──────> Jetson Nano (video+suara)
```

| Board | Sketch | MAC WiFi |
|---|---|---|
| ESP32 kontrol (dibawa operator) | `esp32_kontrol/esp32_kontrol.ino` | `88:57:21:8E:4A:8C` |
| ESP32 robot (DevKitC V4) | `esp32_robot/esp32_robot.ino` | `68:25:DD:E7:E1:04` |

---

## 1. ESP32 robot → STM32 (UART)  ← yang perlu diprogram di STM32

### Sambungan
| ESP32 robot | STM32 |
|---|---|
| GPIO17 (TX2) | RX UART STM32 |
| GPIO16 (RX2) | TX UART STM32 (opsional, saat ini ESP32 tidak membaca apa pun dari STM32) |
| GND | GND (**wajib**) |

Level 3,3 V di kedua sisi, tanpa level shifter.

### Format
- **115200 baud, 8N1**, teks ASCII.
- **Satu baris setiap 20 ms (50 Hz)**, dikirim terus-menerus walaupun nilainya tidak berubah.
- Akhir baris: `\n` (LF saja). Penerima sebaiknya juga mengabaikan `\r` kalau ada.

```
M <dpad> <maju> <rotasi>\n
```

| Field | Range | Arti |
|---|---|---|
| `M` | huruf tetap | Penanda perintah gerak |
| `dpad` | 0..15 (bitmask) | `1` = atas, `2` = bawah, `4` = kanan, `8` = kiri. Bisa digabung: `5` = atas+kanan, `6` = bawah+kanan |
| `maju` | -100..100 | Joystick kiri sumbu Y. **+ = maju**, − = mundur, 0 = diam (deadzone sudah diterapkan di ESP32) |
| `rotasi` | -100..100 | Joystick kanan sumbu X. **+ = putar kanan**, − = putar kiri, 0 = diam |

### Contoh
```
M 0 0 0        diam / failsafe
M 0 100 0      maju penuh
M 0 -50 0      mundur 50%
M 0 0 -30      putar kiri 30%
M 0 60 25      maju 60% sambil belok kanan 25%
M 1 0 0        D-pad atas ditekan
M 6 0 0        D-pad bawah + kanan ditekan
```

### Failsafe (sudah di ESP32)
ESP32 robot mengirim `M 0 0 0` kalau:
- tidak ada paket dari ESP32 kontrol selama **> 300 ms** (sinyal hilang / kontrol mati), atau
- stik PS4 terputus dari ESP32 kontrol.

**Wajib juga di STM32:** kalau **tidak ada baris valid selama > 300 ms**, hentikan semua aktuator.
Ini melindungi kasus ESP32 robot mati/kabel lepas, yang tidak bisa ditangani ESP32 sendiri.

### Fungsi D-pad
Belum ditentukan. Data sudah dikirim, STM32 bebas memakainya (misalnya gerak kepala/tangan atau gerak pelan per langkah).

### Contoh parser (C, STM32 HAL / Arduino)
```c
// Panggil untuk setiap byte yang diterima dari UART.
// Mengembalikan 1 saat satu baris "M ..." lengkap dan valid.
static char line[32];
static uint8_t len = 0;
int8_t maju = 0, rotasi = 0;
uint8_t dpad = 0;
uint32_t last_ok_ms = 0;

int feed_byte(char c) {
    if (c == '\r') return 0;
    if (c != '\n') {
        if (len < sizeof(line) - 1) line[len++] = c;
        else len = 0;                       // baris kepanjangan = sampah, buang
        return 0;
    }
    line[len] = '\0';
    len = 0;
    int d, m, r;
    if (sscanf(line, "M %d %d %d", &d, &m, &r) != 3) return 0;
    if (d < 0 || d > 15 || m < -100 || m > 100 || r < -100 || r > 100) return 0;
    dpad = d; maju = m; rotasi = r;
    last_ok_ms = HAL_GetTick();             // Arduino: millis()
    return 1;
}

// Di loop utama:
// if (HAL_GetTick() - last_ok_ms > 300) { stop semua motor; }
```

---

## 2. ESP32 robot → Jetson Nano (USB serial)

- USB (chip CP2102) → di Jetson muncul sebagai `/dev/ttyUSB0`.
- **115200 baud, 8N1**, teks ASCII, satu baris per perintah.

| Baris | Tombol | Aksi di Jetson |
|---|---|---|
| `PLAY 1` | ✕ Silang | putar suara `~/media/suara/1.*` |
| `PLAY 2` | □ Kotak | suara 2 |
| `PLAY 3` | △ Segitiga | suara 3 |
| `PLAY 4` | ○ Bulat | suara 4 |
| `PLAY 5` | R1 | suara 5 |
| `PLAY 6` | R2 | suara 6 |
| `PLAY 7` | L1 | suara 7 |
| `PLAY 8` | L2 | suara 8 |
| `STOP` | R3 (klik stik kanan) | hentikan suara (bukan mute) + ganti ke video loop 1 (`idle.mp4`). **Failsafe** kalau salah pencet |
| `VIDEO loop2` | L3 (klik stik kiri) | ganti ke video loop 2 (`loop2.mp4`) |

- Dikirim **sekali per tekanan tombol**, tidak berulang.
- Video selalu bisu dan berputar terus. Suara diputar di atas video yang sedang tampil, videonya tidak berganti.
- L3 tidak menghentikan suara yang sedang diputar; R3 menghentikannya. Output audio tidak pernah di-mute.
- Tombol suara baru langsung memotong suara sebelumnya. Setelah suara selesai, hening sampai tombol berikutnya.
- File suara: `~/media/suara/<n>.wav`, `.mp3` atau `.ogg`. Video: `~/media/<nama>.mp4` (siapkan dengan `siapkan_video.sh`).
- Saat Jetson menyala: video `idle.mp4`, tanpa suara.

Baris debug yang juga keluar di port ini selalu diawali `#` dan **diabaikan Jetson**:
```
# ESP32 robot siap. MAC 68:25:DD:E7:E1:04, channel 11, menunggu esp32_kontrol
# link OK
# link HILANG -> failsafe M 0 0 0
# 50 paket/dtk  dpad=0 maju=0 rotasi=0 online=1        (setiap 1 detik)
```
Log boot ESP32 saat reset (`ets Jul 29 2019 ...`, `rst:0x1 ...`) juga diabaikan.
Aturan untuk perubahan: **jangan pernah** mencetak teks yang diawali `PLAY`, `VIDEO` atau `STOP` sebagai debug.

---

## 3. ESP32 kontrol → ESP32 robot (ESP-NOW, referensi)

Bukan serial: paket **biner 6 byte**, **50×/detik**, unicast ke MAC robot, WiFi channel 11, mode normal 802.11b/g/n (Long Range dimatikan 2026-11-28 karena kalah berebut channel di ruangan ramai). Paket baru hanya dikirim setelah paket sebelumnya selesai, jadi tidak ada antrean paket basi.
Robot hanya menerima dari MAC kontrol (`KONTROL_MAC` di esp32_robot) dan panjang tepat 6 byte.

```c
struct __attribute__((packed)) Packet {   // harus identik di kedua sketch
  uint8_t dpad;    // bitmask 1 atas, 2 bawah, 4 kanan, 8 kiri
  int8_t  maju;    // -100..100
  int8_t  rotasi;  // -100..100
  uint8_t visual;  // 1..10 tombol terakhir: 1-8 suara, 9 = R3, 10 = L3 (0 = belum ada)
  uint8_t seq;     // +1 tiap tombol visual ditekan (wrap 255 -> 0)
  uint8_t online;  // 1 = stik PS4 tersambung
};
```
Robot mengirim `PLAY <visual>` (1-8), `STOP` (9) atau `VIDEO loop2` (10) saat `seq` berubah. Paket pertama setelah robot boot hanya dicatat, jadi tombol yang ditekan sebelum robot menyala tidak ikut diputar.

## 4. ESP32 kontrol → USB (debug saja)
Hanya untuk Serial Monitor (115200), tidak dipakai perangkat lain:
```
ESP32 kontrol siap. BT 88:57:21:8E:4A:8E, WiFi 88:57:21:8E:4A:8C, hanya menerima stik 8C:41:F2:83:74:41
PS4 terhubung: DualShock 4  MAC 8C:41:F2:83:74:41
>> VISUAL 1 (SILANG) seq=3      (nama: SILANG KOTAK SEGITIGA BULAT R1 R2 L1 L2 R3 L3)
dpad=ATAS         maju= +45  rotasi= -10  visual=1 seq=3
ESP-NOW: 50 ok, 0 gagal /dtk                              (setiap 1 detik)
PS4 terputus -> netral
```

## Pemetaan stik PS4 (ringkas)
| Input | Fungsi |
|---|---|
| D-pad | `dpad` (bitmask) |
| Joystick kiri, sumbu Y | `maju` |
| Joystick kanan, sumbu X | `rotasi` |
| ✕ □ △ ○ R1 R2 L1 L2 | visual 1..8 → `PLAY 1..8` (suara) ke Jetson |
| R3 / L3 (klik stik) | visual 9 / 10 → `STOP` (video loop 1) / `VIDEO loop2` |
| Stik lain | Ditolak, hanya stik `8C:41:F2:83:74:41` yang boleh tersambung |
