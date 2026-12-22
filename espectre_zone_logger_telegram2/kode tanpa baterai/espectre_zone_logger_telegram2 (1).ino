// SPDX-License-Identifier: GPL-3.0-only
// Commercial licensing available under separate agreement; see LICENSING.md.
//
// ESPectre: pencatat data riset + zona jarak orang terdekat + pipeline jatuh dasar.
//
// RINGKAS
//  - Skor ESPectre dibaca tiap 250 ms, dibentuk jendela 2 s (geser 1 s = overlap 50%).
//  - 6 fitur per jendela: rerata/maks/simpangan baku skor, porsi gerak, rerata dan
//    simpangan baku RSSI.
//  - ZONA JARAK: diajari di ruanganmu (kNN), bukan rumus meter.
//  - Pipeline dasar sesuai proposal: kehadiran -> pemicu -> verifikasi diam -> alarm lokal
//    (tombol batal = perintah 'a'), lengkap dengan pembanding "satu ambang" vs "bertahap".
//  - Label lewat keyboard, keluaran CSV (baris S, W, EVT) yang siap dibaca Python.
//  - 5 network tersimpan, dicoba bergiliran (12 s per network, non-blocking).
//  - Notifikasi Telegram saat jatuh terdeteksi + pesan diulang sampai alarm dimatikan. Tujuannya bisa KANAL PUBLIK: siapa pun yang
//    Join kanal itu menerima notifikasi (free for all). Lihat bagian "ISI DI SINI" di bawah.
//
// KENAPA RUMUS METER LAMA DIGANTI
//  sensor.movement() di ESPectre 3.x adalah PROBABILITAS gerak (0..1) dari dua fitur yang
//  dilewatkan fungsi logistik, bukan "kekuatan gangguan". Nilainya cepat jenuh mendekati 1
//  begitu ada gerakan jelas, jadi tidak membawa informasi jarak yang halus. Selain itu satu
//  jalur (ESP32 <-> router) paling peka pada gerakan dekat garis lurus kedua perangkat;
//  orang di samping garis itu menghasilkan gangguan lebih kecil walau lebih dekat ke ESP32.
//  Karena itu sketch ini TIDAK menjanjikan meter. Ia belajar dari contohmu sendiri lalu
//  melaporkan seberapa akurat hasilnya (perintah 'v'). Orang yang diam total tidak terlihat
//  oleh deteksi gerak (deteksi orang diam belum ada di ESPectre).
//
// CARA PAKAI (buka Serial Monitor 115200 baud, line ending "Newline")
//   ?          bantuan + status
//   t<jarak>   ajari zona, mis. t0 (ruangan kosong), t0.5, t1, t2, t3 (meter dari ESP32)
//              Ada 8 detik untuk bersiap (pergi ke posisi, atau keluar ruangan untuk t0), lalu
//              merekam 20 detik. Berdiri di jarak itu (posisi mana saja, juga yang tidak segaris
//              dengan router), gerak pelan. Ulangi tiap jarak minimal 2x, lebih baik 3x atau lebih,
//              di posisi/waktu berbeda. Muat sekitar 24 rekaman. Selama merekam, pipeline jatuh berhenti.
//   x          batalkan rekaman ajar yang sedang berjalan (datanya dibuang)
//   v          uji akurasi: tiap REKAMAN ditahan sebagai data uji, lalu dihitung peluang hasilnya
//              cuma kebetulan. Sketch hanya bilang "TERBEDAKAN" kalau peluang kebetulan < 5%.
//   l<nama>    label rekaman, mis. lwalk, lsit, lsquat, ltap, lempty. 'l' saja = hapus label
//   f          tandai jatuh simulasi (label "fall" selama 5 detik)
//   a          tombol batal alarm
//   tg         kirim notifikasi Telegram percobaan sekarang (pesan uji, bukan darurat)
//   s1 / s0    baris S (4 baris per detik) hidup / mati
//   h          cetak header CSV
//   clear      hapus data ajar
// Untuk kalibrasi ulang ESPectre: tekan tombol RESET dan jaga ruangan diam 10-30 detik.
//
// FORMAT CSV
//   S,ms,prob,thr,rssi,motion,ready,label
//   W,ms,label,mean,max,sd,frac,rssi,rssi_sd,occ,stage,zone_m,zone_conf
//       zone_m: -1 = belum ada model, 0 = kosong, lainnya = meter
//   EVT,ms,type,info
//   Baris berawalan [ atau # hanya pesan untuk manusia.
// Menyimpan ke file: jalankan capture_csi_log.py di komputer (lihat petunjuk di file itu).
// Data ajar di ESP32 hilang saat reset, tetapi tiap rekaman ajar juga tersimpan di W.csv
// (label t_<jarak>) kalau kamu merekam lewat skrip itu.

#include <WiFi.h>
#include <ESPectre.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
// secrets.h itu OPSIONAL. Kalau ada di folder yang sama dan berisi #define TG_BOT_TOKEN "..." (dan/atau
// #define TG_CHAT_ID "..."), isinya yang dipakai. Kalau tidak ada, cukup isi bagian "ISI DI SINI".
#if __has_include("secrets.h")
#include "secrets.h"
#endif

// ===========================================================================
// ISI DI SINI  (notifikasi Telegram)
// ===========================================================================
//  1) TG_BOT_TOKEN : token bot dari @BotFather. RAHASIA: jangan dibagikan atau diunggah ke publik.
//  2) TG_CHAT_ID   : TUJUAN notifikasi. Cara paling mudah dan "free for all":
//                      "@namakanal"  = kanal Telegram PUBLIK. Siapa pun yang Join kanal itu
//                                      menerima notifikasi. Tanpa /start, tanpa cari ID.
//                                      Syarat: bot sudah dijadikan ADMIN kanal (izin Post Messages).
//                    Angka juga boleh (chat pribadi, grup, kanal privat), mis. "123456789".
//  3) BOARD_LABEL  : nama papan yang tampil di pesan.
// Wi-Fi diisi di bagian 1 di bawah (kNetworks, slot 1).
#ifndef TG_BOT_TOKEN
#define TG_BOT_TOKEN "TEMPEL_TOKEN_BOT_DI_SINI"
#endif
#ifndef TG_CHAT_ID
#define TG_CHAT_ID "@NAMA_KANAL_KAMU"
#endif
#ifndef BOARD_LABEL
#define BOARD_LABEL "ESP32-S3"   // papan WROOM: ganti jadi "ESP32-WROOM"
#endif
#ifndef LOKASI
#define LOKASI "Kamar mandi"       // tempat alat dipasang, tampil di pesan
#endif
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "timer_pintu.h"   // timer pintu + kunci: lama timer diatur di file itu
#include "alarm_lokal.h"   // alarm 1: buzzer + LED + tombol batal

ESPectre sensor;

// ===========================================================================
// 1. LIMA NETWORK TERSIMPAN
//    Isi slot 1 dulu (minimal satu), slot lain kalau perlu. Slot kosong ("") dilewati.
//    Wi-Fi HARUS punya internet (hotspot HP boleh), karena notifikasi Telegram lewat internet.
//    Hati-hati: password ada di file ini, jangan dibagikan ke publik.
// ===========================================================================
struct Net {
  const char *ssid;
  const char *pass;
};

