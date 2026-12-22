/*
  ESP32-C3 Super Mini smartwatch
  - 0.96" SSD1306 OLED (I2C) + 2 buttons
  - Screens: digital clock, analog clock, weather, animated face

  Arduino IDE settings:
    Board            : ESP32C3 Dev Module
    USB CDC On Boot  : Enabled
*/

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <time.h>

// ---------- settings ----------
const char* WIFI_SSID = "GANTI_NAMA_WIFI";
const char* WIFI_PASS = "GANTI_PASSWORD_WIFI";
const long  GMT_OFFSET = 7 * 3600;                          // WIB (UTC+7)
const unsigned long SCREEN_TIMEOUT  = 30000;                // screen stays on for 30 seconds
const unsigned long WEATHER_REFRESH = 30UL * 60UL * 1000UL; // update weather every 30 minutes

// ---------- pins (ESP32-C3 Super Mini: use the GPIO numbers printed on the board) ----------
const int PIN_SDA = 8;   // OLED SDA
const int PIN_SCL = 9;   // OLED SCL
const int BTN_A   = 4;   // right button (other leg to GND)
const int BTN_B   = 3;   // left button  (other leg to GND)

Adafruit_SSD1306 display(128, 64, &Wire, -1);

// moods of the animated face
enum { MOOD_HAPPY, MOOD_CURIOUS, MOOD_JOY, MOOD_SQUINT, MOOD_SURPRISED, MOOD_SLEEPY,
       MOOD_ANGRY, MOOD_SAD, MOOD_LOVE, MOOD_WINK, NUM_MOODS };

const int NUM_FACES = 4;      // 0 digital, 1 analog, 2 weather, 3 animated face
int face = 0;
bool screenOn = true;
unsigned long lastActive = 0;
bool lastA = HIGH, lastB = HIGH;
unsigned long bHeldSince = 0;

// location (default = Madiun, replaced by the IP lookup)
float locLat = -7.63, locLon = 111.52;
String cityName = "Madiun";

// weather cache
bool haveWeather = false;
float wxTemp = 0;
int wxCode = 0;
unsigned long lastWeather = 0;

// animated face state
int mood = MOOD_HAPPY, pendingMood = MOOD_HAPPY;
bool moodSwapPending = false, blinking = false;
float lookX = 0, lookY = 0, lookTX = 0, lookTY = 0, bounce = 0;
float tilt = 0, tiltV = 0, tiltTarget = 0;   // head tilt in degrees (with a little spring)
unsigned long nextLook = 0, nextBlink = 0, blinkStart = 0, nextMood = 0;

void showMsg(const char* line1, const char* line2 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println(line1);
  display.println(line2);
  display.display();
}

// ---------- WiFi, time, location, weather ----------

bool connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);   // fixes WiFi problems on many C3 Super Mini boards
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);   // set again after begin (some versions reset it)
  unsigned long t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) delay(250);
  return WiFi.status() == WL_CONNECTED;
}

void wifiOff() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

void syncTime() {
  showMsg("Connecting WiFi...", WIFI_SSID);
  if (!connectWiFi()) {
    showMsg("WiFi FAILED", "Check name/pass/2.4G");
    delay(3000);
    wifiOff();
    return;
  }

  showMsg("WiFi OK", "Getting time...");
  configTime(GMT_OFFSET, 0, "pool.ntp.org", "time.google.com");
  unsigned long t = millis();
  while (time(nullptr) < 100000 && millis() - t < 15000) delay(200);

  if (time(nullptr) < 100000) showMsg("NTP FAILED", "Hold left to retry");
  else showMsg("Time synced!");
  delay(1500);
  wifiOff();
}

