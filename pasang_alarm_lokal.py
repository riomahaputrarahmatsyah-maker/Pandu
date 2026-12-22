#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
pasang_alarm_lokal.py - menambahkan ALARM 1 (buzzer + LED + tombol batal) ke
espectre_zone_logger_telegram2.ino

Kenapa perlu: sketch itu hanya punya tahap ALARM sebagai status di program dan mengirim Telegram
di akhirnya. Tidak ada satu pun kode untuk buzzer, LED, atau tombol, jadi alarm lokal tidak mungkin bunyi.

Pakai (satu perintah):
    python pasang_alarm_lokal.py "C:\\...\\espectre_zone_logger_telegram2\\espectre_zone_logger_telegram2.ino"

Yang dilakukan:
  1. menyalin sketch ke <nama>.ino.bak (cadangan)
  2. membuat alarm_lokal.h di folder yang sama dengan sketch
  3. menyisipkan 6 baris ke sketch, masing-masing di tempat yang dicari persis
Kalau satu tempat saja tidak ketemu, tidak ada yang diubah. Isi sketch (token, sandi Wi-Fi) tidak
pernah dicetak. Dijalankan dua kali pun aman.

Sesudahnya: tutup sketch di Arduino IDE, buka lagi, lalu Upload. Uji cepat: ketik  buz  di Serial Monitor.
"""

import os
import shutil
import sys

HEADER = r'''// alarm_lokal.h - ALARM 1 (lokal): buzzer + LED + tombol batal.
// Dibuat oleh pasang_alarm_lokal.py. Letaknya di folder sketch, di samping espectre_zone_logger_telegram2.ino.
//
// Kabel (sesuai panduan wiring):
//   GPIO16  buzzer 2 kaki: kaki (+) ke GPIO16, kaki (-) ke rel GND
//   GPIO17  resistor 220 ohm -> kaki panjang LED merah -> kaki pendek ke GND
//   GPIO7   tombol batal: satu kaki ke GPIO7, kaki lain ke GND (memakai pull-up internal)
//
// Alur: ALARM_START -> buzzer + LED menyala. Padam bila tombol batal ditekan (atau perintah 'a'),
//       atau setelah 30 detik, sesudah notifikasi Telegram terkirim.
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
'''

# (isi baris yang dicari, baris yang disisipkan SESUDAHNYA; tiap baris disisipkan dengan indentasi baris yang dicari)
EDIT = [
    ('#include <string.h>',
     ['#include "alarm_lokal.h"   // alarm 1: buzzer + LED + tombol batal'], 0),
    ('static void toIdle(uint32_t now, uint8_t cooldownS) {',
     ['alarmLokal(false);'], 2),
    ('logEvent(now, "ALARM_START", "diam setelah gerakan singkat");',
     ['alarmLokal(true);'], 0),
    ('delay(300);',
     ['alarmLokalInit();'], 0),
    ('pollSerial(now);',
     ['alarmLokalLoop(now);',
      'if (tombolBatalDitekan(now)) cancelAlarm(now);'], 0),
    ('else if (strcmp(g_cmd, "s0") == 0) { g_showS = false; Serial.println("[CMD] baris S mati"); }',
     ['else if (strcmp(g_cmd, "buz") == 0) alarmLokalTes(now);'], 0),
]


def main():
    if len(sys.argv) != 2:
        sys.exit('Pakai:  python pasang_alarm_lokal.py "<lokasi>\\espectre_zone_logger_telegram2.ino"')
    ino = sys.argv[1]
    if not os.path.isfile(ino):
        sys.exit("File tidak ditemukan: %s" % ino)

    with open(ino, "r", encoding="utf-8", newline="") as fh:     # newline="" menjaga CRLF
        teks = fh.read()
    if 'alarm_lokal.h' in teks:
        print("Sudah terpasang sebelumnya, tidak ada yang diubah.")
        return 0
    baris = teks.splitlines(keepends=True)

    # 1. cari semua tempat dulu; satu saja gagal -> berhenti sebelum mengubah apa pun
    posisi = []
    for cari, _, _ in EDIT:
        ketemu = [i for i, b in enumerate(baris) if b.strip() == cari]
        if len(ketemu) != 1:
            sys.exit("Dihentikan, belum ada yang diubah. Baris ini ditemukan %d kali (seharusnya 1):\n  %s\n"
                     "Kirim pesan ini ke Claude." % (len(ketemu), cari))
        posisi.append(ketemu[0])

    # 2. sisipkan dari bawah ke atas supaya nomor baris tidak bergeser
    for (cari, tambah, ekstra), i in sorted(zip(EDIT, posisi), key=lambda x: -x[1]):
        asli = baris[i]
        indent = asli[:len(asli) - len(asli.lstrip())] + " " * ekstra
        akhir = asli[len(asli.rstrip("\r\n")):] or "\n"
        sisip = [indent + t + akhir for t in tambah]
        baris[i + 1:i + 1] = sisip

    # 3. cadangan, header, lalu sketch
    cadangan = ino + ".bak"
    n = 1
    while os.path.exists(cadangan):
        n += 1
        cadangan = "%s.bak%d" % (ino, n)
    shutil.copyfile(ino, cadangan)
    folder = os.path.dirname(os.path.abspath(ino))
    with open(os.path.join(folder, "alarm_lokal.h"), "w", encoding="utf-8", newline="") as fh:
        fh.write(HEADER.replace("\n", "\r\n") if "\r\n" in teks else HEADER)
    with open(ino, "w", encoding="utf-8", newline="") as fh:
        fh.write("".join(baris))

    print("Selesai.")
    print("  cadangan sketch lama : %s" % cadangan)
    print("  dibuat               : %s" % os.path.join(folder, "alarm_lokal.h"))
    print("  baris disisipkan     : %d tempat di sketch" % len(EDIT))
    print("Berikutnya: tutup sketch di Arduino IDE, buka lagi, Upload. Uji: ketik  buz  di Serial Monitor.")
    print("Kalau buzzer BUNYI TERUS saat IDLE, buka alarm_lokal.h dan balik BUZZER_AKTIF_LOW (true <-> false).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