static const Net kNetworks[5] = {
  {"GANTI_NAMA_WIFI", "GANTI_PASSWORD_WIFI"},  // slot 1  <-- ISI Wi-Fi kamu di sini: {"NamaWiFi", "Password"}
  {"GANTI_NAMA_WIFI", "GANTI_PASSWORD_WIFI"},  // slot 2
  {"", ""},  // slot 3
  {"", ""},  // slot 4
  {"", ""},  // slot 5
};

static const uint32_t NET_TIMEOUT_MS = 12000;  // per network

static uint8_t  g_netIdx    = 0;
static uint32_t g_netT0     = 0;
static bool     g_netTrying = false;

static bool netUsable(uint8_t i) {
  return kNetworks[i].ssid != nullptr && kNetworks[i].ssid[0] != '\0';
}

static void netStart(uint8_t i) {
  if (!netUsable(i)) return;
  Serial.printf("[NET] try %u/5 \"%s\"\n", (unsigned)(i + 1), kNetworks[i].ssid);
  WiFi.disconnect();
  WiFi.begin(kNetworks[i].ssid, kNetworks[i].pass);
  g_netIdx    = i;
  g_netT0     = millis();
  g_netTrying = true;
}

static void netNextAfter(uint8_t k) {
  for (uint8_t n = 1; n <= 5; n++) {
    uint8_t i = (uint8_t)((k + n) % 5);
    if (netUsable(i)) { netStart(i); return; }
  }
  netStart(k);  // cuma satu network: ulang terus
}

static void netLoop() {
  if (WiFi.status() == WL_CONNECTED) {
    if (g_netTrying) {
      g_netTrying = false;
      Serial.printf("[NET] connected \"%s\" ip=%s rssi=%d\n",
                    kNetworks[g_netIdx].ssid,
                    WiFi.localIP().toString().c_str(),
                    WiFi.RSSI());
    }
    return;
  }
  if (!g_netTrying) { netNextAfter(g_netIdx); return; }
  if (millis() - g_netT0 >= NET_TIMEOUT_MS) {
    Serial.printf("[NET] timeout \"%s\"\n", kNetworks[g_netIdx].ssid);
    netNextAfter(g_netIdx);
  }
}

// ===========================================================================
// 2. PENGATURAN (semua angka di sini boleh diubah; ubah satu per satu)
// ===========================================================================
static const uint32_t SAMPLE_MS    = 250;   // = kecepatan evaluasi ESPectre (4 Hz)
static const uint8_t  WIN_N        = 8;     // 8 sampel x 250 ms = jendela 2 s
static const uint8_t  HOP_N        = 4;     // geser 4 sampel = 1 s (overlap 50%)
static const uint8_t  NF           = 6;     // jumlah fitur per jendela
static const uint16_t MAX_TRAIN    = 480;   // maksimum jendela data ajar
static const uint8_t  MAX_CLS      = 8;     // kelas: kosong + sampai 7 jarak
static const uint8_t  KNN_K        = 5;
static const uint32_t TEACH_LEAD_MS = 8000; // waktu bersiap sebelum merekam saat mengajari zona
static const uint32_t TEACH_MS     = 20000; // lama merekam saat mengajari zona
// Bobot fitur kNN: {mean, max, sd, frac, rssi, rssi_sd}. Tebakan awal supaya tiap fitur punya
// rentang yang mirip: skor 0..1, sd skor dikali 2, RSSI rata-rata 10 dB = 1. Ubah satu per
// satu dan lihat efeknya di perintah 'v'.
static const float    KNN_W[NF]    = {1.0f, 1.0f, 2.0f, 1.0f, 0.10f, 0.5f};

// Pipeline dasar (jatuh = gerakan singkat lalu diam). Semua ini PERLU disetel dari datamu.
static const float    TRIG_FRAC     = 0.50f;  // porsi sampel gerak di jendela untuk "pemicu"
static const float    MOVE_FRAC     = 0.25f;  // di bawah ini jendela dianggap diam
static const uint8_t  MAX_BURST_WIN = 10;     // gerakan lebih lama dari ini (jendela) = aktivitas
static const uint8_t  VERIFY_S      = 15;     // diam selama ini setelah gerakan = alarm (proposal 10-20)
static const uint8_t  ULANG_S       = 10;     // selama alarm, pesan diulang tiap sekian detik (min 5)
static const bool     BERHENTI_SAAT_DIBALAS = true;   // false = tetap diulang walau penolong sudah balas a
static const uint8_t  COOLDOWN_S    = 20;
static const uint16_t OCC_S         = 120;    // "terisi" = ada gerakan dalam sekian detik terakhir
static const uint32_t FALL_PULSE_MS = 5000;

// ===========================================================================
// 3. KEADAAN
// ===========================================================================
struct TrainRow {
  float   f[NF];
  uint8_t cls;
  uint8_t blk;   // nomor rekaman; dipakai agar pengujian tidak "mengintip"
};

enum Stage { STG_IDLE = 0, STG_BURST = 1, STG_VERIFY = 2, STG_ALARM = 3 };
static const char *const kStageName[4] = {"IDLE", "BURST", "VERIFY", "ALARM"};

static bool     g_started   = false;
static uint32_t g_lastBegin = 0;
static uint32_t g_lastSample = 0;
static bool     g_showS     = false;

// jendela
static float   g_rProb[WIN_N];
static float   g_rRssi[WIN_N];
static bool    g_rMov[WIN_N];
static uint8_t g_rPos = 0;
static uint8_t g_rCount = 0;
static uint8_t g_sinceHop = 0;

// label
static char     g_label[12] = "none";
static char     g_teachLabel[12] = "";
static bool     g_fallActive = false;
static uint32_t g_fallUntil = 0;

// data ajar + kelas
static TrainRow g_train[MAX_TRAIN];
static uint16_t g_nTrain = 0;
static float    g_clsDist[MAX_CLS];   // kelas 0 = kosong (jarak tak dipakai)
static uint8_t  g_nCls = 1;
static uint8_t  g_block = 0;
static bool     g_teaching = false;
static uint8_t  g_teachCls = 0;
static uint8_t  g_teachBlk = 0;
static uint16_t g_teachN = 0;
static bool     g_teachRec = false;     // false = masih bersiap, true = sedang merekam
static uint32_t g_teachBeginMs = 0;     // saat rekaman benar-benar mulai

// zona
static int      g_zoneHist[3] = {-1, -1, -1};
static int      g_zoneCls = -1;
static float    g_zoneConf = 0.0f;

// pipeline
static Stage    g_stage = STG_IDLE;
static bool     g_rearm = false;
static uint8_t  g_burstWin = 0;
static uint8_t  g_stillWin = 0;
static uint8_t  g_moveRun = 0;
static bool     g_cooling = false;
static uint32_t g_cooldownUntil = 0;
static uint32_t g_alarmStartMs = 0;
static bool     g_everMoved = false;
static uint32_t g_lastMoveMs = 0;
static uint32_t g_nBase = 0, g_nStaged = 0, g_nNotify = 0;