// find your approximate location from your public IP (WiFi must be on)
bool fetchLocation() {
  bool ok = false;
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(6000);
  if (http.begin(client, "http://ip-api.com/json/?fields=status,city,lat,lon")) {
    if (http.GET() == 200) {
      String p = http.getString();
      int ci = p.indexOf("\"city\":\"");
      int la = p.indexOf("\"lat\":");
      int lo = p.indexOf("\"lon\":");
      if (p.indexOf("success") >= 0 && ci >= 0 && la >= 0 && lo >= 0) {
        int s = ci + 8;
        int e = p.indexOf('"', s);
        String name = p.substring(s, e);
        if (name.length() > 11) name = name.substring(0, 11);
        if (name.length() > 0) cityName = name;
        locLat = p.substring(la + 6).toFloat();
        locLon = p.substring(lo + 6).toFloat();
        ok = true;
      }
    }
    http.end();
  }
  return ok;
}

bool fetchWeather() {
  showMsg("Updating weather...");
  if (!connectWiFi()) {
    showMsg("WiFi FAILED");
    delay(2000);
    wifiOff();
    return false;
  }

  showMsg("Finding location...");
  fetchLocation();   // if this fails, the last known location is used

  showMsg("Getting weather...", cityName.c_str());
  bool ok = false;
  {
    String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(locLat, 2) +
                 "&longitude=" + String(locLon, 2) +
                 "&current=temperature_2m,weather_code&timezone=auto";
    WiFiClientSecure client;
    client.setInsecure();               // no certificate check (fine for weather)
    HTTPClient http;
    http.setTimeout(8000);
    if (http.begin(client, url)) {
      int code = http.GET();
      if (code == 200) {
        String p = http.getString();
        int c  = p.indexOf("\"current\":{");
        int ti = p.indexOf("\"temperature_2m\":", c);
        int wi = p.indexOf("\"weather_code\":", c);
        if (c >= 0 && ti > 0 && wi > 0) {
          wxTemp = p.substring(ti + 17).toFloat();
          wxCode = p.substring(wi + 15).toInt();
          ok = true;
        }
      }
      http.end();
    }
  }
  wifiOff();

  if (ok) {
    haveWeather = true;
    lastWeather = millis();
  } else {
    showMsg("Weather FAILED", "Try again later");
    delay(2000);
  }
  return ok;
}

// ---------- clock screens ----------

void drawDigital(struct tm* t) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", t->tm_hour, t->tm_min);
  display.setTextSize(3);
  display.setCursor(10, 12);
  display.print(buf);

  const char* days[] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
  const char* mons[] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
  display.setTextSize(1);
  display.setCursor(10, 48);
  display.printf("%s %d %s", days[t->tm_wday], t->tm_mday, mons[t->tm_mon]);
  display.setCursor(100, 48);
  display.printf(":%02d", t->tm_sec);
}

void hand(int cx, int cy, float angleDeg, int len) {
  float a = (angleDeg - 90) * DEG_TO_RAD;
  display.drawLine(cx, cy, cx + cos(a) * len, cy + sin(a) * len, SSD1306_WHITE);
}

void drawAnalog(struct tm* t) {
  int cx = 32, cy = 32;
  display.drawCircle(cx, cy, 30, SSD1306_WHITE);
  for (int i = 0; i < 12; i++) {
    float a = (i * 30 - 90) * DEG_TO_RAD;
    display.drawLine(cx + cos(a) * 26, cy + sin(a) * 26,
                     cx + cos(a) * 29, cy + sin(a) * 29, SSD1306_WHITE);
  }
  hand(cx, cy, (t->tm_hour % 12) * 30 + t->tm_min * 0.5, 15);
  hand(cx, cy, t->tm_min * 6, 23);
  hand(cx, cy, t->tm_sec * 6, 26);

  const char* days[] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
  display.setTextSize(2);
  display.setCursor(76, 4);
  display.print(days[t->tm_wday]);
  display.setCursor(88, 24);
  display.print(t->tm_mday);

  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", t->tm_hour, t->tm_min);
  display.setCursor(66, 46);
  display.print(buf);
}

// ---------- weather screen ----------

void drawSun(int x, int y) {
  display.fillCircle(x, y, 9, SSD1306_WHITE);
  for (int i = 0; i < 8; i++) {
    float a = i * 45 * DEG_TO_RAD;
    display.drawLine(x + cos(a) * 13, y + sin(a) * 13,
                     x + cos(a) * 19, y + sin(a) * 19, SSD1306_WHITE);
  }
}

