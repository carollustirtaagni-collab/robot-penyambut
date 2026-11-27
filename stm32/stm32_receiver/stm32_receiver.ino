// STM32F407: terima "M <dpad> <maju> <rotasi>\n" dari esp32_robot (lihat esp32/PROTOKOL.md) -> omni 4 roda
// Basis: altilize/Greeter-Robot-Microcontroller stm32_receiver (motor, ramp, kinematika, failsafe tidak diubah);
//        hanya parser diganti ke format kita, dan skala kecepatan pindah dari ESP controller ke sini.
// Board  : STM32F4 Discovery -> Discovery > STM32F407G-DISC1 (Black F407VE -> Generic F407VETx),
//          USB support: CDC (generic 'Serial'), Upload: STM32CubeProgrammer (SWD) via ST-LINK onboard
// Wiring : esp32_robot GPIO17 (TX2) -> PA3 (USART2 RX), GND <-> GND
// Debug  : Serial = USB CDC ke laptop
// Pin motor & kinematika: altilize/WheelBased-Soccer-Robot-Microcontroller (motion.ino)

#include <Arduino.h>

// ===== UART GATEWAY =====
// USART2: RX=PA3 (dari gateway), TX=PA2 (tidak disambung; di repo soccer PA2/PA3 hanya keypad)
Uart GatewaySerial(PA_3, PA_2);
const uint32_t GATEWAY_BAUD = 115200;
const uint32_t FAILSAFE_MS = 300;  // tidak ada data valid > 300 ms -> motor mati
const uint32_t DEBUG_PERIOD_MS = 100;

// ===== MOTOR (sesuai repo) =====
#define enableMotor PE7
#define RMotor1 PE13  // Motor A
#define LMotor1 PB10
#define LMotor2 PB6   // Motor B
#define RMotor2 PE6
#define RMotor3 PC8   // Motor C
#define LMotor3 PC9
#define LMotor4 PB7   // Motor D
#define RMotor4 PE5

// ===== KECEPATAN (dulu di ESP controller repo lama, nilainya sama) =====
// ESP32 mengirim maju/rotasi dalam persen (-100..100); di sini diubah ke PWM roda.
const int16_t JOY_PWM_MAX = 100;  // joystick kiri penuh (maju/mundur)
const int16_t ROT_PWM_MAX = 60;   // joystick kanan penuh (putar)
const int16_t DPAD_PWM = 40;      // D-pad: maju/mundur/geser kiri/kanan pelan
// PWM_LIMIT hanya batas pengaman per roda.
const int PWM_LIMIT = 125;

// ===== RAMP (anti sentak) =====
// Naik  : 0 -> 100 PWM dalam ~0.1 s
// Turun : 100 -> 0 PWM dalam ~0.05 s
// 2026-11-27: dipercepat 3x (dulu 333/667 = 0.3/0.15 s) karena gerak roda terasa delay di lantai.
// Kalau robot jadi menyentak, turunkan lagi angkanya.
// Ganti arah: turun dulu ke 0 dengan laju "turun", lalu naik dengan laju "naik".
// Failsafe: langsung 0 tanpa ramp.
const float ACCEL_PWM_PER_S = 1000.0f;
const float DECEL_PWM_PER_S = 2000.0f;

int16_t X = 0, Y = 0, Z = 0;   // target (PWM) dari esp32_robot
float rX = 0, rY = 0, rZ = 0;  // nilai setelah ramp
int pwmA = 0, pwmB = 0, pwmC = 0, pwmD = 0;
uint32_t lastValidMs = 0;
uint32_t okCount = 0, errCount = 0;

// ===== KINEMATIKA OMNI =====
// Koefisien dari repo: A=-0.35x+0.35y+0.25z, B=-0.35x-0.35y+0.25z,
// C=0.35x-0.35y+0.25z, D=0.35x+0.35y+0.25z.
// Dinormalisasi: input X/Y/Z sudah PWM, jadi koefisien = 1 (translasi penuh = nilai input).
// Jika ada roda > PWM_LIMIT, semua roda diskalakan turun proporsional (arah tetap benar).
void holonomic(float vx, float vy, float vz) {
  float a = -vx + vy + vz;
  float b = -vx - vy + vz;
  float c =  vx - vy + vz;
  float d =  vx + vy + vz;

  float m = max(max(fabsf(a), fabsf(b)), max(fabsf(c), fabsf(d)));
  if (m > PWM_LIMIT) {
    float s = PWM_LIMIT / m;
    a *= s; b *= s; c *= s; d *= s;
  }
  pwmA = lroundf(a);
  pwmB = lroundf(b);
  pwmC = lroundf(c);
  pwmD = lroundf(d);
}

// Geser cur menuju target dengan batas laju naik/turun
float ramp(float cur, float target, float dt) {
  if (cur == target) return cur;
  // Ganti arah: berhenti dulu di 0
  if ((cur > 0 && target < 0) || (cur < 0 && target > 0)) target = 0;
  bool speedingUp = fabsf(target) > fabsf(cur);
  float step = (speedingUp ? ACCEL_PWM_PER_S : DECEL_PWM_PER_S) * dt;
  float diff = target - cur;
  if (fabsf(diff) <= step) return target;
  return cur + (diff > 0 ? step : -step);
}