// perintah serial
static char     g_cmd[24];
static uint8_t  g_cmdLen = 0;
static uint32_t g_cmdLastMs = 0;

// ===========================================================================
// 4. UTIL
// ===========================================================================
static void printHeaders() {
  Serial.println("HDR,S,ms,prob,thr,rssi,motion,ready,label");
  Serial.println("HDR,W,ms,label,mean,max,sd,frac,rssi,rssi_sd,occ,stage,zone_m,zone_conf");
  Serial.println("HDR,EVT,ms,type,info");
}

static void logEvent(uint32_t now, const char *type, const char *info) {
  Serial.printf("EVT,%lu,%s,%s\n", (unsigned long)now, type, info);
}

static const char *currentLabel(uint32_t now) {
  if (g_teaching) return g_teachRec ? g_teachLabel : "prep";
  if (g_fallActive) {
    if ((int32_t)(now - g_fallUntil) >= 0) g_fallActive = false;
    else return "fall";
  }
  return g_label;
}

static void clsName(uint8_t c, char *out, size_t n) {
  if (c == 0) snprintf(out, n, "kosong");
  else snprintf(out, n, "%.3gm", (double)g_clsDist[c]);
}

static uint8_t numTrainedCls() {
  bool has[MAX_CLS];
  for (uint8_t c = 0; c < MAX_CLS; c++) has[c] = false;
  for (uint16_t i = 0; i < g_nTrain; i++) has[g_train[i].cls] = true;
  uint8_t n = 0;
  for (uint8_t c = 0; c < MAX_CLS; c++) if (has[c]) n++;
  return n;
}

// ===========================================================================
// 5. JENDELA DAN FITUR
// ===========================================================================
static void ringReset() { g_rPos = 0; g_rCount = 0; g_sinceHop = 0; }

static void ringPush(float prob, float rssi, bool mov) {
  g_rProb[g_rPos] = prob;
  g_rRssi[g_rPos] = rssi;
  g_rMov[g_rPos]  = mov;
  g_rPos = (uint8_t)((g_rPos + 1) % WIN_N);
  if (g_rCount < WIN_N) g_rCount++;
}

// f[0]=rerata skor, f[1]=skor maks, f[2]=simpangan baku skor, f[3]=porsi sampel di atas ambang,
// f[4]=rerata RSSI (dBm), f[5]=simpangan baku RSSI
static void computeFeatures(float *f) {
  float sum = 0.0f, mx = 0.0f, sumR = 0.0f;
  uint8_t mov = 0;
  for (uint8_t i = 0; i < WIN_N; i++) {
    sum += g_rProb[i];
    if (g_rProb[i] > mx) mx = g_rProb[i];
    sumR += g_rRssi[i];
    if (g_rMov[i]) mov++;
  }
  const float mean  = sum / WIN_N;
  const float meanR = sumR / WIN_N;
  float var = 0.0f, varR = 0.0f;
  for (uint8_t i = 0; i < WIN_N; i++) {
    const float d = g_rProb[i] - mean;
    const float e = g_rRssi[i] - meanR;
    var += d * d;
    varR += e * e;
  }
  f[0] = mean;
  f[1] = mx;
  f[2] = sqrtf(var / WIN_N);
  f[3] = (float)mov / WIN_N;
  f[4] = meanR;
  f[5] = sqrtf(varR / WIN_N);
}

// ===========================================================================
// 6. ZONA JARAK (kNN dari contoh yang kamu ajarkan)
// ===========================================================================
static float dist2(const float *a, const float *b) {
  float s = 0.0f;
  for (uint8_t i = 0; i < NF; i++) {
    const float d = KNN_W[i] * (a[i] - b[i]);
    s += d * d;
  }
  return s;
}

// Mengembalikan nomor kelas, atau -1 kalau tidak ada data. excludeBlk = rekaman yang
// dilewati (untuk pengujian), -1 = tidak ada.
static int knn(const float *f, int excludeBlk, float *conf) {
  float   bd[KNN_K];
  uint8_t bc[KNN_K];
  uint8_t n = 0;
  for (uint16_t i = 0; i < g_nTrain; i++) {
    if ((int)g_train[i].blk == excludeBlk) continue;
    const float d = dist2(f, g_train[i].f);
    uint8_t pos;
    if (n < KNN_K) pos = n++;
    else if (d < bd[KNN_K - 1]) pos = KNN_K - 1;
    else continue;
    while (pos > 0 && bd[pos - 1] > d) { bd[pos] = bd[pos - 1]; bc[pos] = bc[pos - 1]; pos--; }
    bd[pos] = d;
    bc[pos] = g_train[i].cls;
  }
  if (n == 0) { *conf = 0.0f; return -1; }
  float votes[MAX_CLS];
  for (uint8_t c = 0; c < MAX_CLS; c++) votes[c] = 0.0f;
  float total = 0.0f;
  for (uint8_t j = 0; j < n; j++) {
    const float w = 1.0f / (sqrtf(bd[j]) + 0.05f);
    votes[bc[j]] += w;
    total += w;
  }
  int best = 0;
  for (uint8_t c = 1; c < MAX_CLS; c++) if (votes[c] > votes[best]) best = c;
  *conf = votes[best] / total;
  return best;
}

static int classFor(float d) {
  if (d < 0.05f) return 0;
  for (uint8_t c = 1; c < g_nCls; c++) if (fabsf(g_clsDist[c] - d) < 0.05f) return c;
  if (g_nCls >= MAX_CLS) return -1;
  g_clsDist[g_nCls] = d;
  return g_nCls++;
}

static void updateZone(int cls, float conf) {
  g_zoneHist[2] = g_zoneHist[1];
  g_zoneHist[1] = g_zoneHist[0];
  g_zoneHist[0] = cls;
  int pick = g_zoneCls;
  if (cls < 0) pick = -1;
  else if (g_zoneHist[0] == g_zoneHist[1] || g_zoneHist[0] == g_zoneHist[2]) pick = g_zoneHist[0];
  else if (g_zoneHist[1] == g_zoneHist[2]) pick = g_zoneHist[1];
  g_zoneConf = conf;
  if (pick == g_zoneCls) return;
  g_zoneCls = pick;
  if (pick < 0) Serial.println("[ZONA] belum ada model (ajari dulu: t0, t1, t2 ...)");
  else if (pick == 0) Serial.printf("[ZONA] kosong / tidak ada gerakan (%.0f%%)\n", (double)(conf * 100.0f));
  else Serial.printf("[ZONA] orang terdekat ~%.3g m (keyakinan %.0f%%)\n",
                     (double)g_clsDist[pick], (double)(conf * 100.0f));
}

