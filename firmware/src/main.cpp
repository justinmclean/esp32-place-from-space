// Your place from space, for the M5Stack CoreS3.
//
// The day's satellite picture of where you are, in true colour, from NASA's Global Imagery
// Browse Services (GIBS). Three satellites pass over each day in the early afternoon: NOAA-20
// and NOAA-21 (VIIRS, 375 m) and Aqua (MODIS, 250 m). The board asks GIBS for exactly the
// area and size the screen shows, tries each satellite, and shows the one that covers the
// most of it (a satellite's strip can miss you, leaving black). Step back through the days to
// watch smoke, floods, snow or crops change; zoom out to see the weather around you.
//
// Buttons: < and > step a day, - and + zoom, Sat picks a satellite (Best chooses for you),
// Set opens Setup. A red cross marks your location.
//
// Imagery: NASA GIBS, part of NASA's Earth Science Data and Information System (ESDIS). NASA's
// Earth science data have no restrictions on use; GIBS asks to be acknowledged.
//
// First run: the board makes its own Wi-Fi network, From-Space. Join it from a phone and fill
// in your Wi-Fi, your rough latitude and longitude, and your time zone. They're kept on the
// board only. Leave the location blank and the board guesses it from your internet address.
//
// Serial: "stats" prints the view; "shot" sends the screen to tools/screenshot.py; "tap X Y"
// touches it.
#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <time.h>
#include "root_ca.h"

static const int W = 240, H = 320;                  // portrait, as the other CoreS3 demos
static const int BAR_H = 20, IMG = 240, IMG_Y = BAR_H, INFO_Y = IMG_Y + IMG + 2;
static const int BTN_Y = 280, BTN_H = 38, NBTN = 6, BTN_W = W / NBTN;

static const char *AP_NAME = "From-Space";
static const char *WMS = "https://gibs.earthdata.nasa.gov/wms/epsg4326/best/wms.cgi?SERVICE=WMS&REQUEST=GetMap"
                         "&VERSION=1.3.0&STYLES=&CRS=EPSG:4326&FORMAT=image/jpeg";
static const size_t MAX_JPG = 120000;               // about 5 to 40 KB at 240 x 240

struct Sat { const char *name, *layer; };
static const Sat SATS[] = {
  {"NOAA-21", "VIIRS_NOAA21_CorrectedReflectance_TrueColor"},
  {"NOAA-20", "VIIRS_NOAA20_CorrectedReflectance_TrueColor"},
  {"Aqua", "MODIS_Aqua_CorrectedReflectance_TrueColor"},
};
static const int NSAT = sizeof SATS / sizeof SATS[0];

// km a pixel: 60 km across the screen up to 1,900 km.
static const float ZOOMS[] = {0.25f, 0.5f, 1, 2, 4, 8};
static const int NZOOM = sizeof ZOOMS / sizeof ZOOMS[0];

static const char *ZONES[][3] = {
  {"Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3",
   " Australia/Sydney Australia/Melbourne Australia/Canberra Australia/Currie "},
  {"Hobart", "AEST-10AEDT,M10.1.0,M4.1.0/3", " Australia/Hobart "},
  {"Brisbane", "AEST-10", " Australia/Brisbane Australia/Lindeman "},
  {"Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3", " Australia/Adelaide Australia/Broken_Hill "},
  {"Darwin", "ACST-9:30", " Australia/Darwin "},
  {"Perth", "AWST-8", " Australia/Perth "},
  {"Lord Howe Island", "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", " Australia/Lord_Howe "},
};

static Preferences prefs;
static char tz[48] = "AEST-10AEDT,M10.1.0,M4.1.0/3";
static float latDeg, lonDeg;
static bool haveLocation;
static int zoom = 2;                                // index into ZOOMS
static int satChoice = -1;                          // -1: best
static int daysBack;                                // 0 is today
static uint8_t *dl;
static M5Canvas pic(&M5.Display);
static int shownSat = -1;                           // the satellite on show
static float shownCover;                            // how much of the view it covers, 0 to 1
static char shownDate[12], netError[64];

static void *bigAlloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  return p ? p : malloc(n);
}

// ---- settings --------------------------------------------------------------------------------
static void loadSettings() {
  prefs.begin("fromspace", true);
  haveLocation = prefs.isKey("lat");
  latDeg = prefs.getFloat("lat", 0);
  lonDeg = prefs.getFloat("lon", 0);
  prefs.getString("tz", tz, sizeof tz);
  zoom = constrain(prefs.getChar("zoom", 2), 0, NZOOM - 1);
  satChoice = constrain(prefs.getChar("sat", -1), -1, NSAT - 1);
  prefs.end();
}