// pinPos dapat PWM saat pwm > 0, pinNeg saat pwm < 0 (mengikuti motorauto() di repo)
void driveMotor(uint32_t pinPos, uint32_t pinNeg, int pwm) {
  if (pwm > 0) {
    analogWrite(pinNeg, 0);
    analogWrite(pinPos, pwm);
  } else {
    analogWrite(pinPos, 0);
    analogWrite(pinNeg, -pwm);
  }
}

void motorOutput(bool enable) {
  if (!enable) pwmA = pwmB = pwmC = pwmD = 0;
  driveMotor(RMotor1, LMotor1, pwmA);  // A: + -> R
  driveMotor(LMotor2, RMotor2, pwmB);  // B: + -> L
  driveMotor(RMotor3, LMotor3, pwmC);  // C: + -> R
  driveMotor(LMotor4, RMotor4, pwmD);  // D: + -> L
  digitalWrite(enableMotor, enable ? HIGH : LOW);
}

// ===== PARSER UART =====
// "M <dpad> <maju> <rotasi>" -> X (geser), Y (maju), Z (putar) dalam PWM.
// Pemetaan sama dengan ESP controller repo lama: D-pad menimpa stik pada sumbunya.
bool parseLine(const char* s, int16_t& x, int16_t& y, int16_t& z) {
  int d, m, r;
  char extra;
  if (sscanf(s, "M %d %d %d%c", &d, &m, &r, &extra) != 3) return false;
  if (d < 0 || d > 15 || m < -100 || m > 100 || r < -100 || r > 100) return false;
  x = 0;  // joystick kiri X sengaja tidak dipakai; geser hanya lewat D-pad
  y = m * JOY_PWM_MAX / 100;
  z = r * ROT_PWM_MAX / 100;
  if (d & 1) y = DPAD_PWM;   // atas
  if (d & 2) y = -DPAD_PWM;  // bawah
  if (d & 4) x = DPAD_PWM;   // kanan
  if (d & 8) x = -DPAD_PWM;  // kiri
  return true;
}

void readGateway() {
  static char buf[32];
  static uint8_t len = 0;
  while (GatewaySerial.available()) {
    char ch = GatewaySerial.read();
    if (ch == '\r') continue;
    if (ch == '\n') {
      buf[len] = '\0';
      int16_t x, y, z;
      if (len > 0 && parseLine(buf, x, y, z)) {
        X = x; Y = y; Z = z;
        lastValidMs = millis();
        okCount++;
      } else {
        errCount++;
      }
      len = 0;
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = ch;
    } else {
      len = 0;  // baris terlalu panjang, buang
      errCount++;
    }
  }
}

void setup() {
  Serial.begin(115200);  // USB CDC
  GatewaySerial.begin(GATEWAY_BAUD);

  pinMode(enableMotor, OUTPUT);
  pinMode(LMotor1, OUTPUT);
  pinMode(RMotor1, OUTPUT);
  pinMode(LMotor2, OUTPUT);
  pinMode(RMotor2, OUTPUT);
  pinMode(LMotor3, OUTPUT);
  pinMode(RMotor3, OUTPUT);
  pinMode(LMotor4, OUTPUT);
  pinMode(RMotor4, OUTPUT);
  motorOutput(false);

}

void loop() {
  static uint32_t lastDbg = 0, lastOk = 0;
  static uint32_t lastUs = micros();
  readGateway();

  uint32_t nowUs = micros();
  float dt = (nowUs - lastUs) * 1e-6f;
  lastUs = nowUs;

  uint32_t now = millis();
  bool failsafe = (now - lastValidMs > FAILSAFE_MS);
  if (failsafe) {
    X = Y = Z = 0;
    rX = rY = rZ = 0;  // failsafe: langsung berhenti tanpa ramp
  } else {
    rX = ramp(rX, X, dt);
    rY = ramp(rY, Y, dt);
    rZ = ramp(rZ, Z, dt);
  }

  holonomic(rX, rY, -rZ);  // Z dibalik: hasil tes, putar kanan/kiri sebelumnya terbalik
  motorOutput(!failsafe);

  if (now - lastDbg >= DEBUG_PERIOD_MS) {
    unsigned long rate = (okCount - lastOk) * 1000UL / (now - lastDbg);
    Serial.printf("X=%d Y=%d Z=%d | ramp %d,%d,%d | A=%d B=%d C=%d D=%d | %s | %lu Hz | err=%lu\n",
                  X, Y, Z, (int)lroundf(rX), (int)lroundf(rY), (int)lroundf(rZ),
                  pwmA, pwmB, pwmC, pwmD,
                  failsafe ? "FAILSAFE" : "OK", rate, (unsigned long)errCount);
    lastOk = okCount;
    lastDbg = now;
  }
}