void drawCloud(int x, int y) {
  display.fillCircle(x - 12, y + 4, 8, SSD1306_WHITE);
  display.fillCircle(x + 2,  y - 2, 11, SSD1306_WHITE);
  display.fillCircle(x + 14, y + 4, 8, SSD1306_WHITE);
  display.fillRect(x - 12, y + 4, 27, 8, SSD1306_WHITE);
}

void drawWeather() {
  if (!haveWeather) {
    display.setTextSize(1);
    display.setCursor(0, 20);
    display.println("No weather data");
    display.println("Press right btn again");
    return;
  }

  const char* desc;
  int cx = 26, cy = 26;
  if (wxCode == 0) {
    desc = "Clear";
    drawSun(cx, cy);
  } else if (wxCode <= 3) {
    desc = "Cloudy";
    drawCloud(cx, cy);
  } else if (wxCode == 45 || wxCode == 48) {
    desc = "Fog";
    for (int i = 0; i < 4; i++) display.drawFastHLine(8, 14 + i * 8, 36, SSD1306_WHITE);
  } else if (wxCode >= 95) {
    desc = "Storm";
    drawCloud(cx, cy - 4);
    display.drawLine(28, 34, 22, 44, SSD1306_WHITE);
    display.drawLine(22, 44, 30, 44, SSD1306_WHITE);
    display.drawLine(30, 44, 24, 56, SSD1306_WHITE);
  } else {
    desc = (wxCode >= 80) ? "Showers" : "Rain";
    drawCloud(cx, cy - 6);
    for (int i = 0; i < 3; i++)
      display.drawLine(14 + i * 12, 40, 11 + i * 12, 50, SSD1306_WHITE);
  }

  char buf[8];
  snprintf(buf, sizeof(buf), "%dC", (int)round(wxTemp));
  display.setTextSize(3);
  display.setCursor(58, 8);
  display.print(buf);
  display.setTextSize(1);
  display.setCursor(58, 40);
  display.print(desc);
  display.setCursor(58, 54);
  display.print(cityName);
}

// ---------- animated face ----------
// The face is drawn on a small off-screen canvas (fc) and then copied to the OLED.
// That lets the whole head tilt, like a little pet.

GFXcanvas1 fc(128, 64);

// size and position of the face (change these numbers to tweak the look)
const int EYE_W = 28, EYE_H = 30, EYE_R = 11;
const int EYE_LX = 36, EYE_RX = 92, EYE_Y = 24;
const int MOUTH_X = 64, MOUTH_Y = 49;

// thick line: stamps a small "+" along the line
void thickLine(int x0, int y0, int x1, int y1) {
  int dx = abs(x1 - x0), dy = abs(y1 - y0);
  int n = (dx > dy) ? dx : dy;
  if (n == 0) n = 1;
  for (int i = 0; i <= n; i++) {
    int x = x0 + (x1 - x0) * i / n;
    int y = y0 + (y1 - y0) * i / n;
    fc.drawFastHLine(x - 1, y, 3, SSD1306_WHITE);
    fc.drawFastVLine(x, y - 1, 3, SSD1306_WHITE);
  }
}

// smile (depth > 0) or frown (depth < 0)
void arcMouth(int cx, int cy, int halfW, int depth) {
  int px = 0, py = 0;
  for (int i = -halfW; i <= halfW; i++) {
    float t = (float)i / halfW;
    int x = cx + i;
    int y = cy + (int)roundf(depth * (1.0f - t * t));
    if (i > -halfW) {
      fc.drawLine(px, py, x, y, SSD1306_WHITE);
      fc.drawLine(px, py + 1, x, y + 1, SSD1306_WHITE);
    }
    px = x;
    py = y;
  }
}

void fillEllipse(int cx, int cy, int rx, int ry) {
  for (int y = -ry; y <= ry; y++) {
    int hw = (int)(rx * sqrtf(1.0f - (float)(y * y) / (float)(ry * ry)) + 0.5f);
    fc.drawFastHLine(cx - hw, cy + y, 2 * hw + 1, SSD1306_WHITE);
  }
}

