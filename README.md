# Pandu — IARC ITS

Repositori ini berisi berkas proyek **IARC ITS**: sistem keselamatan kamar mandi berbasis Wi-Fi CSI (ESPectre) untuk mendeteksi jatuh dan aktivitas penghuni.
Berkas dipindahkan dari arsip `IARC ITS.zip`.

## Isi repositori

- `espectre_zone_logger/` dan `espectre_zone_logger_telegram2/` — firmware ESP32 berbasis ESPectre, termasuk varian dengan notifikasi Telegram.
- `MotionDetection/`, `MotionDetection2/`, dan `MotionDetection_copy_20261210115856/` — firmware deteksi gerakan.
- `capture_csi/` — skrip Python logger data CSI beserta rekaman contoh.
- `latih_jatuh.py` dan `pasang_alarm_lokal.py` — skrip pelatihan model dan pemasangan alarm lokal.
- Berkas PDF, DOCX, dan PNG — studi literatur, laporan, panduan, serta dokumentasi.

## Kredensial

Semua kredensial asli (token bot Telegram, chat ID, serta nama dan sandi Wi-Fi) telah diganti dengan placeholder sebelum diunggah. Sebelum menjalankan firmware:

- isi `TG_BOT_TOKEN` dan `TG_CHAT_ID` pada sketch `espectre_zone_logger_telegram2/...` (atau buat `secrets.h` di folder yang sama); dan
- isi `kNetworks` pada sketch ESPectre, atau `WIFI_SSID` / `WIFI_PASS` pada sketch MotionDetection (serta `arduino_secrets.h` di folder `MotionDetection/`).

Gunakan token bot baru. Token lama yang sempat tertulis di berkas proyek sebaiknya di-revoke melalui @BotFather.

## Catatan

- Folder `Hasil uji coba/` kosong pada arsip asli (disimpan dengan `.gitkeep`).
- `desktop.ini` (metadata Windows) tidak diikutsertakan.