// Peluang mendapat >= k tebakan benar dari n rekaman kalau tebakannya murni kebetulan
// (tiap rekaman benar dengan peluang p). Makin kecil, makin mungkin hasilnya nyata.
static float chanceTail(uint16_t n, uint16_t k, float p) {
  if (k == 0) return 1.0f;
  if (k > n) return 0.0f;
  const float lp = logf(p), lq = logf(1.0f - p);
  float sum = 0.0f;
  for (uint16_t j = k; j <= n; j++) {
    const uint16_t m = (j < n - j) ? j : (uint16_t)(n - j);
    float lc = 0.0f;                                   // log C(n, j)
    for (uint16_t i = 1; i <= m; i++) lc += logf((float)(n - m + i)) - logf((float)i);
    sum += expf(lc + (float)j * lp + (float)(n - j) * lq);
  }
  return sum > 1.0f ? 1.0f : sum;
}

// Uji akurasi zona. Tiap REKAMAN ditahan sebagai data uji (bukan tiap jendela): jendela
// bertetangga saling mirip, jadi menguji per jendela membuat hasil terlihat bagus padahal
// hanya "mengintip". Kesimpulan memakai hitungan per rekaman dan peluang kebetulannya.
static void validateModel() {
  uint8_t nBlk[MAX_CLS];
  for (uint8_t c = 0; c < MAX_CLS; c++) nBlk[c] = 0;
  for (uint16_t i = 0; i < g_nTrain; i++) {
    bool first = true;
    for (uint16_t j = 0; j < i; j++) {
      if (g_train[j].cls == g_train[i].cls && g_train[j].blk == g_train[i].blk) { first = false; break; }
    }
    if (first) nBlk[g_train[i].cls]++;
  }
  uint8_t usable = 0;
  char nm[12];
  for (uint8_t c = 0; c < g_nCls; c++) if (nBlk[c] >= 2) usable++;
  if (usable < 2) {
    Serial.println("[VAL] belum bisa diuji. Perlu minimal 2 kelas yang masing-masing direkam >= 2 kali");
    Serial.println("[VAL] (rekaman terpisah, posisi atau waktu berbeda). Jumlah rekaman saat ini:");
    for (uint8_t c = 0; c < g_nCls; c++) {
      clsName(c, nm, sizeof nm);
      Serial.printf("[VAL]   %s: %u rekaman\n", nm, (unsigned)nBlk[c]);
    }
    return;
  }
  uint16_t cm[MAX_CLS][MAX_CLS];
  memset(cm, 0, sizeof cm);
  uint16_t total = 0, ok = 0;
  uint16_t recTotal = 0, recOk = 0;
  uint16_t recPerCls[MAX_CLS];
  uint16_t tally[MAX_CLS];
  for (uint8_t c = 0; c < MAX_CLS; c++) recPerCls[c] = 0;
  for (uint16_t i = 0; i < g_nTrain;) {
    const uint8_t cls = g_train[i].cls, blk = g_train[i].blk;
    uint16_t j = i;
    while (j < g_nTrain && g_train[j].blk == blk && g_train[j].cls == cls) j++;   // baris [i, j) = satu rekaman
    if (nBlk[cls] >= 2) {
      for (uint8_t c = 0; c < MAX_CLS; c++) tally[c] = 0;
      uint16_t used = 0;
      for (uint16_t r = i; r < j; r++) {
        float conf;
        const int p = knn(g_train[r].f, blk, &conf);
        if (p < 0) continue;
        cm[cls][p]++;
        tally[p]++;
        used++;
        total++;
        if (p == cls) ok++;
      }
      if (used > 0) {
        uint8_t best = 0;
        for (uint8_t c = 1; c < MAX_CLS; c++) if (tally[c] > tally[best]) best = c;
        recTotal++;
        recPerCls[cls]++;
        if (best == cls) recOk++;
      }
    }
    i = j;
  }
  if (total == 0 || recTotal == 0) { Serial.println("[VAL] tidak ada data yang bisa diuji"); return; }
  uint16_t rowSum[MAX_CLS];
  uint16_t maxRow = 0, maxRec = 0;
  for (uint8_t c = 0; c < g_nCls; c++) {
    rowSum[c] = 0;
    for (uint8_t p = 0; p < g_nCls; p++) rowSum[c] += cm[c][p];
    if (rowSum[c] > maxRow) maxRow = rowSum[c];
    if (recPerCls[c] > maxRec) maxRec = recPerCls[c];
  }
  Serial.println("[VAL] baris = kelas sebenarnya, kolom = tebakan (jumlah jendela)");
  Serial.printf("[VAL] %-8s", "");
  for (uint8_t p = 0; p < g_nCls; p++) { clsName(p, nm, sizeof nm); Serial.printf("%8s", nm); }
  Serial.println();
  for (uint8_t c = 0; c < g_nCls; c++) {
    if (rowSum[c] == 0) continue;
    clsName(c, nm, sizeof nm);
    Serial.printf("[VAL] %-8s", nm);
    for (uint8_t p = 0; p < g_nCls; p++) Serial.printf("%8u", (unsigned)cm[c][p]);
    Serial.printf("   benar %.0f%%\n", (double)(100.0f * cm[c][c] / rowSum[c]));
  }
  const float acc = 100.0f * ok / total;
  const float maj = 100.0f * maxRow / total;
  Serial.printf("[VAL] akurasi %.0f%% dari %u jendela. Kalau selalu menebak kelas terbanyak: %.0f%%\n",
                (double)acc, (unsigned)total, (double)maj);
  // Peluang kebetulan: seandainya tiap rekaman ditebak dengan strategi "selalu kelas terbanyak".
  const float pChance = chanceTail(recTotal, recOk, (float)maxRec / (float)recTotal);
  Serial.printf("[VAL] per rekaman: %u dari %u rekaman ditebak benar. Peluang sebanyak itu cuma kebetulan: %.1f%%\n",
                (unsigned)recOk, (unsigned)recTotal, (double)(100.0f * pChance));
  if (pChance < 0.05f && acc > maj) {
    Serial.println("[VAL] KESIMPULAN: zona ini TERBEDAKAN (peluang kebetulan < 5%). Ulangi di posisi lain; hasil bisa turun kalau ruangan berubah.");
  } else {
    Serial.println("[VAL] KESIMPULAN: belum bisa dibedakan dari kebetulan. Tambah rekaman (>= 3 per jarak, di posisi / waktu berbeda).");
    Serial.println("[VAL] Kalau rekaman sudah banyak dan hasilnya tetap begini, satu jalur Wi-Fi belum cukup membedakan zona ini.");
  }
}

static void clearTrain() {
  g_nTrain = 0;
  g_nCls = 1;
  g_block = 0;
  g_teaching = false;
  g_teachRec = false;
  g_teachN = 0;
  g_zoneCls = -1;
  g_zoneConf = 0.0f;
  for (uint8_t i = 0; i < 3; i++) g_zoneHist[i] = -1;
  Serial.println("[TEACH] data ajar dihapus");
}