void eyeBox(int cx, int cy, int w, int h) {
  int r = EYE_R;
  if (r > h / 2) r = h / 2;
  if (r > w / 2) r = w / 2;
  fc.fillRoundRect(cx - w / 2, cy - h / 2, w, h, r, SSD1306_WHITE);
}

// happy closed eye, shaped like ^
void archEye(int cx, int cy) {
  fc.fillCircle(cx, cy + 6, 13, SSD1306_WHITE);
  fc.fillCircle(cx, cy + 12, 13, SSD1306_BLACK);
  fc.fillRect(cx - 15, cy + 5, 31, 6, SSD1306_BLACK);   // flat "feet"
}

void heart(int cx, int cy, float s) {
  int r = (int)(7 * s), o = (int)(6 * s);
  fc.fillCircle(cx - o, cy - 4, r, SSD1306_WHITE);
  fc.fillCircle(cx + o, cy - 4, r, SSD1306_WHITE);
  fc.fillTriangle(cx - o - r + 1, cy - 2, cx + o + r - 1, cy - 2,
                  cx, cy + (int)(14 * s), SSD1306_WHITE);
}

// 1 if pixel (x, y) of the face canvas is lit
int facePix(const uint8_t* b, int x, int y) {
  if (x < 0 || x > 127 || y < 0 || y > 63) return 0;
  return (b[(y << 4) + (x >> 3)] >> (7 - (x & 7))) & 1;
}

// copy the face canvas to the OLED, rotated by 'deg' degrees around the screen centre.
// Uses integer maths + smooth sampling, so it is fast and the edges stay clean.
void blitFace(float deg) {
  const uint8_t* b = fc.getBuffer();
  if (fabsf(deg) < 0.8f) {
    display.drawBitmap(0, 0, b, 128, 64, SSD1306_WHITE);
    return;
  }
  float a = deg * DEG_TO_RAD;
  int32_t ca = (int32_t)(cosf(a) * 65536.0f);
  int32_t sa = (int32_t)(sinf(a) * 65536.0f);
  for (int y = 0; y < 64; y++) {
    int32_t u = (64L << 16) - 64 * ca + (y - 32) * sa;   // source x at x = 0
    int32_t v = (32L << 16) + 64 * sa + (y - 32) * ca;   // source y at x = 0
    for (int x = 0; x < 128; x++, u += ca, v -= sa) {
      int x0 = u >> 16, y0 = v >> 16;
      int fx = (u >> 8) & 255, fy = (v >> 8) & 255;
      int sum = facePix(b, x0, y0)         * (256 - fx) * (256 - fy)
              + facePix(b, x0 + 1, y0)     * fx         * (256 - fy)
              + facePix(b, x0, y0 + 1)     * (256 - fx) * fy
              + facePix(b, x0 + 1, y0 + 1) * fx         * fy;
      if (sum > 27000) display.drawPixel(x, y, SSD1306_WHITE);   // lit if about 40% covered
    }
  }
}

void startBlink(unsigned long now) {
  blinking = true;
  blinkStart = now;
}

// runs right after the mood has changed
void moodChanged(unsigned long now) {
  bounce = -4;                                             // little hop
  tiltV += random(2) ? 4 : -4;                             // little wobble
  tiltTarget = (mood == MOOD_CURIOUS) ? (random(2) ? 16 : -16) : 0;
  nextMood = now + random(4500, 8500);
}

// switch mood "under" a blink so the change looks natural
void changeMood(int m) {
  unsigned long now = millis();
  if (blinking) {
    mood = m;
    moodSwapPending = false;
    moodChanged(now);
  } else {
    pendingMood = m;
    moodSwapPending = true;
    startBlink(now);
  }
}

// called when you switch to the face screen
void faceEnter() {
  unsigned long now = millis();
  mood = MOOD_HAPPY;
  pendingMood = MOOD_HAPPY;
  moodSwapPending = false;
  blinking = false;
  lookX = lookY = lookTX = lookTY = 0;
  tilt = tiltV = tiltTarget = 0;
  bounce = -5;
  nextLook = now + 1500;
  nextBlink = now + 1200;
  nextMood = now + 4000;
}

