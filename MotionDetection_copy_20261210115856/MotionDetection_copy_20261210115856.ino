// SPDX-License-Identifier: GPL-3.0-only
// Commercial licensing available under separate agreement; see LICENSING.md.
//
// Motion + estimasi jarak orang terdekat dari Wi-Fi CSI.
//  - 5 network tersimpan, dicoba bergiliran (12 s per network, non-blocking)
//  - estimasi jarak dicetak 5 Hz (tiap 200 ms)
//
// Output CSV: DIST,<ms>,<meter>,<score>,<threshold>,<motion>,<ready>
// meter = -1 kalau sensing belum siap (masih kalibrasi / belum konek WiFi)

#include <WiFi.h>
#include <ESPectre.h>
#include <math.h>

ESPectre sensor;

// ===========================================================================
// 1. LIMA NETWORK TERSIMPAN
//    Isi slot 2..5. Slot kosong ("") dilewati.
// ===========================================================================
struct Net {
  const char *ssid;
  const char *pass;
};

static const Net kNetworks[5] = {
  {"GANTI_NAMA_WIFI", "GANTI_PASSWORD_WIFI"},
  {"", ""},  // slot 2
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
// 2. JARAK ORANG TERDEKAT (estimasi), 5 Hz
//
// r = movement() / threshold()
//   r <  0.8 -> di bawah ambang gerak, jauh
//   r ~= 1.0 -> tepat di ambang, sekitar 2 m (default)
//   r >  2.5 -> gangguan kuat, dekat
//
// KALIBRASI: jalankan sketch, tekan 'c' (mode CAL), berdiri di 0.5 / 1 / 2 / 3 / 5 m,
// catat nilai "score" di tiap posisi. Lalu ganti anchor di bawah supaya
// tiap r benar-benar mewakili jarak yang kamu ukur.
// ===========================================================================
struct Anchor { float r; float meter; };

static const Anchor kAnchors[] = {
  //  r      meter
  {0.30f,  8.00f},
  {0.50f,  5.00f},
  {0.80f,  3.00f},
  {1.00f,  2.00f},
  {1.50f,  1.30f},
  {2.50f,  0.90f},
  {4.00f,  0.55f},
  {8.00f,  0.30f},
};
static const uint8_t kAnchorCount = sizeof(kAnchors) / sizeof(kAnchors[0]);

static const uint32_t SAMPLE_MS = 200;    // 5 Hz
static const float    EMA_ALPHA = 0.35f;  // smoothing
static const uint8_t  WINDOW_N  = 10;     // 10 x 200 ms = 2 s

static float    g_ema       = -1.0f;
static float    g_ring[WINDOW_N];
static uint8_t  g_ringCount = 0;
static uint8_t  g_ringPos   = 0;
static uint32_t g_lastSample = 0;
static bool     g_calMode   = false;

static float distFromRatio(float r) {
  if (r <= kAnchors[0].r) return kAnchors[0].meter;
  if (r >= kAnchors[kAnchorCount - 1].r) return kAnchors[kAnchorCount - 1].meter;

  for (uint8_t i = 1; i < kAnchorCount; i++) {
    if (r <= kAnchors[i].r) {
      const float r0 = kAnchors[i - 1].r, r1 = kAnchors[i].r;
      const float m0 = kAnchors[i - 1].meter, m1 = kAnchors[i].meter;
      const float t = (logf(r) - logf(r0)) / (logf(r1) - logf(r0));
      return m0 + t * (m1 - m0);
    }
  }
  return kAnchors[kAnchorCount - 1].meter;
}

static void ringPush(float v) {
  g_ring[g_ringPos] = v;
  g_ringPos = (uint8_t)((g_ringPos + 1) % WINDOW_N);
  if (g_ringCount < WINDOW_N) g_ringCount++;
}

static float ringMin() {
  if (g_ringCount == 0) return -1.0f;
  float m = g_ring[0];
  for (uint8_t i = 1; i < g_ringCount; i++) if (g_ring[i] < m) m = g_ring[i];
  return m;
}

static void sampleDistance() {
  const uint32_t now   = millis();
  const bool     rd    = sensor.ready();
  const float    score = sensor.movement();
  const float    thr   = sensor.threshold();
  const bool     mov   = sensor.motion();

  if (g_calMode) {
    Serial.printf("CAL,%lu,%.3f,%.3f,%d\n",
                  (unsigned long)now, score, thr, (int)rd);
    return;
  }

  if (!rd || thr <= 0.0f) {
    Serial.printf("DIST,%lu,-1,%.3f,%.3f,%d,%d\n",
                  (unsigned long)now, score, thr, (int)mov, (int)rd);
    return;
  }

  const float r = score / thr;
  const float d = distFromRatio(r);

  g_ema = (g_ema < 0.0f) ? d : (g_ema + EMA_ALPHA * (d - g_ema));
  ringPush(g_ema);

  Serial.printf("DIST,%lu,%.2f,%.3f,%.3f,%d,%d\n",
                (unsigned long)now, ringMin(), score, thr, (int)mov, (int)rd);
}

// ===========================================================================
void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println();
  Serial.println(F("=== ESPectre: 5 network + jarak orang terdekat (5 Hz) ==="));
  Serial.println(F("CSV: DIST,ms,meter,score,threshold,motion,ready"));
  Serial.println(F("key: 'c' = mode kalibrasi, '?' = status"));

  sensor.onReady([](bool ready) {
    Serial.println(ready ? "[SENSE] ready" : "[SENSE] not ready");
  });
  sensor.onMotion([](bool motion) {
    Serial.println(motion ? "[SENSE] motion detected" : "[SENSE] idle");
  });
  sensor.onFault([](const char *message) {
    Serial.printf("[SENSE] fault: %s\n", message);
  });

  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_STA);

  netNextAfter(4);   // mulai dari index 0
  sensor.begin();    // dipanggil setelah WiFi.begin()

  g_lastSample = millis();
}

void loop() {
  netLoop();
  sensor.loop();

  while (Serial.available() > 0) {
    const char c = (char)Serial.read();
    if (c == 'c' || c == 'C') {
      g_calMode = !g_calMode;
      Serial.printf("[CMD] kalibrasi %s\n", g_calMode ? "ON" : "OFF");
    } else if (c == '?') {
      Serial.printf("[STATUS] wifi=%d net=%u rssi=%d ready=%d motion=%d score=%.3f thr=%.3f dist=%.2f\n",
                    (int)WiFi.status(), (unsigned)g_netIdx, WiFi.RSSI(),
                    (int)sensor.ready(), (int)sensor.motion(),
                    sensor.movement(), sensor.threshold(), g_ema);
    }
  }

  const uint32_t now = millis();
  if (now - g_lastSample >= SAMPLE_MS) {
    g_lastSample = now;
    sampleDistance();
  }
}