static void startTeach(const char *arg, uint32_t now) {
  if (g_teaching) { Serial.println("[TEACH] masih merekam, tunggu selesai"); return; }
  char *end = nullptr;
  const float d = strtof(arg, &end);
  if (end == arg || *end != '\0' || !(d >= 0.0f && d <= 20.0f)) {
    Serial.println("[TEACH] format: t<jarak meter>, contoh t1.5  (t0 = ruangan kosong)");
    return;
  }
  if (!sensor.ready() || sensor.threshold() <= 0.0f) {
    Serial.println("[TEACH] sensing belum siap (kalibrasi / Wi-Fi). Coba lagi nanti");
    return;
  }
  if (g_nTrain >= MAX_TRAIN) { Serial.println("[TEACH] memori penuh, ketik clear"); return; }
  if (g_block >= 250) { Serial.println("[TEACH] terlalu banyak rekaman, ketik clear"); return; }
  const int cls = classFor(d);
  if (cls < 0) { Serial.println("[TEACH] kelas jarak sudah penuh (maks 7), ketik clear"); return; }
  g_teaching = true;
  g_teachRec = false;
  g_teachCls = (uint8_t)cls;
  g_teachBlk = ++g_block;
  g_teachN = 0;
  g_teachBeginMs = now + TEACH_LEAD_MS;
  snprintf(g_teachLabel, sizeof g_teachLabel, "t_%.3g", (double)d);
  char nm[12];
  clsName(g_teachCls, nm, sizeof nm);
  Serial.printf("[TEACH] rekaman #%u untuk '%s'. Bersiap %lu detik, lalu merekam %lu detik (x = batal)\n",
                (unsigned)g_teachBlk, nm,
                (unsigned long)(TEACH_LEAD_MS / 1000), (unsigned long)(TEACH_MS / 1000));
  if (cls == 0) Serial.println("[TEACH] Keluar dari ruangan. Ruangan harus kosong dan diam");
  else Serial.println("[TEACH] Berdiri di jarak itu dari ESP32 (posisi mana saja), gerak pelan seperti biasa");
}

static void finishTeach() {
  g_teaching = false;
  g_teachRec = false;
  char nm[12];
  clsName(g_teachCls, nm, sizeof nm);
  Serial.printf("[TEACH] selesai: %u jendela untuk '%s' (rekaman #%u). Total data ajar: %u\n",
                (unsigned)g_teachN, nm, (unsigned)g_teachBlk, (unsigned)g_nTrain);
}

// Rekaman yang tidak selesai dibuang seluruhnya supaya data ajar tetap bersih.
static void abortTeach(const char *why) {
  g_teaching = false;
  g_teachRec = false;
  g_nTrain = (uint16_t)(g_nTrain - g_teachN);   // baris rekaman ini selalu yang terakhir
  g_teachN = 0;
  while (g_nCls > 1) {                          // kelas baru yang kosong ikut dibuang
    bool has = false;
    for (uint16_t i = 0; i < g_nTrain; i++) if (g_train[i].cls == g_nCls - 1) { has = true; break; }
    if (has) break;
    g_nCls--;
  }
  Serial.printf("[TEACH] dibatalkan: %s (rekaman dibuang)\n", why);
}

// ===========================================================================
// 7. PIPELINE DASAR: kehadiran -> pemicu -> verifikasi diam -> alarm lokal
//    BASELINE = "satu ambang" (tiap pemicu dihitung). STAGED = lolos verifikasi diam.
// ===========================================================================
static void toIdle(uint32_t now, uint8_t cooldownS) {
  alarmLokal(false);
  g_stage = STG_IDLE;
  g_rearm = false;
  if (cooldownS) {
    g_cooling = true;
    g_cooldownUntil = now + (uint32_t)cooldownS * 1000U;
  }
}


// ===== Notifikasi Telegram =====
// Pesan masuk antrean lalu dikirim oleh task terpisah, jadi tombol batal tetap terbaca
// selagi mengirim, dan pesan dicoba lagi kalau Wi-Fi / internet putus.
struct PesanTg { char teks[360]; uint32_t idAlarm; };   // idAlarm != 0: pesan pertama sebuah alarm
static volatile uint32_t g_idAlarm = 0;     // nomor alarm yang aktif
static volatile uint32_t g_tglAlarm = 0;    // jam server Telegram saat pesan alarm terkirim
static volatile uint32_t g_idRespons = 0;   // nomor alarm yang sudah dijawab penolong
static QueueHandle_t g_antreanTg = nullptr;