// left button on the face screen: next expression
void faceReact() {
  changeMood((mood + 1) % NUM_MOODS);
  lookTX = 0;
  lookTY = 0;
  nextLook = millis() + 1500;
}

// 0 = eyes open, 1 = eyes closed. Also swaps the mood while the eyes are closed.
float blinkAmount(unsigned long now) {
  if (!blinking) return 0;
  unsigned long dt = now - blinkStart;
  if (dt < 70) return dt / 70.0f;                       // closing
  if (moodSwapPending) {                                // eyes closed: change mood now
    mood = pendingMood;
    moodSwapPending = false;
    moodChanged(now);
  }
  if (dt < 130) return 1.0f;                            // closed
  if (dt < 230) return 1.0f - (dt - 130) / 100.0f;      // opening
  blinking = false;
  return 0;
}

void drawFace() {
  unsigned long now = millis();

  // --- brain: where to look, when to blink, when to change mood ---
  if (now > nextLook) {
    if (mood == MOOD_SLEEPY) { lookTX = 0; lookTY = 3; }
    else { lookTX = random(-9, 10); lookTY = random(-4, 5); }
    if (mood == MOOD_CURIOUS) tiltTarget = (tiltTarget > 0) ? -16 : 16;
    else if (mood == MOOD_HAPPY || mood == MOOD_LOVE || mood == MOOD_WINK || mood == MOOD_SURPRISED)
      tiltTarget = (random(3) == 0) ? random(-10, 11) : 0;       // sometimes tilt the head
    else tiltTarget = 0;
    nextLook = now + random(1200, 3500);
  }
  lookX += (lookTX - lookX) * 0.25f;
  lookY += (lookTY - lookY) * 0.25f;
  bounce *= 0.7f;
  if (fabsf(bounce) < 0.3f) bounce = 0;
  tiltV += (tiltTarget - tilt) * 0.12f;
  tiltV *= 0.78f;
  tilt += tiltV;

  if (!blinking && now > nextBlink) {
    startBlink(now);
    nextBlink = now + (random(4) == 0 ? 350 : random(2500, 6500));   // sometimes a double blink
  }
  if (!blinking && now > nextMood) {
    int m;
    do { m = random(NUM_MOODS); } while (m == mood);
    changeMood(m);
  }
  float bl = blinkAmount(now);

  // --- positions ---
  int fx = (int)roundf(lookX);
  int fy = (int)roundf(lookY + bounce);
  if (mood == MOOD_ANGRY) fx += ((now / 45) % 2) ? 1 : -1;   // angry shake
  int lx = EYE_LX + fx, rx = EYE_RX + fx, ey = EYE_Y + fy;
  int mx = MOUTH_X + fx / 2, my = MOUTH_Y + fy / 2;
  int h = EYE_H - (int)((EYE_H - 4) * bl);                   // blinking squashes the eyes
  int top = ey - h / 2 - 1;
  float tiltNow = tilt;
  if (mood == MOOD_JOY || mood == MOOD_SQUINT) tiltNow += 6 * sinf(now / 110.0f);   // happy wiggle
  if (mood == MOOD_SLEEPY) tiltNow += 7 * sinf(now / 1000.0f);                      // sleepy sway

  fc.fillScreen(0);
  fc.setTextColor(SSD1306_WHITE);

  switch (mood) {

    case MOOD_HAPPY: {                                       // round eyes + small smile
      eyeBox(lx, ey, EYE_W, h);
      eyeBox(rx, ey, EYE_W, h);
      arcMouth(mx, my, 9, 4);
      break;
    }

    case MOOD_CURIOUS: {                                     // one big eye, one small eye, tiny mouth
      eyeBox(lx, ey + 2, 24, h * 24 / 30);
      eyeBox(rx, ey - 2, 30, h);
      fillEllipse(mx, my + 1, 6, 3);
      break;
    }

    case MOOD_JOY:                                           // ^ ^ eyes + big open smile
      archEye(lx, ey + 1);
      archEye(rx, ey + 1);
      fc.fillCircle(mx, my - 3, 9, SSD1306_WHITE);
      fc.fillRect(mx - 10, my - 13, 21, 10, SSD1306_BLACK);
      break;

    case MOOD_SQUINT:                                        // > < eyes + cat mouth
      thickLine(lx - 11, ey - 11, lx + 9, ey);
      thickLine(lx + 9, ey, lx - 11, ey + 11);
      thickLine(rx + 11, ey - 11, rx - 9, ey);
      thickLine(rx - 9, ey, rx + 11, ey + 11);
      arcMouth(mx - 5, my + 1, 5, 4);
      arcMouth(mx + 5, my + 1, 5, 4);
      break;

    case MOOD_SURPRISED: {                                   // wide eyes + tiny pupils + little "o"
      int sh = 38 - (int)(34 * bl);
      eyeBox(lx, ey, EYE_W + 2, sh);
      eyeBox(rx, ey, EYE_W + 2, sh);
      if (bl < 0.3f) {
        int px = (int)(lookX * 0.3f), py = (int)(lookY * 0.3f);
        fc.fillCircle(lx + px, ey + py, 3, SSD1306_BLACK);
        fc.fillCircle(rx + px, ey + py, 3, SSD1306_BLACK);
      }
      fc.fillCircle(mx, my + 2, 6, SSD1306_WHITE);
      fc.fillCircle(mx, my + 2, 3, SSD1306_BLACK);
      break;
    }

    case MOOD_SLEEPY: {                                      // heavy eyelids, breathing, zzz
      eyeBox(lx, ey, EYE_W, h);
      eyeBox(rx, ey, EYE_W, h);
      int lid = (int)(h * (0.5f + 0.12f * sinf(now / 600.0f)));
      fc.fillRect(lx - EYE_W / 2 - 1, top, EYE_W + 2, lid + 1, SSD1306_BLACK);
      fc.fillRect(rx - EYE_W / 2 - 1, top, EYE_W + 2, lid + 1, SSD1306_BLACK);
      int r = 2 + (int)(1.5f + 1.5f * sinf(now / 450.0f));
      fc.fillCircle(mx, my + 2, r, SSD1306_WHITE);
      int zt = (now / 500) % 4;
      if (zt >= 1) { fc.setTextSize(1); fc.setCursor(114, 24); fc.print("z"); }
      if (zt >= 2) { fc.setTextSize(2); fc.setCursor(110, 6);  fc.print("Z"); }
      break;
    }

    case MOOD_ANGRY: {                                       // slanted eyes + frown
      eyeBox(lx, ey, EYE_W, h);
      eyeBox(rx, ey, EYE_W, h);
      fc.fillTriangle(lx - EYE_W / 2 - 1, top, lx + EYE_W / 2 + 1, top,
                      lx + EYE_W / 2 + 1, top + 14 * h / EYE_H, SSD1306_BLACK);
      fc.fillTriangle(rx - EYE_W / 2 - 1, top, rx + EYE_W / 2 + 1, top,
                      rx - EYE_W / 2 - 1, top + 14 * h / EYE_H, SSD1306_BLACK);
      arcMouth(mx, my + 4, 8, -4);
      break;
    }

    case MOOD_SAD: {                                         // droopy eyes + frown + tear
      eyeBox(lx, ey, EYE_W, h);
      eyeBox(rx, ey, EYE_W, h);
      fc.fillTriangle(lx - EYE_W / 2 - 1, top, lx + EYE_W / 2 + 1, top,
                      lx - EYE_W / 2 - 1, top + 12 * h / EYE_H, SSD1306_BLACK);
      fc.fillTriangle(rx - EYE_W / 2 - 1, top, rx + EYE_W / 2 + 1, top,
                      rx + EYE_W / 2 + 1, top + 12 * h / EYE_H, SSD1306_BLACK);
      arcMouth(mx, my + 4, 6, -3);
      int ty = ey + h / 2 + 4 + (int)((now / 70) % 12);
      fc.fillCircle(lx - 8, ty, 2, SSD1306_WHITE);
      fc.fillTriangle(lx - 8, ty - 5, lx - 10, ty - 1, lx - 6, ty - 1, SSD1306_WHITE);
      break;
    }

    case MOOD_LOVE: {                                        // beating heart eyes + blush
      float s = 1.0f + 0.10f * sinf(now / 110.0f);
      heart(lx, ey, s);
      heart(rx, ey, s);
      arcMouth(mx, my, 7, 4);
      for (int i = 0; i < 3; i++) {
        fc.drawLine(lx - 17 + i * 4, ey + 20, lx - 14 + i * 4, ey + 16, SSD1306_WHITE);
        fc.drawLine(rx + 5 + i * 4, ey + 20, rx + 8 + i * 4, ey + 16, SSD1306_WHITE);
      }
      break;
    }

    case MOOD_WINK:                                          // wink + tongue
      eyeBox(lx, ey, EYE_W, h);
      archEye(rx, ey + 1);
      arcMouth(mx, my, 9, 4);
      fc.fillRoundRect(mx - 4, my + 4, 9, 9, 3, SSD1306_WHITE);   // tongue
      fc.drawFastVLine(mx, my + 7, 5, SSD1306_BLACK);
      break;
  }

  blitFace(tiltNow);
}

