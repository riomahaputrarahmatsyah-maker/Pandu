// alarm_lokal.h - ALARM 1 (lokal): buzzer + LED + tombol batal.
// Dibuat oleh pasang_alarm_lokal.py. Letaknya di folder sketch, di samping espectre_zone_logger_telegram2.ino.
//
// Kabel (sesuai panduan wiring):
//   GPIO16  buzzer 2 kaki: kaki (+) ke GPIO16, kaki (-) ke rel GND
//   GPIO17  resistor 220 ohm -> kaki panjang LED merah -> kaki pendek ke GND
//   GPIO7   tombol batal: satu kaki ke GPIO7, kaki lain ke GND (memakai pull-up internal)
//
// Alur: ALARM_START -> buzzer + LED menyala TERUS, sampai tombol batal ditekan (atau perintah 'a').
// Uji cepat tanpa menunggu deteksi: ketik  buz  di Serial Monitor (buzzer + LED menyala 1 detik).
#pragma once
#include <Arduino.h>

static const uint8_t PIN_BUZZER       = 16;
static const uint8_t PIN_LED_ALARM    = 17;
static const uint8_t PIN_TOMBOL_BATAL = 7;

// Polaritas. Tanda salah: buzzer BUNYI TERUS saat IDLE dan diam saat alarm. Kalau begitu, balik true <-> false.
static const bool BUZZER_AKTIF_LOW = false;   // buzzer 2 kaki langsung ke GPIO: bunyi saat pin HIGH (modul 3 kaki "I/O" biasanya true)
static const bool LED_AKTIF_LOW    = false;   // LED ke GND lewat resistor menyala saat pin HIGH

static bool     g_alarmLokalOn   = false;     // alarm sungguhan sedang menyala
static uint32_t g_alarmTesSampai = 0;         // jam uji bunyi berakhir, 0 = tidak ada uji

static void alarmLokalTulis(bool nyala) {
  digitalWrite(PIN_BUZZER,    (nyala != BUZZER_AKTIF_LOW) ? HIGH : LOW);
  digitalWrite(PIN_LED_ALARM, (nyala != LED_AKTIF_LOW)    ? HIGH : LOW);
}

static void alarmLokalInit() {
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_ALARM, OUTPUT);
  pinMode(PIN_TOMBOL_BATAL, INPUT_PULLUP);
  alarmLokalTulis(false);
}

// true saat ALARM_START, false saat kembali ke IDLE. Aman dipanggil berulang.
static void alarmLokal(bool on) {
  g_alarmTesSampai = 0;
  if (on != g_alarmLokalOn) {
    Serial.println(on ? "[ALARM] lokal ON: buzzer + LED menyala" : "[ALARM] lokal OFF");
  }
  g_alarmLokalOn = on;
  alarmLokalTulis(on);
}

// Uji bunyi 1 detik (perintah serial: buz). Tidak memakai delay, jadi pengambilan data CSI tidak terganggu.
static void alarmLokalTes(uint32_t now) {
  if (g_alarmLokalOn) {
    Serial.println("[ALARM] uji dilewati: alarm sungguhan sedang menyala");
    return;
  }
  g_alarmTesSampai = now + 1000U;
  if (g_alarmTesSampai == 0) g_alarmTesSampai = 1;   // 0 berarti "tidak ada uji"
  alarmLokalTulis(true);
  Serial.println("[ALARM] uji bunyi 1 detik: buzzer + LED harus menyala");
}

// Panggil tiap loop(): menghentikan uji bunyi setelah 1 detik.
static void alarmLokalLoop(uint32_t now) {
  if (g_alarmTesSampai != 0 && (int32_t)(now - g_alarmTesSampai) >= 0) {
    g_alarmTesSampai = 0;
    alarmLokalTulis(g_alarmLokalOn);
    Serial.println("[ALARM] uji selesai");
  }
}

// true satu kali setiap tombol batal baru ditekan (anti-pantul 40 ms).
static bool tombolBatalDitekan(uint32_t now) {
  static bool     terakhirLepas = true;   // pull-up: HIGH = tidak ditekan
  static uint32_t ubahMs        = 0;
  const bool lepas = (digitalRead(PIN_TOMBOL_BATAL) == HIGH);
  if (lepas != terakhirLepas && now - ubahMs > 40) {
    ubahMs = now;
    terakhirLepas = lepas;
    if (!lepas) return true;
  }
  return false;
}
