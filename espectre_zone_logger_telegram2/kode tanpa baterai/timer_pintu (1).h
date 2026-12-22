// timer_pintu.h - timer pintu, kunci (relay), dan tombol tambah waktu.
#pragma once
#include <Arduino.h>

// ===================== EDIT DI SINI =====================
static const float TIMER_MENIT      = 2;    // lama timer sejak pintu ditutup
static const float TAMBAH_MENIT     = 2;    // tambahan tiap tombol ditekan
static const float SISA_MAKS_MENIT  = 60;   // sisa waktu tidak bisa lebih dari ini
static const bool  RELAY_AKTIF_LOW  = false; // balik kalau relay menyala terbalik
static const int   REED_TERTUTUP    = LOW;   // balik kalau pintu terbaca terbalik
static const float TARIK_DETIK      = 5;    // lama solenoid ditarik saat alarm (jangan lama-lama, solenoid panas)
static const bool  ADA_BATERAI      = false; // true hanya kalau baterai + pembagi 12k/3,3k di GPIO6 sudah terpasang
static const bool  NOTIF_PINTU      = true; // false = tidak kirim kabar pintu
// ========================================================

static const uint8_t PIN_RELAY        = 4;
static const uint8_t PIN_REED         = 5;
static const uint8_t PIN_TOMBOL_TAMBAH = 15;

static bool     g_pintuTertutup = false;
static bool     g_timerJalan    = false;
static uint32_t g_timerHabisMs  = 0;
static bool     g_menarik       = false;
static uint32_t g_tarikMs       = 0;
static int8_t   g_kabarPintu    = 0;       // 1 = ada orang masuk

static uint32_t menitKeMs(float m) { return (uint32_t)(m * 60000.0f); }

static void relay(bool nyala) {
  digitalWrite(PIN_RELAY, (nyala != RELAY_AKTIF_LOW) ? HIGH : LOW);
}

// Menarik grendel (membuka kunci) selama TARIK_DETIK, lalu relay mati supaya solenoid tidak panas.
static void tarikKunci(uint32_t now) {
  g_menarik = true;
  g_tarikMs = now;
  relay(true);
  Serial.println("[KUNCI] solenoid ditarik");
}

static void timerMulai(uint32_t now, float menit) {
  g_timerJalan = true;
  g_timerHabisMs = now + menitKeMs(menit);
  Serial.printf("[PINTU] timer %.1f menit\n", (double)menit);
}

static void timerStop() {
  g_timerJalan = false;
}

static void timerTambah(uint32_t now) {
  if (!g_timerJalan) return;
  uint32_t sisa = g_timerHabisMs - now + menitKeMs(TAMBAH_MENIT);
  if (sisa > menitKeMs(SISA_MAKS_MENIT)) sisa = menitKeMs(SISA_MAKS_MENIT);
  g_timerHabisMs = now + sisa;
  Serial.printf("[PINTU] waktu ditambah, sisa %lu detik\n", (unsigned long)(sisa / 1000));
}

static void timerPintuInit() {
  pinMode(PIN_RELAY, OUTPUT);
  relay(false);
  pinMode(PIN_REED, INPUT_PULLUP);
  pinMode(PIN_TOMBOL_TAMBAH, INPUT_PULLUP);
  // timer baru mulai setelah pintu dibuka lalu ditutup
  g_pintuTertutup = (digitalRead(PIN_REED) == REED_TERTUTUP);
}

static bool tombolTambahDitekan(uint32_t now) {
  static bool lepasDulu = true;
  static uint32_t ubahMs = 0;
  const bool lepas = (digitalRead(PIN_TOMBOL_TAMBAH) == HIGH);
  if (lepas != lepasDulu && now - ubahMs > 40) {
    ubahMs = now;
    lepasDulu = lepas;
    return !lepas;
  }
  return false;
}

// true satu kali saat timer habis.
static bool timerPintuLoop(uint32_t now) {
  static uint32_t ubahMs = 0;
  const bool tertutup = (digitalRead(PIN_REED) == REED_TERTUTUP);
  if (tertutup != g_pintuTertutup && now - ubahMs > 100) {
    ubahMs = now;
    g_pintuTertutup = tertutup;
    if (tertutup) { g_kabarPintu = 1; timerMulai(now, TIMER_MENIT); }
    else { timerStop(); Serial.println("[PINTU] dibuka, timer berhenti"); }
  }
  if (g_menarik && now - g_tarikMs >= (uint32_t)(TARIK_DETIK * 1000.0f)) {
    g_menarik = false;
    relay(false);
  }
  if (g_timerJalan && (int32_t)(now - g_timerHabisMs) >= 0) {
    timerStop();
    Serial.println("[PINTU] TIMER HABIS");
    return true;
  }
  return false;
}

// ===== Indikator baterai: GPIO6 membaca adaptor 12 V lewat pembagi 12k / 3,3k =====
static const uint8_t PIN_PLN = 6;

// true bila listrik PLN mati (stabil 1 detik).
static bool pakaiBaterai(uint32_t now) {
  static bool baterai = false;
  static uint32_t samaMs = 0;
  if (!ADA_BATERAI) return false;   // GPIO6 tidak tersambung: jangan dibaca
  const bool mati = analogReadMilliVolts(PIN_PLN) < 1500;   // normal sekitar 2600 mV
  if (mati == baterai) samaMs = now;
  else if (now - samaMs >= 1000) {
    baterai = mati;
    Serial.println(baterai ? "[DAYA] baterai" : "[DAYA] listrik PLN");
  }
  return baterai;
}