static String urlEncode(const String &in) {
  String out;
  const char *hex = "0123456789ABCDEF";
  for (size_t i = 0; i < in.length(); i++) {
    unsigned char c = (unsigned char)in[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
    else if (c == ' ') out += '+';
    else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
  }
  return out;
}

// Sudah diisi atau masih tulisan contoh? (lihat bagian ISI DI SINI di atas file)
static bool tgConfigured() {
  return TG_BOT_TOKEN[0] != '\0' && strncmp(TG_BOT_TOKEN, "TEMPEL", 6) != 0 &&
         TG_CHAT_ID[0] != '\0' && strcmp(TG_CHAT_ID, "@NAMA_KANAL_KAMU") != 0;
}

// Ambil teks "description" dari balasan Telegram (tanpa library JSON). Kosong kalau tidak ada.
static String tgDescription(const String &resp) {
  int p = resp.indexOf("\"description\":\"");
  if (p < 0) return String("");
  p += 15;
  int q = resp.indexOf('"', p);
  if (q < 0) q = (int)resp.length();
  return resp.substring(p, q);
}

static uint32_t angkaJson(const String &s, const char *kunciJson) {
  const int p = s.indexOf(kunciJson);
  return p < 0 ? 0 : (uint32_t)strtoul(s.c_str() + p + strlen(kunciJson), nullptr, 10);
}

// Benar bila balasan getUpdates berisi "a" dari kanal/grup tujuan, dikirim sesudah pesan alarm.
static bool adalahResponsPenolong(const String &u) {
  String asal = String(TG_CHAT_ID);
  if (asal[0] == '-' || isdigit((unsigned char)asal[0])) asal = String("\"chat\":{\"id\":") + asal + ",";
  else asal = String("\"username\":\"") + (asal[0] == '@' ? asal.substring(1, asal.length()) : asal) + "\"";
  const bool isiA = u.indexOf("\"text\":\"a\"") >= 0 || u.indexOf("\"text\":\"A\"") >= 0;
  return isiA && u.indexOf(asal.c_str()) >= 0 && g_tglAlarm != 0 && angkaJson(u, "\"date\":") >= g_tglAlarm;
}

// Ambil satu pesan masuk. true = ada pesan (langsung ambil berikutnya).
static bool cekBalasan() {
  static uint32_t offset = 0;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient https;
  String url = String("https://api.telegram.org/bot") + TG_BOT_TOKEN +
               "/getUpdates?limit=1&allowed_updates=%5B%22message%22%2C%22channel_post%22%5D&offset=" +
               String(offset);
  if (!https.begin(client, url)) return false;
  const int rc = https.GET();
  const String u = (rc == 200) ? https.getString() : String("");
  https.end();
  if (rc != 200) { Serial.printf("[TG] cek balasan gagal rc=%d\n", rc); return false; }
  const uint32_t id = angkaJson(u, "\"update_id\":");
  if (id == 0) return false;
  offset = id + 1;
  if (adalahResponsPenolong(u)) g_idRespons = g_idAlarm;
  return true;
}

// Satu kali percobaan kirim. true = selesai (terkirim, atau ditolak permanen), false = coba lagi.
static bool kirimTelegram(const char *teks, uint32_t idAlarm) {
  WiFiClientSecure client;
  client.setInsecure();               // cukup untuk prototipe; token tetap rahasia
  HTTPClient https;
  String url = String("https://api.telegram.org/bot") + TG_BOT_TOKEN + "/sendMessage";
  String chat = String(TG_CHAT_ID);
  if (isalpha((unsigned char)chat[0])) chat = String("@") + chat;   // lupa tanda @ -> ditambahkan
  String body = String("chat_id=") + urlEncode(chat) + "&text=" + urlEncode(String(teks));
  if (!https.begin(client, url)) { Serial.println("[TG] begin gagal"); return false; }
  https.addHeader("Content-Type", "application/x-www-form-urlencoded");
  const int rc = https.POST(body);
  const String resp = (rc > 0) ? https.getString() : String("");
  https.end();
  Serial.printf("[TG] POST rc=%d ms=%lu\n", rc, (unsigned long)millis());
  if (rc == 200 && idAlarm != 0 && idAlarm == g_idAlarm) g_tglAlarm = angkaJson(resp, "\"date\":");
  if (rc == 200) { Serial.printf("[TG] OK, terkirim ke %s\n", chat.c_str()); return true; }
  Serial.printf("[TG] GAGAL: %s\n", tgDescription(resp).c_str());
  if (rc == 400 || rc == 401 || rc == 403 || rc == 404) {
    Serial.println("[TG] cek token, nama kanal, dan status ADMIN bot. Pesan ini dibuang");
    return true;
  }
  return false;   // tidak tersambung / server sibuk
}

static void tugasTelegram(void *) {
  static PesanTg p;
  for (;;) {
    if (xQueueReceive(g_antreanTg, &p, pdMS_TO_TICKS(2000)) == pdTRUE) {
      while (WiFi.status() != WL_CONNECTED || !kirimTelegram(p.teks, p.idAlarm)) vTaskDelay(pdMS_TO_TICKS(5000));
    } else if (g_stage == STG_ALARM && g_idRespons != g_idAlarm && WiFi.status() == WL_CONNECTED) {
      while (cekBalasan() && g_idRespons != g_idAlarm) vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}

static void antreTelegram(const char *teks, uint32_t idAlarm = 0) {
  if (!tgConfigured()) { Serial.println("[TG] token / tujuan belum diisi, notifikasi batal"); return; }
  PesanTg p;
  snprintf(p.teks, sizeof p.teks, "%s", teks);
  p.idAlarm = idAlarm;
  if (g_antreanTg == nullptr || xQueueSend(g_antreanTg, &p, 0) != pdTRUE)
    Serial.println("[TG] antrean penuh, pesan tidak masuk");
}

// Jam WIB dari internet (NTP).
static void jamSekarang(char *out, size_t n) {
  struct tm t;
  if (getLocalTime(&t, 0)) strftime(out, n, "%H:%M:%S WIB, %d-%m-%Y", &t);
  else snprintf(out, n, "(jam belum tersinkron)");
}

static char g_jamJatuh[40] = "";
static uint32_t g_ulangMs = 0;
static uint16_t g_pesanKe = 1;

static const char *g_sebab = "";
static bool g_responsDibalas = false;

static void mulaiAlarm(uint32_t now, bool dariTimer) {
  g_stage = STG_ALARM;
  g_alarmStartMs = now;
  g_ulangMs = now;
  g_pesanKe = 1;
  timerStop();
  tarikKunci(now);             // alarm apa pun: kunci ditarik
  g_tglAlarm = 0;
  g_idAlarm = g_idAlarm + 1;
  g_responsDibalas = false;
  g_sebab = dariTimer ? "pintu terkunci melewati batas waktu" : "korban diduga jatuh";
  alarmLokal(true);
  g_nNotify++;
  jamSekarang(g_jamJatuh, sizeof g_jamJatuh);
  char m[360];
  snprintf(m, sizeof m,
           "\U0001F6A8 DARURAT: %s\n\nLokasi: %s\nWaktu: %s\n\n"
           "Mohon segera cek. Balas a bila kamu menuju lokasi. Hubungi 119 bila perlu bantuan medis.",
           dariTimer ? "BATAS WAKTU KAMAR MANDI HABIS" : "KORBAN DIDUGA JATUH", LOKASI, g_jamJatuh);
  logEvent(now, "NOTIFY", "pesan pertama");
  antreTelegram(m, g_idAlarm);
}

// Kabar pintu. Dilewati kalau antrean sedang menumpuk, supaya tempat untuk pesan alarm tetap ada.
static void kabarPintu() {
  if (g_kabarPintu == 0) return;
  g_kabarPintu = 0;
  if (!NOTIF_PINTU || uxQueueMessagesWaiting(g_antreanTg) >= 2) return;
  char jam[40], m[360];
  jamSekarang(jam, sizeof jam);
  snprintf(m, sizeof m, "\U0001F6BF Ada orang di kamar mandi.\n\nLokasi: %s\nPada: %s", LOKASI, jam);
  antreTelegram(m);
}

// Penolong membalas "a": konfirmasi sekali. Buzzer tetap menyala sampai tombol ditekan.
static void cekRespons(uint32_t now) {
  if (g_stage != STG_ALARM || g_responsDibalas || g_idRespons != g_idAlarm) return;
  g_responsDibalas = true;
  logEvent(now, "RESPONS", "penolong menuju lokasi");
  antreTelegram("\U0001F3C3 Respons diterima: ada penolong yang menuju lokasi. "
                "Alarm tetap menyala sampai tombol di lokasi ditekan.");
}

// Dipanggil tiap loop(): ulangi notifikasi selama alarm belum dimatikan.
static void alarmUlang(uint32_t now) {
  if (g_stage != STG_ALARM || (BERHENTI_SAAT_DIBALAS && g_responsDibalas)) return;
  if (now - g_ulangMs < (uint32_t)ULANG_S * 1000U) return;
  g_ulangMs = now;
  if (uxQueueMessagesWaiting(g_antreanTg) > 0) return;   // jangan menumpuk saat internet putus
  g_nNotify++;
  char m[360];
  snprintf(m, sizeof m,
           "\U0001F6A8 PERINGATAN ke-%u: ALARM MASIH MENYALA\n\nLokasi: %s\n"
           "Kejadian: %s, sejak %s.\n\nSegera datangi lokasi (balas a).",
           (unsigned)++g_pesanKe, LOKASI, g_sebab, g_jamJatuh);
  logEvent(now, "NOTIFY", "pesan diulang");
  antreTelegram(m);
}

static void pipelineStep(uint32_t now, const float *f) {
  const float frac = f[3];
  const bool moving = frac >= MOVE_FRAC;
  if (moving) { g_lastMoveMs = now; g_everMoved = true; }
  if (g_cooling && (int32_t)(now - g_cooldownUntil) >= 0) g_cooling = false;
  char info[48];
  switch (g_stage) {
    case STG_IDLE:
      if (!moving) g_rearm = true;
      if (!g_cooling && g_rearm && frac >= TRIG_FRAC) {
        g_nBase++;
        g_rearm = false;
        snprintf(info, sizeof info, "frac=%.2f", (double)frac);
        logEvent(now, "BASELINE_TRIGGER", info);
        g_stage = STG_BURST;
        g_burstWin = 1;
      }
      break;
    case STG_BURST:
      if (!moving) {
        g_stage = STG_VERIFY;
        g_stillWin = 1;
        g_moveRun = 0;
        logEvent(now, "VERIFY_START", "gerakan berhenti");
      } else if (++g_burstWin > MAX_BURST_WIN) {
        logEvent(now, "ACTIVITY", "gerakan terlalu lama (bukan jatuh)");
        toIdle(now, 0);
      }
      break;
    case STG_VERIFY:
      if (moving) {
        if (++g_moveRun >= 2) { logEvent(now, "VERIFY_CANCEL", "bergerak lagi"); toIdle(now, 0); }
      } else {
        g_moveRun = 0;
        if (++g_stillWin >= VERIFY_S) {
          g_nStaged++;
          logEvent(now, "ALARM_START", "diam setelah gerakan singkat");
          mulaiAlarm(now, false);
        }
      }
      break;
    case STG_ALARM:
      break;   // buzzer + LED tetap menyala sampai dibatalkan
  }
}

static void cancelAlarm(uint32_t now) {
  if (g_stage == STG_ALARM) {
    logEvent(now, "ALARM_CANCELLED", "tombol batal");
    toIdle(now, COOLDOWN_S);
    char jam[40], m[360];
    jamSekarang(jam, sizeof jam);
    char tambahan[48] = "";
    if (g_pintuTertutup) {   // pintu masih tertutup: kunci lagi dengan waktu tambahan
      timerMulai(now, TAMBAH_MENIT);
      snprintf(tambahan, sizeof tambahan, ", waktu ditambah %g menit", (double)TAMBAH_MENIT);
    }
    snprintf(m, sizeof m,
             "\u2705 Korban sudah ditolong. Alarm dimatikan di lokasi%s.\n\nLokasi: %s\nPada: %s\n"
             "Bila belum ada yang memastikan, tetap cek korban.",
             tambahan, LOKASI, jam);
    antreTelegram(m);
  }
  else if (g_stage == STG_VERIFY) { logEvent(now, "VERIFY_CANCEL", "tombol batal"); toIdle(now, 0); }
  else Serial.println("[CMD] tidak ada alarm yang aktif");
}

// ===========================================================================
// 8. SATU JENDELA SELESAI (tiap 1 detik)
// ===========================================================================
static void onWindow(uint32_t now) {
  float f[NF];
  computeFeatures(f);

  float conf = 0.0f;
  int cls = -1;
  if (!g_teaching && numTrainedCls() >= 2) cls = knn(f, -1, &conf);
  if (!g_teaching) updateZone(cls, conf);

  bool teachDone = false;
  if (g_teaching) {
    if (g_teachRec) {
      if (g_nTrain < MAX_TRAIN) {
        TrainRow &r = g_train[g_nTrain++];
        for (uint8_t i = 0; i < NF; i++) r.f[i] = f[i];
        r.cls = g_teachCls;
        r.blk = g_teachBlk;
        g_teachN++;
      }
      teachDone = (g_nTrain >= MAX_TRAIN) || (now - g_teachBeginMs >= TEACH_MS);
    }
  } else {
    pipelineStep(now, f);
  }

  const bool occ = g_everMoved && (now - g_lastMoveMs) < (uint32_t)OCC_S * 1000U;
  double zm = -1.0;
  if (g_zoneCls == 0) zm = 0.0;
  else if (g_zoneCls > 0) zm = (double)g_clsDist[g_zoneCls];
  Serial.printf("W,%lu,%s,%.3f,%.3f,%.3f,%.2f,%.1f,%.2f,%d,%s,%.2f,%.2f\n",
                (unsigned long)now, currentLabel(now),
                (double)f[0], (double)f[1], (double)f[2], (double)f[3],
                (double)f[4], (double)f[5], occ ? 1 : 0, kStageName[g_stage],
                zm, (double)g_zoneConf);

  if (teachDone) {
    const bool full = (g_nTrain >= MAX_TRAIN);
    finishTeach();
    if (full) Serial.println("[TEACH] memori penuh, ketik clear kalau mau mulai ulang");
  }
}

static void sampleTick(uint32_t now) {
  const bool  rd   = sensor.ready();
  const float prob = sensor.movement();
  const float thr  = sensor.threshold();
  const bool  deb  = sensor.motion();
  const int   rssi = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : -100;

  if (g_showS) {
    Serial.printf("S,%lu,%.3f,%.3f,%d,%d,%d,%s\n", (unsigned long)now,
                  (double)prob, (double)thr, rssi, deb ? 1 : 0, rd ? 1 : 0, currentLabel(now));
  }
  if (!rd || thr <= 0.0f) {
    ringReset();
    if (g_teaching) abortTeach("sensing tidak siap");
    return;
  }
  if (g_teaching && !g_teachRec && (int32_t)(now - g_teachBeginMs) >= 0) {
    g_teachRec = true;
    ringReset();   // jendela pertama hanya berisi sampel setelah rekaman mulai
    Serial.println("[TEACH] REKAM sekarang");
  }
  ringPush(prob, (float)rssi, prob > thr);
  g_sinceHop++;
  if (g_rCount == WIN_N && g_sinceHop >= HOP_N) {
    g_sinceHop = 0;
    onWindow(now);
  }
}

// ===========================================================================
// 9. PERINTAH SERIAL
// ===========================================================================
static void printHelp() {
  Serial.println("[HELP] t<jarak>  ajari zona (t0 = kosong, t0.5, t1, t2 ...): 8 dtk bersiap + 20 dtk rekam, ulangi 3x per jarak");
  Serial.println("[HELP] x         batalkan rekaman ajar    v  uji akurasi zona    clear  hapus data ajar");
  Serial.println("[HELP] l<nama>   label rekaman (lwalk, lsit ...), 'l' saja = hapus label");
  Serial.println("[HELP] f         tandai jatuh simulasi (5 dtk)    a  tombol batal alarm");
  Serial.println("[HELP] tg        kirim notifikasi Telegram percobaan sekarang");
  Serial.println("[HELP] s1 / s0   baris S hidup / mati    h  cetak header CSV");
}

static void printStatus(uint32_t now) {
  Serial.printf("[STATUS] siap=%d wifi=%d rssi=%d thr=%.3f label=%s tahap=%s\n",
                (int)sensor.ready(), (int)WiFi.status(), WiFi.RSSI(),
                (double)sensor.threshold(), currentLabel(now), kStageName[g_stage]);
  uint16_t cnt[MAX_CLS];
  for (uint8_t c = 0; c < MAX_CLS; c++) cnt[c] = 0;
  for (uint16_t i = 0; i < g_nTrain; i++) cnt[g_train[i].cls]++;
  char nm[12];
  Serial.printf("[STATUS] data ajar %u/%u jendela:", (unsigned)g_nTrain, (unsigned)MAX_TRAIN);
  for (uint8_t c = 0; c < g_nCls; c++) {
    clsName(c, nm, sizeof nm);
    Serial.printf(" %s=%u", nm, (unsigned)cnt[c]);
  }
  Serial.println();
  Serial.printf("[STATUS] kejadian: BASELINE=%lu STAGED=%lu NOTIFY=%lu\n",
                (unsigned long)g_nBase, (unsigned long)g_nStaged, (unsigned long)g_nNotify);
  Serial.printf("[STATUS] setelan: pemicu>=%.2f diam<%.2f verifikasi=%us alarm=%us\n",
                (double)TRIG_FRAC, (double)MOVE_FRAC, (unsigned)VERIFY_S, (unsigned)ULANG_S);
}

static void setLabel(const char *arg) {
  char tmp[12];
  uint8_t n = 0;
  for (; *arg && n < sizeof(tmp) - 1; arg++) {
    const char c = *arg;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') tmp[n++] = c;
  }
  tmp[n] = '\0';
  if (n == 0) strcpy(g_label, "none");
  else strcpy(g_label, tmp);
  Serial.printf("[CMD] label = %s\n", g_label);
}

static void runCmd(uint32_t now) {
  g_cmd[g_cmdLen] = '\0';
  g_cmdLen = 0;
  const char c0 = g_cmd[0];
  if (strcmp(g_cmd, "tg") == 0) antreTelegram("UJI SISTEM (bukan keadaan darurat). Notifikasi alat berfungsi.");   // harus sebelum cabang 't' (t<jarak>)
  else if (c0 == 't') startTeach(g_cmd + 1, now);
  else if (c0 == 'l') setLabel(g_cmd + 1);
  else if (strcmp(g_cmd, "clear") == 0) clearTrain();
  else if (strcmp(g_cmd, "s1") == 0) { g_showS = true;  Serial.println("[CMD] baris S hidup"); }
  else if (strcmp(g_cmd, "s0") == 0) { g_showS = false; Serial.println("[CMD] baris S mati"); }
  else if (strcmp(g_cmd, "buz") == 0) alarmLokalTes(now);
  else Serial.printf("[CMD] tidak dikenal: %s (ketik ? untuk bantuan)\n", g_cmd);
}

static bool isQuickCmd(char c) {
  return c == '?' || c == 'f' || c == 'a' || c == 'v' || c == 'h' || c == 'x';
}

static void pollSerial(uint32_t now) {
  while (Serial.available() > 0) {
    const char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (g_cmdLen) runCmd(now);
      continue;
    }
    if (g_cmdLen == 0 && isQuickCmd(c)) {
      if (c == '?') { printHelp(); printStatus(now); }
      else if (c == 'f') {
        g_fallActive = true;
        g_fallUntil = now + FALL_PULSE_MS;
        logEvent(now, "MARK_FALL", "label fall 5 dtk");
      }
      else if (c == 'a') cancelAlarm(now);
      else if (c == 'v') validateModel();
      else if (c == 'h') printHeaders();
      else if (c == 'x') {
        if (g_teaching) abortTeach("dibatalkan pengguna");
        else Serial.println("[CMD] tidak ada rekaman ajar yang berjalan");
      }
      continue;
    }
    if (g_cmdLen < sizeof(g_cmd) - 1) g_cmd[g_cmdLen++] = c;
    g_cmdLastMs = now;
  }
  // tanpa line ending: jalankan setelah 0,5 detik tidak ada ketikan
  if (g_cmdLen && now - g_cmdLastMs > 500) runCmd(now);
}

// ===========================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  alarmLokalInit();
  timerPintuInit();
  g_antreanTg = xQueueCreate(6, sizeof(PesanTg));
  xTaskCreate(tugasTelegram, "telegram", 12288, nullptr, 1, nullptr);

  Serial.println();
  Serial.println("# === ESPectre: pencatat riset + zona jarak + pipeline jatuh dasar ===");
  Serial.println("# Ketik ? untuk bantuan. Setelah reset, jaga ruangan diam 10-30 detik (kalibrasi).");
  printHeaders();

  sensor.onReady([](bool ready) {
    Serial.println(ready ? "[SENSE] ready" : "[SENSE] not ready");
  });
  sensor.onMotion([](bool motion) {
    Serial.println(motion ? "[SENSE] motion detected" : "[SENSE] idle");
  });
  sensor.onFault([](const char *message) {
    Serial.printf("[SENSE] fault: %s\n", message);
    tarikKunci(millis());   // ada yang salah: buka kunci
  });

  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_STA);

  bool anyNet = false;
  for (uint8_t i = 0; i < 5; i++) if (netUsable(i)) anyNet = true;
  if (!anyNet) Serial.println("[NET] PERHATIAN: kNetworks masih kosong. Isi Wi-Fi di slot 1, lalu upload ulang");
  if (tgConfigured()) Serial.printf("[TG] notifikasi akan dikirim ke %s (ketik tg untuk mencoba)\n", TG_CHAT_ID);
  else Serial.println("[TG] PERHATIAN: token / tujuan Telegram belum diisi (bagian ISI DI SINI di atas file)");

  netNextAfter(4);   // mulai dari index 0
  configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com");   // WIB = UTC+7
  g_started = sensor.begin();   // dipanggil setelah WiFi.begin()
  g_lastBegin = millis();
  if (!g_started) Serial.println("[SENSE] begin() gagal, akan dicoba lagi");

  g_lastSample = millis();
}