static void saveSettings(float lat, float lon, const char *zone) {
  prefs.begin("fromspace", false);
  prefs.putFloat("lat", lat);
  prefs.putFloat("lon", lon);
  if (zone && zone[0]) prefs.putString("tz", zone);
  prefs.end();
}

static void saveChoice() {
  prefs.begin("fromspace", false);
  prefs.putChar("zoom", zoom);
  prefs.putChar("sat", satChoice);
  prefs.end();
}

// ---- fetching --------------------------------------------------------------------------------
// The date daysBack days ago, as GIBS wants it. Satellites pass in the early afternoon, local
// time, when the local date and the UTC date are the same across Australia.
static void dateString(int back, char *out, size_t n) {
  time_t t = time(nullptr) - back * 86400L;
  struct tm l;
  localtime_r(&t, &l);
  strftime(out, n, "%Y-%m-%d", &l);
}

static int download(const char *url) {
  WiFiClientSecure client;
  client.setCACert(ROOT_CA);
  HTTPClient http;
  if (!http.begin(client, url)) { snprintf(netError, sizeof netError, "can't open the address"); return -1; }
  http.setTimeout(20000);
  http.useHTTP10(true);                             // GIBS sends HTTP/1.1 replies in chunks: 1.0 gets it plain
  int status = http.GET();
  if (status != 200) {
    http.end();
    snprintf(netError, sizeof netError, "GIBS answered %d", status);
    return -1;
  }
  int want = http.getSize();
  WiFiClient *s = http.getStreamPtr();
  int got = 0;
  uint32_t start = millis();
  while ((want < 0 || got < want) && got < (int)MAX_JPG && millis() - start < 30000) {
    int n = s->available();
    if (n > 0) got += s->readBytes(dl + got, min(n, (int)MAX_JPG - got));
    else if (!http.connected()) break;
    else delay(2);
  }
  http.end();
  if (want > 0 && got != want) { snprintf(netError, sizeof netError, "download cut short"); return -1; }
  return got;
}

// One satellite's picture of the view, decoded into c. Returns how much of it has data (GIBS
// leaves black where the satellite's strip didn't reach), or -1 on an error.
static float fetchInto(M5Canvas &c, int sat, const char *date) {
  float km = ZOOMS[zoom] * IMG / 2;                 // half the width, km
  float dLat = km / 111.2f, dLon = km / (111.32f * cosf(latDeg * DEG_TO_RAD));
  char url[400];
  snprintf(url, sizeof url, "%s&LAYERS=%s&BBOX=%.4f,%.4f,%.4f,%.4f&WIDTH=%d&HEIGHT=%d&TIME=%s", WMS, SATS[sat].layer,
           latDeg - dLat, lonDeg - dLon, latDeg + dLat, lonDeg + dLon, IMG, IMG, date);
  int len = download(url);
  if (len <= 0) return -1;
  c.fillSprite(TFT_BLACK);
  if (!c.drawJpg(dl, len, 0, 0)) { snprintf(netError, sizeof netError, "can't decode the picture"); return -1; }
  int filled = 0;
  for (int y = 0; y < IMG; y += 4)
    for (int x = 0; x < IMG; x += 4) {
      uint16_t p = c.readPixel(x, y);
      if ((p & 0xE79C) != 0) filled++;              // not (almost) black
    }
  return filled / float((IMG / 4) * (IMG / 4));
}

static void status(const char *a, const char *b = "", uint16_t colour = TFT_WHITE);
static void drawAll();

// Fetches the view: the chosen satellite, or each in turn, keeping the one that covers most.
static void fetchView() {
  dateString(daysBack, shownDate, sizeof shownDate);
  M5.Display.fillRect(0, INFO_Y, W, BTN_Y - INFO_Y, TFT_BLACK);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(TFT_LIGHTGREY);
  M5.Display.setTextDatum(top_left);
  M5.Display.drawString("Fetching from NASA...", 4, INFO_Y);
  netError[0] = 0;
  static M5Canvas trial(&M5.Display);
  if (!trial.width()) { trial.setPsram(true); trial.createSprite(IMG, IMG); }
  shownSat = -1;
  shownCover = 0;
  for (int s = 0; s < NSAT; s++) {
    if (satChoice >= 0 && s != satChoice) continue;
    float cover = fetchInto(trial, s, shownDate);
    Serial.printf("%s %s: %s\n", shownDate, SATS[s].name, cover < 0 ? netError : String(cover * 100, 0).c_str());
    if (cover > shownCover || shownSat < 0) {
      if (cover < 0) continue;
      trial.pushSprite(&pic, 0, 0);
      shownSat = s;
      shownCover = cover;
    }
    if (shownCover > 0.98f) break;                  // full cover: no need to try the others
  }
}