void screenSet(bool on) {
  screenOn = on;
  display.ssd1306_command(on ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
}

// ---------- main ----------

void setup() {
  pinMode(BTN_A, INPUT_PULLUP);
  pinMode(BTN_B, INPUT_PULLUP);
  Wire.begin(PIN_SDA, PIN_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.begin(115200);
    Serial.println("OLED not found - check the SDA (GPIO8) and SCL (GPIO9) wires");
  }
  syncTime();
  lastActive = millis();
}

void loop() {
  bool wasOn = screenOn;   // screen state before this press
  bool a = digitalRead(BTN_A), b = digitalRead(BTN_B);
  bool pressA = (lastA == HIGH && a == LOW);
  bool pressB = (lastB == HIGH && b == LOW);
  lastA = a;
  lastB = b;

  // track how long the left button is held (for time sync)
  if (b == LOW) {
    if (bHeldSince == 0) bHeldSince = millis();
  } else {
    bHeldSince = 0;
  }

  static bool bShort = false;   // left button pressed while the screen was already on

  if (pressA || pressB) {
    lastActive = millis();
    if (!wasOn) {
      screenSet(true);                          // any button wakes the screen
    } else if (pressA) {
      face = (face + 1) % NUM_FACES;            // right button = next screen
      if (face == 2 && (!haveWeather || millis() - lastWeather > WEATHER_REFRESH)) {
        fetchWeather();
        lastActive = millis();
      }
      if (face == 3) faceEnter();
    } else if (pressB) {
      if (face == 3) faceReact();               // on the face screen: change expression
      else bShort = true;                       // other screens: screen off (on release)
    }
    delay(30);
  }

  // left button released quickly = screen off
  if (b == HIGH && bShort) {
    bShort = false;
    if (screenOn && millis() - lastActive < 1500) screenSet(false);
  }

  // hold left button for 2 seconds = sync time
  if (screenOn && bHeldSince != 0 && millis() - bHeldSince > 2000) {
    bHeldSince = 0;
    bShort = false;
    syncTime();
    lastActive = millis();
  }

  if (screenOn && millis() - lastActive > SCREEN_TIMEOUT) screenSet(false);

  static unsigned long lastDraw = 0;
  unsigned long interval = (face == 3) ? 40 : 200;
  if (screenOn && millis() - lastDraw > interval) {
    lastDraw = millis();
    time_t now = time(nullptr);
    struct tm* t = localtime(&now);
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    if (face == 0) drawDigital(t);
    else if (face == 1) drawAnalog(t);
    else if (face == 2) drawWeather();
    else drawFace();
    display.display();
  }
  delay(10);
}