void loop() {
  netLoop();
  sensor.loop();

  const uint32_t now = millis();
  if (!g_started && now - g_lastBegin >= 5000) {
    g_lastBegin = now;
    g_started = sensor.begin();
    if (g_started) Serial.println("[SENSE] begin() berhasil");
  }

  pollSerial(now);
  alarmLokalLoop(now);
  if (tombolBatalDitekan(now)) cancelAlarm(now);
  if (tombolTambahDitekan(now)) {
    if (g_stage == STG_ALARM) cancelAlarm(now);   // batalkan + tambah waktu
    else timerTambah(now);
  }
  if (timerPintuLoop(now) && g_stage != STG_ALARM) mulaiAlarm(now, true);
  cekRespons(now);
  kabarPintu();

  // LED berkedip = pakai baterai. Saat alarm, LED tetap menyala terus.
  const bool baterai = pakaiBaterai(now);
  if (!g_alarmLokalOn && g_alarmTesSampai == 0)
    digitalWrite(PIN_LED_ALARM, (baterai && (now / 500) % 2) != LED_AKTIF_LOW ? HIGH : LOW);
  alarmUlang(now);

  if (now - g_lastSample >= SAMPLE_MS) {
    g_lastSample = now;
    sampleTick(now);
  }
  delay(2);
}