// ---- drawing ---------------------------------------------------------------------------------
static void drawBar() {
  M5.Display.fillRect(0, 0, W, BAR_H, 0x10A2);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(TFT_WHITE);
  M5.Display.setTextDatum(middle_left);
  char s[40];
  if (shownDate[0]) {
    int y, m, d;
    sscanf(shownDate, "%d-%d-%d", &y, &m, &d);
    struct tm t = {};
    t.tm_year = y - 1900;
    t.tm_mon = m - 1;
    t.tm_mday = d;
    mktime(&t);
    time_t now = time(nullptr);
    struct tm today;
    localtime_r(&now, &today);
    strftime(s, sizeof s, t.tm_year == today.tm_year ? "%a %e %b" : "%a %e %b %Y", &t);   // the year only if it's not this one
    if (daysBack == 0) strcat(s, ", today");
    else if (daysBack == 1) strcat(s, ", yesterday");
  } else {
    strcpy(s, "Your place from space");
  }
  M5.Display.drawString(s, 4, BAR_H / 2);
  M5.Display.setTextDatum(middle_right);
  snprintf(s, sizeof s, "%.0f km", ZOOMS[zoom] * IMG);
  M5.Display.drawString(s, W - 4, BAR_H / 2);
}

static void drawButtons() {
  static const char *labels[NBTN] = {"<", ">", "-", "+", "", "Set"};
  for (int i = 0; i < NBTN; i++) {
    const char *l = i == 4 ? (satChoice < 0 ? "Best" : SATS[satChoice].name) : labels[i];
    bool off = (i == 1 && daysBack == 0) || (i == 2 && zoom == NZOOM - 1) || (i == 3 && zoom == 0);
    M5.Display.fillRoundRect(i * BTN_W + 2, BTN_Y, BTN_W - 4, BTN_H, 6, off ? 0x18C3 : 0x3186);
    M5.Display.setTextColor(off ? TFT_DARKGREY : TFT_WHITE);
    M5.Display.setTextDatum(middle_center);
    if (strlen(l) > 3) M5.Display.setFont(&fonts::Font2);
    else M5.Display.setFont(&fonts::FreeSansBold9pt7b);
    M5.Display.drawString(l, i * BTN_W + BTN_W / 2, BTN_Y + BTN_H / 2);
  }
}

static void drawInfo() {
  M5.Display.fillRect(0, INFO_Y, W, BTN_Y - INFO_Y, TFT_BLACK);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextDatum(top_left);
  char s[64];
  if (shownSat >= 0) {
    if (shownCover < 0.02f) snprintf(s, sizeof s, "No picture yet: try < for yesterday");
    else snprintf(s, sizeof s, "%s, %.0f%% covered", SATS[shownSat].name, shownCover * 100);
    M5.Display.setTextColor(shownCover < 0.02f ? TFT_YELLOW : TFT_WHITE);
  } else {
    snprintf(s, sizeof s, "%s", netError[0] ? netError : "No picture");
    M5.Display.setTextColor(TFT_RED);
  }
  M5.Display.drawString(s, 4, INFO_Y);
  M5.Display.setTextDatum(top_right);
  M5.Display.setTextColor(TFT_DARKGREY);
  M5.Display.drawString("NASA GIBS", W - 4, INFO_Y);
}

// The picture, with a red cross where you are (the middle), drawn with a gap so it doesn't
// hide the spot itself.
static void drawPicture() {
  pic.pushSprite(0, IMG_Y);
  int cx = W / 2, cy = IMG_Y + IMG / 2;
  for (int d = -1; d <= 1; d++) {
    M5.Display.drawFastHLine(cx - 10, cy + d, 6, TFT_RED);
    M5.Display.drawFastHLine(cx + 5, cy + d, 6, TFT_RED);
    M5.Display.drawFastVLine(cx + d, cy - 10, 6, TFT_RED);
    M5.Display.drawFastVLine(cx + d, cy + 5, 6, TFT_RED);
  }
}

static void drawAll() {
  drawBar();
  drawPicture();
  drawInfo();
  drawButtons();
}

static void refresh() {
  drawButtons();
  fetchView();
  drawAll();
}

// ---- set-up page -----------------------------------------------------------------------------
static void status(const char *a, const char *b, uint16_t colour) {
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setFont(&fonts::FreeSansBold9pt7b);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextColor(colour);
  M5.Display.drawString(a, W / 2, H / 2 - 12);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(TFT_LIGHTGREY);
  M5.Display.drawString(b, W / 2, H / 2 + 14);
}

// Rough location and time zone from the board's internet address, via ip-api.com (free, no
// key, plain HTTP only). Usually right to the city. Leaves zone empty if it isn't in the list.
static bool guessLocation(float &lat, float &lon, char *zone, size_t zoneLen) {
  WiFiClient client;
  HTTPClient http;
  if (!http.begin(client, "http://ip-api.com/json/?fields=status,lat,lon,timezone")) return false;
  http.setTimeout(8000);
  int code = http.GET();
  String body = code == 200 ? http.getString() : String();
  http.end();
  int a = body.indexOf("\"lat\":"), b = body.indexOf("\"lon\":"), c = body.indexOf("\"timezone\":\"");
  if (body.indexOf("success") < 0 || a < 0 || b < 0) return false;
  lat = body.substring(a + 6).toFloat();
  lon = body.substring(b + 6).toFloat();
  zone[0] = 0;
  if (c >= 0) {
    String name = " " + body.substring(c + 12, body.indexOf('"', c + 12)) + " ";
    for (auto &z : ZONES)
      if (strstr(z[2], name.c_str())) { strncpy(zone, z[1], zoneLen - 1); zone[zoneLen - 1] = 0; }
  }
  return true;
}

static void runSetupPortal() {
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setFont(&fonts::FreeSansBold9pt7b);
  M5.Display.setTextDatum(top_center);
  M5.Display.setTextColor(TFT_WHITE);
  M5.Display.drawString("Setup", W / 2, 10);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(TFT_LIGHTGREY);
  M5.Display.drawString("Scan to join this board's Wi-Fi,", W / 2, 36);
  M5.Display.drawString("or join From-Space", W / 2, 54);
  char qr[64];
  snprintf(qr, sizeof qr, "WIFI:T:nopass;S:%s;;", AP_NAME);
  // A white border round the code (its "quiet zone", 4 modules): phone cameras can't find a
  // code drawn edge to edge on a black screen.
  M5.Display.fillRect((W - 170) / 2, 70, 170, 170, TFT_WHITE);
  M5.Display.qrcode(qr, (W - 138) / 2, 86, 138);
  M5.Display.drawString("Fill in the page that opens.", W / 2, 248);
  M5.Display.drawString("If none opens, go to 192.168.4.1", W / 2, 266);
  M5.Display.drawString("Closes after 10 minutes.", W / 2, 286);

  float lat = latDeg, lon = lonDeg;
  bool known = haveLocation;
  if (!known && WiFi.isConnected()) {
    char zone[48];
    if (guessLocation(lat, lon, zone, sizeof zone)) { known = true; if (zone[0]) strcpy(tz, zone); }
  }
  char latS[16], lonS[16];
  snprintf(latS, sizeof latS, known ? "%.2f" : "", lat);
  snprintf(lonS, sizeof lonS, known ? "%.2f" : "", lon);
  static String zoneHtml;
  zoneHtml = "<br><label>Time zone</label><select onchange=\"document.getElementById('tz').value=this.value\">";
  for (auto &z : ZONES)
    zoneHtml += String("<option value='") + z[1] + "'" + (strcmp(z[1], tz) ? "" : " selected") + ">" + z[0] + "</option>";
  zoneHtml += "</select>";
  WiFiManagerParameter intro("<p>The place to show, to 2 decimal places: it stays on this board. South is "
                             "negative, e.g. Sydney is -33.87, 151.21. Leave it blank and the board guesses "
                             "it from your internet address once it's online.</p>");
  WiFiManagerParameter latP("lat", "Latitude", latS, 15, "type='number' step='any'");
  WiFiManagerParameter lonP("lon", "Longitude", lonS, 15, "type='number' step='any'");
  WiFiManagerParameter zoneP(zoneHtml.c_str());
  WiFiManagerParameter tzP("tz", "Time zone rule (filled in from the list)", tz, 47);
  WiFiManager wm;
  wm.setTitle("Your place from space");
  wm.setParamsPage(true);                           // location on its own page: no need to retype Wi-Fi
  std::vector<const char *> menu = {"wifi", "param", "exit"};
  wm.setMenu(menu);
  wm.addParameter(&intro);
  wm.addParameter(&latP);
  wm.addParameter(&lonP);
  wm.addParameter(&zoneP);
  wm.addParameter(&tzP);
  wm.setBreakAfterConfig(true);
  wm.setConfigPortalTimeout(600);
  auto save = [&] {
    if (strlen(latP.getValue()) && strlen(lonP.getValue()))
      saveSettings(atof(latP.getValue()), atof(lonP.getValue()), tzP.getValue());
    else if (strlen(tzP.getValue())) {
      prefs.begin("fromspace", false);
      prefs.putString("tz", tzP.getValue());
      prefs.end();
    }
  };
  wm.setSaveConfigCallback(save);
  wm.setSaveParamsCallback([&] { save(); wm.stopConfigPortal(); });
  wm.startConfigPortal(AP_NAME);
  status("Restarting", "", TFT_CYAN);
  delay(1000);
  ESP.restart();
}

static bool connectWifi() {
  status("Joining Wi-Fi", "");
  WiFi.mode(WIFI_STA);
  WiFi.begin();                                     // the network saved by the set-up page
  for (int i = 0; i < 150 && !WiFi.isConnected(); i++) delay(100);
  return WiFi.isConnected();
}

static void setClock() {
  status("Setting the clock", "pool.ntp.org");
  configTzTime(tz, "pool.ntp.org", "time.google.com");
  for (int i = 0; i < 100 && time(nullptr) < 1700000000; i++) delay(100);
}

// ---- touch and serial ------------------------------------------------------------------------
static void touch(int x, int y) {
  if (y < BTN_Y) return;
  switch (x / BTN_W) {
    case 0: daysBack++; break;
    case 1: if (daysBack == 0) return; daysBack--; break;
    case 2: if (zoom == NZOOM - 1) return; zoom++; saveChoice(); break;   // -: zoom out, wider
    case 3: if (zoom == 0) return; zoom--; saveChoice(); break;           // +: zoom in, closer
    case 4: satChoice = satChoice + 1 >= NSAT ? -1 : satChoice + 1; saveChoice(); break;
    default: runSetupPortal(); return;              // restarts when done
  }
  refresh();
}

static void screenshot() {
  static uint16_t row[W];
  Serial.printf("SHOT %d %d\n", W, H);
  for (int y = 0; y < H; y++) {
    M5.Display.readRect(0, y, W, 1, row);
    Serial.write((const uint8_t *)row, W * 2);
  }
  Serial.flush();
}

static int fakeX = -1, fakeY = -1;
static bool clicked(int &x, int &y) {
  static char line[24];
  static int len;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line[len] = 0;
      if (!strcmp(line, "shot")) screenshot();
      if (!strcmp(line, "stats"))
        Serial.printf("--- %.2f, %.2f  %s  %s  zoom %.0f km  %s %.0f%%  PSRAM %u free\n", latDeg, lonDeg, shownDate,
                      satChoice < 0 ? "best" : SATS[satChoice].name, ZOOMS[zoom] * IMG,
                      shownSat >= 0 ? SATS[shownSat].name : "none", shownCover * 100, (unsigned)ESP.getFreePsram());
      if (!strncmp(line, "tap ", 4)) sscanf(line + 4, "%d %d", &fakeX, &fakeY);
      len = 0;
    } else if (len < 23) line[len++] = c;
  }
  M5.update();
  if (fakeX >= 0) { x = fakeX; y = fakeY; fakeX = -1; return true; }
  auto t = M5.Touch.getDetail();
  if (!t.wasClicked()) return false;
  x = t.x;
  y = t.y;
  return true;
}

void setup() {
  M5.begin();
  Serial.begin(115200);
  M5.Display.setRotation(1);                        // portrait on the CoreS3, as the other demos
  dl = (uint8_t *)bigAlloc(MAX_JPG);
  pic.setPsram(true);
  pic.createSprite(IMG, IMG);
  pic.fillSprite(TFT_BLACK);
  loadSettings();
  if (!connectWifi()) {
    status("Welcome", "Opening setup...");
    delay(2000);
    runSetupPortal();                               // restarts when done
  }
  if (!haveLocation) {                              // left blank in setup: guess it, change it in Setup
    status("Looking up your rough location", "ip-api.com");
    char zone[48];
    float lat, lon;
    if (!guessLocation(lat, lon, zone, sizeof zone)) runSetupPortal();
    saveSettings(lat, lon, zone);
    loadSettings();
  }
  setClock();
  M5.Display.fillScreen(TFT_BLACK);
  refresh();
  // Today's pictures arrive a few hours after the early afternoon passes: until then, show
  // yesterday's.
  if (shownCover < 0.02f) { daysBack = 1; refresh(); }
  Serial.println("from space ready");
}

void loop() {
  int x, y;
  if (clicked(x, y)) touch(x, y);
  delay(5);
}
