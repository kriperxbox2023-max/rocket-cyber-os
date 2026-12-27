/*
 * M5 CYBER-OS v6.1 (ROCKET) - firmware for M5Stack Cardputer / Cardputer ADV
 *
 * An AI terminal with web search, a virtual pet, 8 games, a calculator/timer toolbox,
 * clock + calendar + weather, tasks/notes and a Wi-Fi manager, all in one sketch.
 * License: MIT (see LICENSE).
 *
 * Requirements (Arduino IDE):
 *   Board:      M5Stack board package >= 3.2.2, board = "M5Cardputer"
 *   Libraries:  M5Cardputer >= 1.1.0, M5Unified >= 0.2.8, M5GFX >= 0.2.10,
 *               ArduinoJson >= 7 (8.x works too)
 *
 * The sketch folder must have the same name as the sketch: CyberOS/CyberOS.ino
 *
 * SD card (FAT32): on first start an empty /config.json template is created. Example:
 *   {
 *     "ssid": "your_wifi_name",
 *     "password": "your_wifi_password",
 *     "api_key": "sk-...",
 *     "model": "anthropic/claude-sonnet-5.5",
 *     "system_prompt": "You are a helpful AI assistant. Keep answers short."
 *   }
 * See config.example.json and README.md for every option.
 * Never commit your real config.json: it contains your Wi-Fi password and API key.
 *
 * Controls:
 *   Arrows       = the ; (up)  , (left)  . (down)  / (right) keys. Fn is required only in chat
 *   Exit to menu = Fn + Del (or Fn + `)
 *   RU/EN layout in chat = Tab (or Fn + Space)
 *   Menu: arrows move, Enter opens, digits 1-9 and 0 open an app directly, D = game difficulty
 *   Games: P = pause. After a loss ROCKET comments on the result (if Wi-Fi is up)
 *   Chat (EN layout only): type /help to see every command
 */

#include <M5Cardputer.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <SD.h>
#include <SPI.h>
#include <vector>

// ================= GLOBAL SETTINGS =================
String wifi_ssid = "";
String wifi_pass = "";
String api_key = "";
String system_prompt = "You are ROCKET, a sarcastic but helpful AI living inside an M5Stack Cardputer. Keep answers short and to the point.";
// Default: OpenRouter + Claude Sonnet 5.5 (everything is configurable in /config.json on the SD card)
String ai_model = "anthropic/claude-sonnet-5.5";
String api_url = "https://openrouter.ai/api/v1/chat/completions";
int ai_max_tokens = 1000;
String provider_sort = "";  // optional: "price" lets Polza pick the cheapest provider for the model

int snakeHighScore = 0;
int tetrisHighScore = 0;
int raceHighScore = 0;
int pongHighScore = 0;

int gameDiff = 1;        // 0 = EASY, 1 = NORMAL, 2 = HARD (D key in the menu)
int brightLevel = 7;     // 1..9 (the /bright N command in chat)
const char* DIFF_NAMES[3] = {"EASY", "NORMAL", "HARD"};
bool stream_enabled = true;     // stream the reply as it arrives
float costRub = 0;   // spending: real price from Polza's reply, otherwise an estimate from the config prices
bool web_search = true, webOnce = false, promptWeb = false;   // web_search: ROCKET googles by itself (Polza server tools)
bool comments_enabled = true;   // ROCKET comments after losing a game
bool wifi_auto = true;          // connect to Wi-Fi at power-on
float price_in = 5.7f;          // price per 1M request tokens (for the spending estimate)
float price_out = 21.9f;        // price per 1M response tokens
unsigned long tokIn = 0, tokOut = 0;
bool wifiStarted = false;
String memoryText = "";
String gameComment = "";
bool gameCommentDone = false;
bool commentBusy = false;
bool paused = false;
bool pauseDrawn = false;
bool streamFallback = false;
bool greeting_enabled = true;   // ROCKET greeting when entering the chat
int tz_hours = 0;               // time zone offset in hours for time-of-day (UTC = 0)
bool ntpStarted = false;
bool greeted = false;
bool roundRecord = false;       // a record was broken in the current round
int noRecStreak[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // rounds in a row without a record: snake, tetris, race, pong
int gamesPlayed = 0;
String tipText = "";
bool tipBusy = false;
bool tipTried = false;
unsigned long bannerUntil = 0;
String bannerText = "";
unsigned long chatEnterAt = 0;
bool handlePause(bool over, void (*drawFn)());
void backToMenuFwd();

enum AppMode { MAIN_MENU, APP_DEEPSEEK, APP_SNAKE, APP_TETRIS, APP_RACE, APP_PONG, APP_HALL, APP_FLAPPY, APP_RUN, APP_BRICK, APP_2048, APP_PET, APP_CLOCK, APP_WIFI, APP_TOOLS };
AppMode currentMode = MAIN_MENU;
int menuSelection = 0;
const int TOTAL_APPS = 14;

M5Canvas canvas(&M5Cardputer.Display);

// ================= SMOOTH GRAPHICS (v6.1) =================
// AA_SMOOTH = 1 enables M5GFX anti-aliased primitives (fillSmooth*, drawWideLine).
// If Arduino IDE complains about fillSmoothRoundRect / fillSmoothCircle / drawWideLine, set it to 0.
#define AA_SMOOTH 1
int flappyHighScore = 0, runHighScore = 0, brickHighScore = 0, g2048HighScore = 0;

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline uint16_t C565(int r, int g, int b) { return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xFF) >> 3)); }
static inline uint16_t mixC(uint16_t a, uint16_t b, int t) {
    int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
    int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
    int r = (ar * (256 - t) + br * t) >> 8, g = (ag * (256 - t) + bg * t) >> 8, bl = (ab * (256 - t) + bb * t) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}
static inline void aaRR(int x, int y, int w, int h, int r, uint16_t c) {
#if AA_SMOOTH
    canvas.fillSmoothRoundRect(x, y, w, h, r, c);
#else
    canvas.fillRoundRect(x, y, w, h, r, c);
#endif
}
static inline void aaCirc(int x, int y, int r, uint16_t c) {
#if AA_SMOOTH
    canvas.fillSmoothCircle(x, y, r, c);
#else
    canvas.fillCircle(x, y, r, c);
#endif
}
static inline void aaLine(float x0, float y0, float x1, float y1, float r, uint16_t c) {
#if AA_SMOOTH
    canvas.drawWideLine(x0, y0, x1, y1, r, c);
#else
    canvas.drawLine((int)x0, (int)y0, (int)x1, (int)y1, c);
#endif
}
static inline void aaRect(int x, int y, int w, int h, uint16_t c) {
    if (w >= 3 && h >= 3 && w <= 60 && h <= 60) aaRR(x, y, w, h, imin(3, imin(w, h) / 3), c);
    else canvas.fillRect(x, y, w, h, c);
}
static void vGrad(int y0, int y1, uint16_t top, uint16_t bot) {
    int n = imax(1, y1 - y0);
    for (int y = y0; y < y1; y++) canvas.drawFastHLine(0, y, 240, mixC(top, bot, (y - y0) * 256 / n));
}

// ----- shared variables v6.1 (declared here so the menu and settings can see them) -----
const int TM_PRESETS[6] = {1, 5, 10, 15, 25, 45};
int tmPreset = 4;
unsigned long tmEnd = 0, tmLeftMs = 25UL * 60000UL;
bool tmRunning = false, tmDone = false;     // timer (Tools section)
int dim_sec = 60;                            // seconds without key presses before the screen dims (0 = never)
float wxLat = 0, wxLon = 0;                  // weather: coordinates (from config.json or by IP)
bool wxHasLoc = false;
int wxTemp = 0, wxCode = -1, wxWind = 0;
unsigned long wxAt = 0, wxTryAt = 0;
String wxCity = "";


// ================= SD (Cardputer / Cardputer ADV) =================
#define SD_SPI_SCK  40
#define SD_SPI_MISO 39
#define SD_SPI_MOSI 14
#define SD_SPI_CS   12

const char* CFG_PATH = "/config.json";
const char* SCORE_PATH = "/scores.json";
const char* HIST_PATH = "/chat_history.json";
const char* MEM_PATH = "/memory.txt";

bool sdReady = false;
bool cfgError = false;
bool scoreDirty = false;

bool initSD() {
    if (sdReady) return true;
    SPI.begin(SD_SPI_SCK, SD_SPI_MISO, SD_SPI_MOSI, SD_SPI_CS);
    // some cards do not work at 25 MHz: try slower speeds
    const uint32_t speeds[] = {25000000, 10000000, 4000000};
    for (uint32_t sp : speeds) {
        if (SD.begin(SD_SPI_CS, SPI, sp)) {
            sdReady = true;
            return true;
        }
        SD.end();
        delay(50);
    }
    return false;
}

void writeConfigTemplate() {
    File f = SD.open(CFG_PATH, "w");
    if (!f) return;
    JsonDocument doc;
    doc["ssid"] = "";
    doc["password"] = "";
    doc["api_key"] = "";
    doc["api_url"] = api_url;
    doc["model"] = ai_model;
    doc["max_tokens"] = ai_max_tokens;
    doc["provider_sort"] = provider_sort;
    doc["stream"] = stream_enabled;
    doc["comments"] = comments_enabled;
    doc["wifi_autoconnect"] = wifi_auto;
    doc["greeting"] = greeting_enabled;
    doc["tz_hours"] = tz_hours;
    doc["price_in"] = price_in;
    doc["price_out"] = price_out;
    doc["system_prompt"] = system_prompt;
    serializeJsonPretty(doc, f);
    f.close();
}

void loadConfig() {
    if (!initSD()) return;
    if (!SD.exists(CFG_PATH)) {
        writeConfigTemplate();
        return;
    }
    File f = SD.open(CFG_PATH, "r");
    if (!f) return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        cfgError = true;
        return;
    }
    wifi_ssid = doc["ssid"] | "";
    wifi_pass = doc["password"] | "";
    api_key = doc["api_key"] | "";
    String u = doc["api_url"] | "";
    if (u.length()) api_url = u;
    String m = doc["model"] | "";
    if (m.length()) ai_model = m;
    provider_sort = doc["provider_sort"] | "";
    stream_enabled = doc["stream"] | true;
    comments_enabled = doc["comments"] | true;
    web_search = doc["web_search"] | true;
    dim_sec = doc["dim_s"] | 60;
    wxLat = doc["lat"] | 0.0f;
    wxLon = doc["lon"] | 0.0f;
    wxHasLoc = (wxLat != 0.0f || wxLon != 0.0f);
    wxCity = String((const char*)(doc["city"] | ""));
    wifi_auto = doc["wifi_autoconnect"] | true;
    greeting_enabled = doc["greeting"] | true;
    tz_hours = doc["tz_hours"] | 0;
    if (tz_hours < -12 || tz_hours > 14) tz_hours = 3;
    price_in = doc["price_in"] | 5.7f;
    price_out = doc["price_out"] | 21.9f;
    int mt = doc["max_tokens"] | 0;
    if (mt >= 100 && mt <= 4000) ai_max_tokens = mt;
    String sp = doc["system_prompt"] | "";
    if (sp.length()) system_prompt = sp;
    // compatibility with the old format (scores used to live in config.json)
    snakeHighScore = doc["snake_hs"] | 0;
    tetrisHighScore = doc["tetris_hs"] | 0;
    raceHighScore = doc["race_hs"] | 0;
    pongHighScore = doc["pong_hs"] | 0;
}

void loadScores() {
    if (!sdReady || !SD.exists(SCORE_PATH)) return;
    File f = SD.open(SCORE_PATH, "r");
    if (!f) return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) return;
    snakeHighScore = doc["snake"] | snakeHighScore;
    tetrisHighScore = doc["tetris"] | tetrisHighScore;
    raceHighScore = doc["race"] | raceHighScore;
    pongHighScore = doc["pong"] | pongHighScore;
    flappyHighScore = doc["flappy"] | flappyHighScore;
    runHighScore = doc["run"] | runHighScore;
    brickHighScore = doc["brick"] | brickHighScore;
    g2048HighScore = doc["g2048"] | g2048HighScore;
    tokIn = doc["tin"] | tokIn;
    tokOut = doc["tout"] | tokOut;
    costRub = doc["cost"] | costRub;
    web_search = doc["web"] | web_search;  // the /web on|off switch survives reboots and overrides config.json
    int d = doc["diff"] | 1;
    if (d >= 0 && d <= 2) gameDiff = d;
    int b = doc["bright"] | 7;
    if (b >= 1 && b <= 9) brightLevel = b;
}

void saveScores() {
    scoreDirty = false;
    if (!initSD()) return;
    File f = SD.open(SCORE_PATH, "w");
    if (!f) return;
    JsonDocument doc;
    doc["snake"] = snakeHighScore;
    doc["tetris"] = tetrisHighScore;
    doc["race"] = raceHighScore;
    doc["pong"] = pongHighScore;
    doc["flappy"] = flappyHighScore;
    doc["run"] = runHighScore;
    doc["brick"] = brickHighScore;
    doc["g2048"] = g2048HighScore;
    doc["web"] = web_search;
    doc["tin"] = tokIn;
    doc["tout"] = tokOut;
    doc["cost"] = costRub;
    doc["diff"] = gameDiff;
    doc["bright"] = brightLevel;
    serializeJson(doc, f);
    f.close();
}

void markScoresDirty() { scoreDirty = true; }

// ================= UTF-8 HELPERS =================
static inline int utf8CharLen(uint8_t c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

void utf8PopBack(String& s) {
    int n = s.length();
    if (n == 0) return;
    int i = n - 1;
    while (i > 0 && (((uint8_t)s[i]) & 0xC0) == 0x80) i--;
    s.remove(i);
}

void utf8PopFront(String& s) {
    if (s.length() == 0) return;
    int l = utf8CharLen((uint8_t)s[0]);
    s.remove(0, l);
}

void utf8Trim(String& s, int maxBytes) {
    if ((int)s.length() <= maxBytes) return;
    int i = maxBytes;
    while (i > 0 && (((uint8_t)s[i]) & 0xC0) == 0x80) i--;
    s.remove(i);
}

void appendCodepoint(String& s, uint16_t cp) {
    if (cp < 0x80) {
        s += (char)cp;
    } else {
        s += (char)(0xC0 | (cp >> 6));
        s += (char)(0x80 | (cp & 0x3F));
    }
}

// ================= OWNER MEMORY (/memory.txt) =================
void applyBrightness() { M5Cardputer.Display.setBrightness(brightLevel * 28); }

void loadMemory() {
    if (!initSD()) return;
    if (!SD.exists(MEM_PATH)) {  // first run: create an empty memory file
        File w = SD.open(MEM_PATH, "w");
        if (w) {
            w.print("");
            w.close();
        }
    }
    File f = SD.open(MEM_PATH, "r");
    if (!f) return;
    memoryText = f.readString();
    f.close();
    memoryText.trim();
    utf8Trim(memoryText, 3500);
}

void saveMemory() {
    if (!initSD()) return;
    File f = SD.open(MEM_PATH, "w");
    if (!f) return;
    f.print(memoryText);
    f.close();
}

bool addMemory(String fact) {
    fact.trim();
    fact.replace("\n", " ");
    if (fact.length() == 0) return false;
    if (memoryText.length() + fact.length() + 1 > 3500) return false;
    if (memoryText.length() > 0) memoryText += "\n";
    memoryText += fact;
    saveMemory();
    return true;
}

String timeContext();
String calContext();
String todoContext();
String wxContext();

String fullSystemPrompt() {
    String sp = system_prompt;
    String tc = timeContext();
    sp += "\n\nCURRENT TIME: ";
    sp += tc.length() > 0 ? tc : String("exact date unknown (no internet): do not guess the year and do not claim what today's date is.");
    sp += " This is the real date; rely on it instead of your own knowledge. Anything dated before today is already OVER: do not talk about past events as upcoming and do not remind the owner about them unless they ask.";
    String wx = wxContext();
    if (wx.length() > 0) { sp += "\n\nCURRENT WEATHER (at the owner's location): "; sp += wx; }
    if (promptWeb) {
        sp += "\n\nYOU CAN SEARCH THE INTERNET (tools web_search and web_fetch). Use them yourself when you need fresh or verifiable data: news, exchange rates, weather, prices, schedules, results, events after your training, anything you are unsure about. Answer simple questions and small talk right away without searching. Do not invent facts. Summarize findings briefly, without links or markdown.";
    }
    String cal = calContext();
    if (cal.length() > 0) {
        sp += "\n\nOWNER'S CALENDAR (upcoming events; mention when relevant, do not nag):\n";
        sp += cal;
    }
    String td = todoContext();
    if (td.length() > 0) { sp += "\n\nOWNER'S TASKS (not done yet; remind when appropriate):\n"; sp += td; }
    if (memoryText.length() > 0) {
        sp += "\n\nWHAT YOU KNOW ABOUT THE OWNER (use when relevant, do not recite it all):\n";
        sp += memoryText;
    }
    return sp;
}

// ================= TIME (via NTP when Wi-Fi is up) =================
void ensureNtp() {
    if (WiFi.status() == WL_CONNECTED && !ntpStarted) {
        configTime((long)tz_hours * 3600, 0, "pool.ntp.org", "time.google.com");
        ntpStarted = true;
    }
}

// "It is evening, 19:42, Tuesday, 03.11.2026." or an empty string if the time is not known yet
String timeContext() {
    struct tm ti;
    if (!getLocalTime(&ti, 0)) return "";
    const char* part = (ti.tm_hour >= 5 && ti.tm_hour < 12) ? "morning"
                     : (ti.tm_hour >= 12 && ti.tm_hour < 18) ? "afternoon"
                     : (ti.tm_hour >= 18 && ti.tm_hour < 23) ? "evening" : "night";
    static const char* WD[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    char b[112];
    snprintf(b, sizeof(b), "It is %s, %02d:%02d, %s, %02d.%02d.%04d.", part, ti.tm_hour, ti.tm_min, WD[ti.tm_wday],
             ti.tm_mday, ti.tm_mon + 1, ti.tm_year + 1900);
    return String(b);
}

// ================= CALENDAR, MEMORY+ (v6.1) =================
#include <algorithm>
const char* CAL_PATH = "/calendar.txt";
struct CalEv { long day; int mins; String text; };   // day = yyyymmdd, mins = minutes from 00:00 or -1
std::vector<CalEv> calEvents;
bool calLoaded = false;

long todayKey() {
    struct tm ti;
    if (!getLocalTime(&ti, 0)) return 0;
    return (ti.tm_year + 1900) * 10000L + (ti.tm_mon + 1) * 100 + ti.tm_mday;
}
long dayNumber(long key) {
    struct tm t = {};
    t.tm_year = (int)(key / 10000) - 1900;
    t.tm_mon = (int)((key / 100) % 100) - 1;
    t.tm_mday = (int)(key % 100);
    t.tm_hour = 12;
    return (long)(mktime(&t) / 86400);
}
long calAddDays(long key, int n) {
    struct tm t = {};
    t.tm_year = (int)(key / 10000) - 1900;
    t.tm_mon = (int)((key / 100) % 100) - 1;
    t.tm_mday = (int)(key % 100) + n;
    t.tm_hour = 12;
    mktime(&t);
    return (t.tm_year + 1900) * 10000L + (t.tm_mon + 1) * 100 + t.tm_mday;
}
void calLoad() {
    calEvents.clear();
    calLoaded = true;
    if (!initSD() || !SD.exists(CAL_PATH)) return;
    File f = SD.open(CAL_PATH, "r");
    if (!f) return;
    while (f.available()) {
        String ln = f.readStringUntil('\n');
        ln.trim();
        if (ln.length() < 12) continue;
        int y = ln.substring(0, 4).toInt(), m = ln.substring(5, 7).toInt(), d = ln.substring(8, 10).toInt();
        if (y < 2020 || m < 1 || m > 12 || d < 1 || d > 31) continue;
        CalEv e;
        e.day = y * 10000L + m * 100 + d;
        e.mins = -1;
        String rest = ln.substring(10);
        rest.trim();
        if (rest.length() > 5 && rest[2] == ':') {
            e.mins = rest.substring(0, 2).toInt() * 60 + rest.substring(3, 5).toInt();
            rest = rest.substring(5);
            rest.trim();
        }
        if (rest.length() == 0) continue;
        e.text = rest;
        calEvents.push_back(e);
    }
    f.close();
}
void calSave() {
    if (!initSD()) return;
    File f = SD.open(CAL_PATH, "w");
    if (!f) return;
    for (size_t i = 0; i < calEvents.size(); i++) {
        char b[32];
        snprintf(b, sizeof(b), "%04ld-%02ld-%02ld", calEvents[i].day / 10000, (calEvents[i].day / 100) % 100, calEvents[i].day % 100);
        f.print(b);
        if (calEvents[i].mins >= 0) { snprintf(b, sizeof(b), " %02d:%02d", calEvents[i].mins / 60, calEvents[i].mins % 60); f.print(b); }
        f.print(" ");
        f.println(calEvents[i].text);
    }
    f.close();
}
void calSort() {
    std::sort(calEvents.begin(), calEvents.end(), [](const CalEv& a, const CalEv& b) {
        return a.day != b.day ? a.day < b.day : a.mins < b.mins;
    });
}
// load, drop past events (earlier than today), sort
void calEnsure() {
    if (!calLoaded) calLoad();
    long t = todayKey();
    if (t) {
        bool changed = false;
        for (size_t i = 0; i < calEvents.size();) {
            if (calEvents[i].day < t) { calEvents.erase(calEvents.begin() + i); changed = true; }
            else i++;
        }
        if (changed) calSave();
    }
    calSort();
}
// "DD.MM[.YYYY] [HH:MM] text" or "today|tomorrow|dayafter [HH:MM] text"
bool calParse(String arg, long& day, int& mins, String& text) {
    arg.trim();
    long today = todayKey();
    if (!today) return false;
    int sp = arg.indexOf(' ');
    if (sp <= 0) return false;
    String d = arg.substring(0, sp);
    String rest = arg.substring(sp + 1);
    rest.trim();
    d.toLowerCase();
    long key = 0;
    if (d == "today") key = today;
    else if (d == "tomorrow") key = calAddDays(today, 1);
    else if (d == "dayafter") key = calAddDays(today, 2);
    else {
        int d1 = d.indexOf('.');
        if (d1 <= 0) return false;
        int dd = d.substring(0, d1).toInt();
        String r2 = d.substring(d1 + 1);
        int d2 = r2.indexOf('.');
        int mm = (d2 < 0) ? r2.toInt() : r2.substring(0, d2).toInt();
        int yy = (d2 < 0) ? 0 : r2.substring(d2 + 1).toInt();
        if (yy > 0 && yy < 100) yy += 2000;
        if (dd < 1 || dd > 31 || mm < 1 || mm > 12) return false;
        if (yy == 0) {
            yy = (int)(today / 10000);
            if (yy * 10000L + mm * 100 + dd < today) yy++;
        }
        key = yy * 10000L + mm * 100 + dd;
    }
    mins = -1;
    if (rest.length() > 5 && rest[2] == ':') {
        mins = rest.substring(0, 2).toInt() * 60 + rest.substring(3, 5).toInt();
        rest = rest.substring(5);
        rest.trim();
    }
    if (rest.length() == 0) return false;
    day = key;
    text = rest;
    return true;
}
String calLine(long day, int mins, const String& text, long today) {
    long dl = dayNumber(day) - dayNumber(today);
    String when = (dl <= 0) ? String("today") : (dl == 1) ? String("tomorrow") : (String("in ") + String((int)dl) + " d.");
    char b[32];
    snprintf(b, sizeof(b), "%02ld.%02ld", (day / 100) % 100, day % 100);
    String s = String(b) + " (" + when + ")";
    if (mins >= 0) { snprintf(b, sizeof(b), " %02d:%02d", mins / 60, mins % 60); s += b; }
    return s + ": " + text;
}
// upcoming events for the model's context
String calContext() {
    long t = todayKey();
    if (!t) return "";
    calEnsure();
    String out;
    int n = 0;
    long tn = dayNumber(t);
    for (size_t i = 0; i < calEvents.size() && n < 6; i++) {
        if (dayNumber(calEvents[i].day) - tn > 60) break;
        out += "- " + calLine(calEvents[i].day, calEvents[i].mins, calEvents[i].text, t) + "\n";
        n++;
    }
    return out;
}

// ----- memory by items -----
std::vector<String> memLines() {
    std::vector<String> v;
    int st = 0, n = memoryText.length();
    while (st <= n) {
        int nl = memoryText.indexOf('\n', st);
        String ln = (nl < 0) ? memoryText.substring(st) : memoryText.substring(st, nl);
        ln.trim();
        if (ln.length() > 0) v.push_back(ln);
        if (nl < 0) break;
        st = nl + 1;
    }
    return v;
}
void memRebuild(const std::vector<String>& v) {
    memoryText = "";
    for (size_t i = 0; i < v.size(); i++) { if (i) memoryText += "\n"; memoryText += v[i]; }
    saveMemory();
}

// ================= WEATHER (Open-Meteo, no key) =================
static String wxGet(const String& url, bool secure) {
    String out;
    HTTPClient h;
    h.setConnectTimeout(5000);
    h.setTimeout(6000);
    WiFiClientSecure sc;
    WiFiClient pc;
    bool ok;
    if (secure) { sc.setInsecure(); ok = h.begin(sc, url); }
    else ok = h.begin(pc, url);
    if (!ok) return "";
    if (h.GET() == 200) out = h.getString();
    h.end();
    return out;
}
String wxText(int c) {
    if (c == 0) return "clear";
    if (c <= 2) return "mostly clear";
    if (c == 3) return "overcast";
    if (c == 45 || c == 48) return "fog";
    if (c >= 51 && c <= 57) return "drizzle";
    if (c >= 61 && c <= 67) return "rain";
    if (c >= 71 && c <= 77) return "snow";
    if (c >= 80 && c <= 82) return "showers";
    if (c == 85 || c == 86) return "snowfall";
    if (c >= 95) return "thunderstorm";
    return "cloudy";
}
// weather every 20 minutes; coordinates come from config.json (lat, lon, city) or are detected by IP
bool weatherUpdate(bool force) {
    if (WiFi.status() != WL_CONNECTED) return false;
    if (!force && wxCode >= 0 && millis() - wxAt < 20UL * 60000UL) return true;
    if (!force && wxTryAt != 0 && millis() - wxTryAt < 60000UL) return wxCode >= 0;
    wxTryAt = millis();
    if (!wxHasLoc) {
        String g = wxGet("http://ip-api.com/json/?fields=status,city,lat,lon&lang=ru", false);
        if (g.length() == 0) return false;
        JsonDocument d;
        if (deserializeJson(d, g)) return false;
        const char* st = d["status"] | "";
        if (strcmp(st, "success") != 0) return false;
        wxLat = d["lat"] | 0.0f;
        wxLon = d["lon"] | 0.0f;
        wxCity = String((const char*)(d["city"] | ""));
        wxHasLoc = true;
    }
    String url = String("https://api.open-meteo.com/v1/forecast?latitude=") + String(wxLat, 3) + "&longitude=" + String(wxLon, 3) +
                 "&current=temperature_2m,weather_code,wind_speed_10m&wind_speed_unit=ms&timezone=auto";
    String r = wxGet(url, true);
    if (r.length() == 0) return false;
    JsonDocument d;
    if (deserializeJson(d, r)) return false;
    if (d["current"].isNull()) return false;
    wxTemp = (int)lroundf(d["current"]["temperature_2m"] | 0.0f);
    wxCode = d["current"]["weather_code"] | 0;
    wxWind = (int)lroundf(d["current"]["wind_speed_10m"] | 0.0f);
    wxAt = millis();
    return true;
}
String wxContext() {
    if (wxCode < 0) return "";
    return (wxCity.length() > 0 ? wxCity + ": " : String("")) + String(wxTemp) + " C, " + wxText(wxCode) + ", wind " + String(wxWind) + " m/s";
}

// ================= TASKS AND NOTES (v5.5) =================
const char* TODO_PATH = "/todo.txt";
const char* NOTES_PATH = "/notes.txt";
std::vector<String> todos;
bool todoLoaded = false;

void todoLoad() {
    todos.clear();
    todoLoaded = true;
    if (!initSD() || !SD.exists(TODO_PATH)) return;
    File f = SD.open(TODO_PATH, "r");
    if (!f) return;
    while (f.available()) {
        String ln = f.readStringUntil('\n');
        ln.trim();
        if (ln.length() > 0) todos.push_back(ln);
    }
    f.close();
}
void todoSave() {
    if (!initSD()) return;
    File f = SD.open(TODO_PATH, "w");
    if (!f) return;
    for (size_t i = 0; i < todos.size(); i++) f.println(todos[i]);
    f.close();
}
// open tasks for the model's context
String todoContext() {
    if (!todoLoaded) todoLoad();
    String out;
    for (size_t i = 0; i < todos.size() && i < 8; i++) out += "- " + todos[i] + "\n";
    return out;
}
void noteAppend(const String& text) {
    if (!initSD()) return;
    File f = SD.open(NOTES_PATH, "a");
    if (!f) return;
    struct tm ti;
    if (getLocalTime(&ti, 0)) {
        char b[24];
        snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d ", ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday, ti.tm_hour, ti.tm_min);
        f.print(b);
    }
    f.println(text);
    f.close();
}
// last n notes
std::vector<String> noteTail(int n) {
    std::vector<String> v;
    if (!initSD() || !SD.exists(NOTES_PATH)) return v;
    File f = SD.open(NOTES_PATH, "r");
    if (!f) return v;
    while (f.available()) {
        String ln = f.readStringUntil('\n');
        ln.trim();
        if (ln.length() == 0) continue;
        v.push_back(ln);
        if ((int)v.size() > n) v.erase(v.begin());
    }
    f.close();
    return v;
}

// Russian layout (JCUKEN) over the physical QWERTY keys
void appendRu(String& out, char c) {
    static const char LAT[] = "qwertyuiopasdfghjklzxcvbnm";
    static const uint16_t CYR[26] = {
        0x0439, 0x0446, 0x0443, 0x043A, 0x0435, 0x043D, 0x0433, 0x0448, 0x0449, 0x0437,  // й ц у к е н г ш щ з
        0x0444, 0x044B, 0x0432, 0x0430, 0x043F, 0x0440, 0x043E, 0x043B, 0x0434,          // ф ы в а п р о л д
        0x044F, 0x0447, 0x0441, 0x043C, 0x0438, 0x0442, 0x044C                           // я ч с м и т ь
    };
    bool up = (c >= 'A' && c <= 'Z');
    char b = up ? (char)(c + 32) : c;
    for (int i = 0; i < 26; i++) {
        if (LAT[i] == b) {
            uint16_t cp = CYR[i];
            if (up) cp -= 0x20;
            appendCodepoint(out, cp);
            return;
        }
    }
    switch (c) {
        case '`':  appendCodepoint(out, 0x0451); return;  // ё
        case '~':  appendCodepoint(out, 0x0401); return;  // Ё
        case '[':  appendCodepoint(out, 0x0445); return;  // х
        case '{':  appendCodepoint(out, 0x0425); return;  // Х
        case ']':  appendCodepoint(out, 0x044A); return;  // ъ
        case '}':  appendCodepoint(out, 0x042A); return;  // Ъ
        case ';':  appendCodepoint(out, 0x0436); return;  // ж
        case ':':  appendCodepoint(out, 0x0416); return;  // Ж
        case '\'': appendCodepoint(out, 0x044D); return;  // э
        case '"':  appendCodepoint(out, 0x042D); return;  // Э
        case ',':  appendCodepoint(out, 0x0431); return;  // б
        case '<':  appendCodepoint(out, 0x0411); return;  // Б
        case '.':  appendCodepoint(out, 0x044E); return;  // ю
        case '>':  appendCodepoint(out, 0x042E); return;  // Ю
        case '/':  out += '.'; return;
        case '?':  out += ','; return;
        default:   out += c; return;
    }
}

// ================= KEYBOARD =================
// IMPORTANT: poll keysState() ONCE per loop() pass and detect key edges ourselves.
// Do not call isChange() several times: it resets the change flag.
enum ArrowDir { ARROW_NONE, ARROW_UP, ARROW_DOWN, ARROW_LEFT, ARROW_RIGHT };

#define HID_RIGHT 0x4F
#define HID_LEFT  0x50
#define HID_DOWN  0x51
#define HID_UP    0x52
#define HID_ESC   0x29

struct KeyEvents {
    bool enter = false;                   // Enter edge
    bool tab = false;                     // Tab edge
    bool space = false;                   // Space edge
    bool del = false;                     // Backspace (with auto-repeat)
    bool exitCombo = false;               // Fn+Del / Fn+` edge
    bool fnSpace = false;                 // Fn+Space edge
    ArrowDir arrowEdge = ARROW_NONE;      // arrow just pressed
    ArrowDir arrowHeld = ARROW_NONE;      // arrow held down
    std::vector<char> chars;              // new characters (without Fn)
};
KeyEvents ev;

// Returns an ArrowDir value as int: the prototypes Arduino IDE generates
// are inserted above the enum and do not know the ArrowDir type.
// In the menu, games and the pet screen arrows also work without Fn: the ; , . / keys with arrows printed on them.
// In chat and the other screens Fn is still required (those keys type characters there).
static bool arrowsNoFn() {
    return currentMode == MAIN_MENU || currentMode == APP_SNAKE || currentMode == APP_TETRIS || currentMode == APP_RACE || currentMode == APP_PONG ||
           currentMode == APP_FLAPPY || currentMode == APP_RUN || currentMode == APP_BRICK || currentMode == APP_2048 ||
           currentMode == APP_PET;
}
static int detectArrow(const Keyboard_Class::KeysState& s) {
    if (!s.fn) {
        if (!arrowsNoFn()) return ARROW_NONE;
        for (char c : s.word) {
            if (c == ';') return ARROW_UP;
            if (c == ',') return ARROW_LEFT;
            if (c == '.') return ARROW_DOWN;
            if (c == '/') return ARROW_RIGHT;
        }
        return ARROW_NONE;
    }
    // New library version (Fn layer): arrows arrive as HID codes
    for (uint8_t k : s.hid_keys) {
        if (k == HID_UP) return ARROW_UP;
        if (k == HID_DOWN) return ARROW_DOWN;
        if (k == HID_LEFT) return ARROW_LEFT;
        if (k == HID_RIGHT) return ARROW_RIGHT;
    }
    // Old library version: the characters ; , . / arrive
    for (char c : s.word) {
        if (c == ';') return ARROW_UP;
        if (c == ',') return ARROW_LEFT;
        if (c == '.') return ARROW_DOWN;
        if (c == '/') return ARROW_RIGHT;
    }
    return ARROW_NONE;
}

void pollKeys() {
    static bool pEnter = false, pTab = false, pSpace = false, pDel = false, pExit = false, pFnSpace = false;
    static ArrowDir pArrow = ARROW_NONE;
    static std::vector<char> pWord;
    static unsigned long delStart = 0, delLast = 0;

    Keyboard_Class::KeysState st = M5Cardputer.Keyboard.keysState();

    bool esc = false;
    for (uint8_t k : st.hid_keys) if (k == HID_ESC) esc = true;
    if (st.fn) for (char c : st.word) if (c == '`') esc = true;

    bool enterNow = st.enter;
    bool tabNow = st.tab;
    bool spaceNow = st.space && !st.fn;
    bool fnSpaceNow = st.fn && st.space;
    bool delNow = st.del && !st.fn;
    bool exitNow = (st.fn && st.del) || esc;
    ArrowDir arrowNow = (ArrowDir)detectArrow(st);

    ev.enter = enterNow && !pEnter;
    ev.tab = tabNow && !pTab;
    ev.space = spaceNow && !pSpace;
    ev.fnSpace = fnSpaceNow && !pFnSpace;
    ev.exitCombo = exitNow && !pExit;
    ev.arrowHeld = arrowNow;
    ev.arrowEdge = (arrowNow != ARROW_NONE && arrowNow != pArrow) ? arrowNow : ARROW_NONE;

    // Backspace with auto-repeat
    ev.del = delNow && !pDel;
    if (delNow) {
        unsigned long now = millis();
        if (ev.del) { delStart = now; delLast = now; }
        else if (now - delStart > 450 && now - delLast > 60) { ev.del = true; delLast = now; }
    }

    // New characters = those that were not present in the previous poll
    ev.chars.clear();
    if (!st.fn) {
        std::vector<char> pool = pWord;
        for (char c : st.word) {
            bool found = false;
            for (size_t j = 0; j < pool.size(); j++) {
                if (tolower((unsigned char)pool[j]) == tolower((unsigned char)c)) {
                    pool.erase(pool.begin() + j);
                    found = true;
                    break;
                }
            }
            if (!found) ev.chars.push_back(c);
        }
        if (ev.space) {
            bool has = false;
            for (char c : ev.chars) if (c == ' ') has = true;
            if (!has) ev.chars.push_back(' ');
        }
    }

    pWord = st.word;
    pEnter = enterNow; pTab = tabNow; pSpace = spaceNow; pDel = delNow;
    pExit = exitNow; pFnSpace = fnSpaceNow; pArrow = arrowNow;
}

// ================= DRAWING: HELPERS =================
void setUiFont() {
    canvas.setFont(&fonts::DejaVu9);  // smooth font instead of the pixel Font0
    canvas.setTextSize(1);
    canvas.setTextWrap(false);
}

void centerText(const char* s, int y, uint16_t color) {
    canvas.setTextColor(color);
    canvas.setTextDatum(textdatum_t::top_center);
    canvas.drawString(s, 120, y);
    canvas.setTextDatum(textdatum_t::top_left);
}

void drawBar(uint16_t color, const char* text, int h) {
    canvas.fillRect(0, 0, 240, h, color);
    canvas.setTextColor(TFT_BLACK);
    canvas.drawString(text, 4, (h - 8) / 2);
}

// ================= MAIN MENU =================
// ================= MAIN MENU v6.1: icon tiles =================
const int MENU_ORDER[TOTAL_APPS] = {0, 10, 11, 13, 12, 1, 2, 3, 4, 6, 7, 8, 9, 5};
const char* const MENU_NAMES[TOTAL_APPS] = {"ROCKET AI", "Pet", "Clock", "Tools", "Wi-Fi", "Snake", "Tetris", "Race", "Pong", "Flappy", "Run", "Breakout", "2048", "Hall"};
const char* const MENU_DESC[TOTAL_APPS] = {
    "AI chat with internet search", "ROCKET virtual pet: feed and grow", "Clock, calendar, weather", "Calculator, timer, dice",
    "Networks, passwords, auto-connect", "Classic snake", "Tetris", "Racing without brakes", "Pong",
    "Flappy Rocket: fly between pipes", "Platformer: run and jump", "Breakout: smash all the bricks", "Merge tiles up to 2048", "High scores and spending"
};
static uint16_t menuAccent(int app) {
    switch (app) {
        case 0: return C565(60, 140, 255);
        case 10: return C565(255, 130, 70);
        case 11: return C565(130, 100, 255);
        case 13: return C565(0, 190, 170);
        case 12: return C565(40, 170, 230);
        case 1: return C565(60, 200, 90);
        case 2: return C565(170, 80, 230);
        case 3: return C565(235, 70, 70);
        case 4: return C565(0, 200, 230);
        case 6: return C565(235, 200, 40);
        case 7: return C565(240, 110, 150);
        case 8: return C565(230, 120, 40);
        case 9: return C565(237, 194, 46);
        default: return C565(200, 160, 40);
    }
}
static void menuIcon(int app, int cx, int cy, uint16_t bg, bool sel, float t) {
    uint16_t W = 0xFFFF, gold = C565(255, 206, 50), grn = C565(110, 235, 130);
    switch (app) {
        case 0:
            aaRR(cx - 11, cy - 9, 22, 15, 5, W);
            canvas.fillTriangle(cx - 6, cy + 5, cx - 1, cy + 5, cx - 7, cy + 10, W);
            aaCirc(cx - 5, cy - 2, 1, bg); aaCirc(cx, cy - 2, 1, bg); aaCirc(cx + 5, cy - 2, 1, bg);
            break;
        case 10: drawClawd(cx, cy, 26, 0, 0, C565(255, 140, 80)); break;
        case 11:
            aaCirc(cx, cy, 11, W); aaCirc(cx, cy, 9, bg);
            {
                float a = sel ? t * 3.0f : 0.6f, h = sel ? t * 0.25f : 2.0f;   // the selected tile's clock hands move
                aaLine((float)cx, (float)cy, cx + sinf(a) * 7.0f, cy - cosf(a) * 7.0f, 1.6f, W);
                aaLine((float)cx, (float)cy, cx + sinf(h) * 4.5f, cy - cosf(h) * 4.5f, 1.8f, W);
            }
            break;
        case 13:
            aaRR(cx - 9, cy - 11, 18, 22, 3, W);
            aaRR(cx - 6, cy - 8, 12, 5, 1, bg);
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) aaCirc(cx - 5 + c * 5, cy + 1 + r * 4, 1, bg);
            break;
        case 12:
            for (int i = 0; i < 4; i++) { int h = 4 + i * 4; bool lit = !sel || i <= ((int)(t * 3.0f)) % 4; aaRR(cx - 10 + i * 6, cy + 10 - h, 4, h, 1, lit ? W : C565(120, 130, 160)); }
            break;
        case 1: {
            static const int P[7][2] = {{-11, -8}, {-5, -8}, {1, -8}, {1, -2}, {-5, -2}, {-11, -2}, {-11, 4}};
            for (int i = 0; i < 7; i++) aaRR(cx + P[i][0], cy + P[i][1], 5, 5, 1, i == 6 ? W : grn);
            aaCirc(cx + 8, cy + 6, 3, C565(255, 80, 80));
            break;
        }
        case 2:
            aaRR(cx - 11, cy - 9, 6, 6, 1, C565(190, 110, 255)); aaRR(cx - 4, cy - 9, 6, 6, 1, C565(190, 110, 255));
            aaRR(cx + 3, cy - 9, 6, 6, 1, C565(190, 110, 255)); aaRR(cx - 4, cy - 2, 6, 6, 1, C565(190, 110, 255));
            aaRR(cx + 3, cy + 5, 6, 6, 1, C565(255, 220, 80)); aaRR(cx - 11, cy + 5, 6, 6, 1, C565(90, 220, 255));
            break;
        case 3:
            aaRR(cx - 6, cy - 11, 12, 22, 4, C565(255, 90, 90));
            aaRR(cx - 4, cy - 5, 8, 6, 2, bg);
            aaRR(cx - 9, cy - 8, 3, 7, 1, W); aaRR(cx + 6, cy - 8, 3, 7, 1, W);
            aaRR(cx - 9, cy + 3, 3, 7, 1, W); aaRR(cx + 6, cy + 3, 3, 7, 1, W);
            break;
        case 4:
            aaRR(cx - 12, cy - 8, 3, 14, 1, W); aaRR(cx + 9, cy - 4, 3, 14, 1, W);
            aaCirc(cx + (sel ? (int)(sinf(t * 4.0f) * 7.0f) : 0), cy + (sel ? (int)(cosf(t * 6.0f) * 4.0f) : 0), 2, W);
            break;
        case 6:
            aaRR(cx + 4, cy - 12, 8, 10, 2, grn); aaRR(cx + 4, cy + 4, 8, 9, 2, grn);
            aaCirc(cx - 4, cy, 6, C565(255, 220, 60));
            aaCirc(cx - 2, cy - 2, 2, W); aaCirc(cx - 2, cy - 2, 1, 0x0000);
            canvas.fillTriangle(cx + 1, cy, cx + 5, cy + 1, cx + 1, cy + 3, C565(255, 140, 40));
            break;
        case 7:
            aaRR(cx - 12, cy + 6, 24, 5, 2, grn);
            drawClawd(cx - 3, cy - 2, 14, 0, 0, C565(255, 140, 80));
            aaRR(cx + 6, cy - 8, 5, 7, 2, gold);
            break;
        case 8: {
            uint16_t rc[3] = {C565(255, 90, 100), C565(255, 170, 70), C565(120, 230, 140)};
            for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) aaRR(cx - 12 + c * 6, cy - 10 + r * 4, 5, 3, 1, rc[r]);
            aaCirc(cx + 3, cy + 4, 2, W);
            aaRR(cx - 6, cy + 10, 12, 3, 1, W);
            break;
        }
        case 9:
            aaRR(cx - 12, cy - 8, 24, 16, 4, gold);
            canvas.setTextColor(0x0000);
            canvas.setTextDatum(textdatum_t::middle_center);
            canvas.drawString("2048", cx, cy + 1);
            canvas.setTextDatum(textdatum_t::top_left);
            break;
        default:
            aaRR(cx - 6, cy - 10, 12, 11, 3, gold);
            aaRR(cx - 1, cy + 1, 2, 6, 0, gold);
            aaRR(cx - 6, cy + 7, 12, 3, 1, gold);
            aaCirc(cx - 8, cy - 5, 3, gold); aaCirc(cx + 8, cy - 5, 3, gold);
            aaCirc(cx - 8, cy - 5, 1, bg); aaCirc(cx + 8, cy - 5, 1, bg);
            break;
    }
}

static float mgX = -1, mgY = 0, mgPage = 0;   // animation: sliding highlight and page slide
static int mgLastPage = 0;
static unsigned long mgLast = 0;

void drawMainMenu() {
    unsigned long now = millis();
    float t = now / 1000.0f;
    float dt = (now - mgLast) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    mgLast = now;
    int page = menuSelection / 8;
    if (page != mgLastPage) { mgPage = (page > mgLastPage) ? 120.0f : -120.0f; mgLastPage = page; mgX = -1; }
    mgPage += (0.0f - mgPage) * (1.0f - expf(-dt * 13.0f));
    if (fabsf(mgPage) < 0.5f) mgPage = 0;
    int si = menuSelection % 8;
    float tx = 6 + (si % 4) * 58 + mgPage, ty = 24.0f + (si / 4) * 46;
    if (mgX < 0) { mgX = tx; mgY = ty; }
    float k = 1.0f - expf(-dt * 17.0f);
    mgX += (tx - mgX) * k;
    mgY += (ty - mgY) * k;

    vGrad(0, 135, C565(10, 12, 32), C565(2, 2, 10));
    for (int i = 0; i < 20; i++) {   // slowly drifting stars
        float y = fmodf(((i * 37) % 135) + t * (3.0f + (i % 4) * 2.5f), 135.0f);
        int x = (i * 53 + 11) % 240, l = 70 + (int)(50 * sinf(t * 1.7f + i));
        if (i % 3 == 0) aaCirc(x, (int)y, 1, C565(l, l, l + 30));
        else canvas.drawPixel(x, (int)y, C565(l, l, l + 30));
    }
    for (int y = 0; y < 20; y++) canvas.drawFastHLine(0, y, 240, mixC(C565(24, 64, 176), C565(0, 150, 230), y * 256 / 20));
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(0xFFFF);
    canvas.drawString("M5 CYBER-OS", 8, 3);
    struct tm ti;
    if (getLocalTime(&ti, 0)) {
        char tb[8];
        snprintf(tb, sizeof(tb), "%02d:%02d", ti.tm_hour, ti.tm_min);
        canvas.drawString(tb, 106, 3);
    }
    setUiFont();
    if (tmRunning || tmDone) {
        unsigned long rem = tmRunning ? (tmEnd > millis() ? tmEnd - millis() : 0) : 0;
        char tb[16];
        if (tmDone) snprintf(tb, sizeof(tb), "TIMER!");
        else snprintf(tb, sizeof(tb), "T %02lu:%02lu", (rem + 999) / 60000, ((rem + 999) / 1000) % 60);
        canvas.setTextColor(tmDone && ((millis() / 400) & 1) ? C565(255, 80, 80) : C565(255, 220, 120));
        canvas.drawString(tb, 150, 6);
    } else {
        canvas.setTextColor(C565(200, 230, 255));
        canvas.drawString(DIFF_NAMES[gameDiff], 150, 6);
    }
    aaCirc(200, 6, 3, sdReady ? C565(80, 255, 120) : C565(255, 70, 70));
    canvas.setTextColor(0xFFFF);
    canvas.drawString(sdReady ? "SD" : "NO SD", 207, 2);
    aaCirc(200, 15, 3, WiFi.status() == WL_CONNECTED ? C565(80, 255, 120) : C565(130, 130, 150));
    canvas.setTextColor(cfgError ? TFT_RED : C565(200, 230, 255));
    canvas.drawString(cfgError ? "CFG ERR" : "v6.1", 207, 11);

    aaRR((int)mgX - 2, (int)mgY - 2, 58, 46, 11, menuAccent(MENU_ORDER[menuSelection]));   // sliding highlight
    for (int i = 0; i < 8; i++) {
        int idx = page * 8 + i;
        if (idx >= TOTAL_APPS) break;
        int app = MENU_ORDER[idx];
        int x = 6 + (i % 4) * 58 + (int)mgPage, y = 24 + (i / 4) * 46;
        bool sel = (idx == menuSelection);
        uint16_t acc = menuAccent(app);
        uint16_t bg = sel ? mixC(acc, 0x0000, 70) : mixC(acc, 0x0000, 205);
        int lift = sel ? -1 : 0;
        aaRR(x, y + lift, 54, 42, 9, bg);
        int bob = sel ? -(int)(fabsf(sinf(t * 5.0f)) * 2.5f) : 0;   // the selected icon bounces
        menuIcon(app, x + 27, y + 15 + bob + lift, bg, sel, t);
        canvas.setTextColor(sel ? 0xFFFF : C565(170, 180, 205));
        canvas.setTextDatum(textdatum_t::top_center);
        canvas.drawString(MENU_NAMES[idx], x + 27, y + 30 + lift);
        canvas.setTextDatum(textdatum_t::top_left);
    }
    setChatFont();
    canvas.setTextColor(0xFFFF);
    canvas.drawString(MENU_DESC[menuSelection], 6, 119);
    setUiFont();
    int pages = (TOTAL_APPS + 7) / 8;
    for (int p = 0; p < pages; p++) aaCirc(222 + p * 10, 127, 3, p == page ? 0xFFFF : C565(80, 86, 110));
    canvas.pushSprite(0, 0);
}

// ================= 1. AI TERMINAL =================
struct ChatLine { String text; uint16_t color; };
std::vector<ChatLine> chatLines;
int chatScrollY = 0;
int lineH = 10;
int sepY = 120;
int viewLines = 10;

String inputBuffer = "";
bool isRussianLayout = false;

struct HistMsg { const char* role; String text; };
std::vector<HistMsg> history;

bool aiWifiConnecting = false;
unsigned long aiWifiTimer = 0;

void setChatFont() {
    // efont includes Cyrillic. If it ever does not render, replace with &fonts::lgfxJapanGothic_12
    canvas.setFont(&fonts::efontJA_10);
    canvas.setTextSize(1);
    canvas.setTextWrap(false);
}

void addChatText(const String& text, uint16_t color) {
    setChatFont();
    const int maxW = 238;
    String cur;
    int curW = 0;  // the current line width is accumulated, so it stays fast even for long replies
    int n = text.length();
    int i = 0;
    while (i < n) {
        char c = text[i];
        if (c == '\r') { i++; continue; }
        if (c == '\n') { chatLines.push_back({cur, color}); cur = ""; curW = 0; i++; continue; }
        int len = utf8CharLen((uint8_t)c);
        if (i + len > n) len = n - i;
        String ch = text.substring(i, i + len);
        i += len;
        int cw = canvas.textWidth(ch.c_str());
        if (cur.length() > 0 && curW + cw > maxW) {
            int sp = cur.lastIndexOf(' ');
            if (sp > 0 && ch != " ") {
                chatLines.push_back({cur.substring(0, sp), color});
                cur = cur.substring(sp + 1) + ch;
                curW = canvas.textWidth(cur.c_str());
            } else {
                chatLines.push_back({cur, color});
                cur = (ch == " ") ? String("") : ch;
                curW = (ch == " ") ? 0 : cw;
            }
        } else {
            cur += ch;
            curW += cw;
        }
    }
    chatLines.push_back({cur, color});
    while (chatLines.size() > 300) chatLines.erase(chatLines.begin());
    chatScrollY = max(0, (int)chatLines.size() - viewLines);
}

float sessionCost() { return costRub; }   // total spending (stored on SD, never reset)

int batteryPercent() {
    static unsigned long last = 0;
    static int bat = 0;
    static bool first = true;
    if (first || millis() - last > 5000) {
        bat = M5.Power.getBatteryLevel();
        if (bat < 0) bat = 0;
        last = millis();
        first = false;
    }
    return bat;
}

String statusString() {
    char wc = '-';
    if (WiFi.status() == WL_CONNECTED) {
        int r = WiFi.RSSI();
        wc = (r >= -60) ? '3' : (r >= -70) ? '2' : (r >= -80) ? '1' : '0';
    }
    char b[32];
    snprintf(b, sizeof(b), "%d%% W%c %.2f", batteryPercent(), wc, sessionCost());
    return String(b);
}

void redrawAI() {
    canvas.fillSprite(TFT_BLACK);
    setChatFont();
    int y = 0;
    for (int i = 0; i < viewLines; i++) {
        int idx = chatScrollY + i;
        if (idx >= (int)chatLines.size()) break;
        canvas.setTextColor(chatLines[idx].color);
        canvas.drawString(chatLines[idx].text, 1, y);
        y += lineH;
    }
    canvas.drawFastHLine(0, sepY, 240, TFT_GREEN);

    String pre = isRussianLayout ? "RU> " : "EN> ";
    int availW = 238;
    if (inputBuffer.length() == 0) {  // while nothing is typed, status on the right: battery, Wi-Fi, spending
        String st = statusString();
        int sw = canvas.textWidth(st.c_str());
        canvas.setTextColor(TFT_DARKGREY);
        canvas.drawString(st, 239 - sw, sepY + 3);
        availW = 238 - sw - 4;
    }
    String shown = inputBuffer;
    while (shown.length() > 0 && canvas.textWidth((pre + shown + "_").c_str()) > availW) utf8PopFront(shown);
    canvas.setTextColor(isRussianLayout ? TFT_YELLOW : TFT_CYAN);
    canvas.drawString(pre + shown + "_", 1, sepY + 3);
    canvas.pushSprite(0, 0);
}

void printToAI(const String& text, uint16_t color) {
    addChatText(text, color);
    redrawAI();
}

void saveHistory() {
    if (!initSD()) return;
    File f = SD.open(HIST_PATH, "w");
    if (!f) return;
    JsonDocument doc;
    doc["ts"] = (long)time(nullptr);
    JsonArray arr = doc["m"].to<JsonArray>();
    for (auto& h : history) {
        JsonObject o = arr.add<JsonObject>();
        o["r"] = (h.role[0] == 'u') ? "u" : "a";
        o["t"] = h.text;
    }
    serializeJson(doc, f);
    f.close();
}

void loadHistory() {
    history.clear();
    if (!initSD() || !SD.exists(HIST_PATH)) return;
    File f = SD.open(HIST_PATH, "r");
    if (!f) return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) return;
    if (doc.is<JsonArray>()) return;  // old format without a timestamp: age unknown, do not trust it
    long ts = doc["ts"] | 0L;
    long nowT = (long)time(nullptr);
    if (nowT > 1700000000L && ts > 1700000000L && nowT - ts > 12L * 3600L) return;  // conversation older than 12 hours
    for (JsonObject o : doc["m"].as<JsonArray>()) {
        const char* r = o["r"] | "a";
        String t = o["t"] | "";
        if (t.length() == 0) continue;
        history.push_back({(r[0] == 'u') ? "user" : "assistant", t});
    }
    while (history.size() > 12) history.erase(history.begin());
}

String buildBody(const String& prompt, bool useHistory, int maxTok, bool stream) {
    String body;
    JsonDocument doc;
    doc["model"] = ai_model;
    doc["max_tokens"] = maxTok;
    doc["stream"] = stream;
    if (stream) doc["stream_options"]["include_usage"] = true;
    if (provider_sort.length() > 0) doc["provider"]["sort"] = provider_sort;  // provider routing (Polza/OpenRouter)
    if (api_url.indexOf("deepseek.com") >= 0) {
        doc["thinking"]["type"] = "disabled";  // DeepSeek V4 has "thinking" enabled by default
    } else if (api_url.indexOf("openrouter.ai") >= 0) {
        // Claude Sonnet 5.5 always thinks: limit it and do not return its text
        doc["reasoning"]["effort"] = "low";
        doc["reasoning"]["exclude"] = true;
    }
    // Internet search: the model itself decides whether to search and open pages (Polza server tools).
    bool useWeb = ((web_search && useHistory) || webOnce) && api_url.indexOf("polza.ai") >= 0;
    promptWeb = useWeb;
    if (useWeb) {
        JsonArray tl = doc["tools"].to<JsonArray>();
        JsonObject t1 = tl.add<JsonObject>();
        t1["type"] = "polza:web_search";
        t1["parameters"]["max_results"] = 4;
        t1["parameters"]["max_uses"] = 3;
        JsonObject t2 = tl.add<JsonObject>();
        t2["type"] = "polza:web_fetch";
        t2["parameters"]["max_uses"] = 2;
        t2["parameters"]["max_characters"] = 6000;
        doc["max_tool_calls"] = 5;
        JsonArray stp = doc["stop_server_tools_when"].to<JsonArray>();
        JsonObject sc = stp.add<JsonObject>();
        sc["type"] = "spend_cap";
        sc["value_rub"] = 4;  // soft cap on spending per message
        if (stream) {
            doc["stream_options"]["include_server_tool_events"] = true;  // so we can show "searching: ..."
            doc["stream_options"]["hide_intermediate_text"] = true;      // no "let me search..." chatter, final answer only
        }
    }
    JsonArray msgs = doc["messages"].to<JsonArray>();
    String sp = fullSystemPrompt();
    if (sp.length() > 0) {
        JsonObject m = msgs.add<JsonObject>();
        m["role"] = "system";
        m["content"] = sp;
    }
    if (useHistory) {
        for (auto& h : history) {
            JsonObject m = msgs.add<JsonObject>();
            m["role"] = h.role;
            m["content"] = h.text;
        }
    }
    JsonObject u = msgs.add<JsonObject>();
    u["role"] = "user";
    u["content"] = prompt;
    serializeJson(doc, body);
    return body;
}

String precheckAI() {
    if (api_key.length() == 0) return "api_key is empty. Edit /config.json on the SD card.";
    if (WiFi.status() != WL_CONNECTED) return "No WiFi connection.";
    return "";
}

// Regular (non-streaming) request. Used for game comments and as a fallback.
String askLLM(const String& prompt, bool useHistory, int maxTok, int timeoutMs, bool& ok) {
    ok = false;
    String pc = precheckAI();
    if (pc.length()) return pc;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    if (!http.begin(client, api_url)) return "HTTP begin failed.";
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Authorization", "Bearer " + api_key);
    http.setConnectTimeout(15000);
    http.setTimeout(timeoutMs);

    String body = buildBody(prompt, useHistory, maxTok, false);
    int code = http.POST(body);
    String payload = (code > 0) ? http.getString() : String("");
    http.end();

    if (code <= 0) return "HTTP error: " + HTTPClient::errorToString(code);

    // Filter: keep only the text, token usage and error message (saves memory)
    JsonDocument filter;
    filter["choices"][0]["message"]["content"] = true;
    filter["usage"]["prompt_tokens"] = true;
    filter["usage"]["completion_tokens"] = true;
    filter["usage"]["cost_details"]["server_tools_cost_rub"] = true;
    filter["usage"]["cost_rub"] = true;
    filter["error"]["message"] = true;
    JsonDocument rDoc;
    DeserializationError err = deserializeJson(rDoc, payload, DeserializationOption::Filter(filter));

    if (code != 200) {
        String msg = "HTTP " + String(code);
        if (!err) {
            String em = rDoc["error"]["message"] | "";
            if (em.length()) msg += ": " + em;
        }
        return msg;
    }
    if (err) return "JSON parse error.";

    String content = rDoc["choices"][0]["message"]["content"] | "";
    if (content.length() == 0) return "(empty answer)";
    content.replace("**", "");
    content.replace("`", "");

    int pt = rDoc["usage"]["prompt_tokens"] | 0;
    int ct = rDoc["usage"]["completion_tokens"] | 0;
    if (pt <= 0) pt = body.length() / 3;
    if (ct <= 0) ct = content.length() / 3;
    tokIn += pt;
    tokOut += ct;
    {
        float cr = rDoc["usage"]["cost_rub"] | 0.0f;
        float sr = rDoc["usage"]["cost_details"]["server_tools_cost_rub"] | 0.0f;
        costRub += (cr > 0) ? cr : ((pt * price_in + ct * price_out) / 1000000.0f + sr);
        markScoresDirty();
    }

    ok = true;
    return content;
}

static void renderStream(const String& acc, size_t startIdx) {
    String shown = acc;
    shown.replace("**", "");
    shown.replace("`", "");
    if (startIdx <= chatLines.size()) chatLines.erase(chatLines.begin() + startIdx, chatLines.end());
    addChatText(shown, TFT_WHITE);
    redrawAI();
}

// Streaming request: text appears on screen as it arrives (SSE).
// HTTP/1.0 is needed so the server does not use chunked encoding and the "data:" lines arrive whole.
String askStream(const String& prompt, bool& ok, size_t startIdx) {
    ok = false;
    streamFallback = false;
    String pc = precheckAI();
    if (pc.length()) return pc;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.useHTTP10(true);
    if (!http.begin(client, api_url)) return "HTTP begin failed.";
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Authorization", "Bearer " + api_key);
    http.addHeader("Accept", "text/event-stream");
    http.setConnectTimeout(15000);
    http.setTimeout((web_search || webOnce) ? 90000 : 30000);

    String body = buildBody(prompt, true, ai_max_tokens, true);
    int code = http.POST(body);
    if (code <= 0) {
        http.end();
        return "HTTP error: " + HTTPClient::errorToString(code);
    }
    if (code != 200) {
        String payload = http.getString();
        http.end();
        if (code == 400 || code == 404 || code == 422) streamFallback = true;  // the provider did not accept stream, retry with a regular request
        JsonDocument f0;
        f0["error"]["message"] = true;
        JsonDocument r0;
        DeserializationError e0 = deserializeJson(r0, payload, DeserializationOption::Filter(f0));
        String msg = "HTTP " + String(code);
        if (!e0) {
            String em = r0["error"]["message"] | "";
            if (em.length()) msg += ": " + em;
        }
        return msg;
    }

    JsonDocument filter;
    filter["choices"][0]["delta"]["content"] = true;
    filter["usage"]["prompt_tokens"] = true;
    filter["usage"]["completion_tokens"] = true;
    filter["usage"]["cost_details"]["server_tools_cost_rub"] = true;
    filter["usage"]["cost_rub"] = true;
    filter["polza"]["event"] = true;
    filter["polza"]["arguments"]["query"] = true;
    filter["polza"]["arguments"]["url"] = true;
    filter["error"]["message"] = true;

    WiFiClient* st = http.getStreamPtr();
    String acc, line, errMsg;
    int pt = 0, ct = 0;
    float srv = 0, crub = 0;
    bool done = false, changed = false;
    unsigned long t0 = millis(), lastData = millis(), lastDraw = 0;

    while (!done && (http.connected() || st->available())) {
        while (st->available() && !done) {
            char c = st->read();
            if (c == '\r') continue;
            if (c != '\n') {
                if (line.length() < 6000) line += c;
                continue;
            }
            lastData = millis();
            if (line.startsWith("data:")) {
                String d = line.substring(5);
                d.trim();
                if (d == "[DONE]") {
                    done = true;
                } else if (d.length() > 0) {
                    JsonDocument doc;
                    DeserializationError err = deserializeJson(doc, d, DeserializationOption::Filter(filter));
                    if (!err) {
                        const char* piece = doc["choices"][0]["delta"]["content"] | "";
                        if (piece[0]) { acc += piece; changed = true; }
                        int p2 = doc["usage"]["prompt_tokens"] | 0;
                        int c2 = doc["usage"]["completion_tokens"] | 0;
                        if (p2 > 0) pt = p2;
                        if (c2 > 0) ct = c2;
                        float sr = doc["usage"]["cost_details"]["server_tools_cost_rub"] | 0.0f;
                        if (sr > 0) srv = sr;
                        float cr = doc["usage"]["cost_rub"] | 0.0f;
                        if (cr > 0) crub = cr;
                        const char* pe = doc["polza"]["event"] | "";
                        if (strcmp(pe, "tool_call") == 0) {
                            const char* q = doc["polza"]["arguments"]["query"] | "";
                            const char* u = doc["polza"]["arguments"]["url"] | "";
                            String note = q[0] ? (String("ROCKET searches: ") + q) : (u[0] ? String("ROCKET reads a page...") : String("ROCKET is working..."));
                            renderStream(note, startIdx);
                            lastDraw = millis();
                        }
                        String em = doc["error"]["message"] | "";
                        if (em.length()) errMsg = em;
                    }
                }
            }
            line = "";
        }
        if (changed && millis() - lastDraw > 250) {
            renderStream(acc, startIdx);
            lastDraw = millis();
            changed = false;
        }
        if (millis() - lastData > 60000 || millis() - t0 > 180000) break;
        delay(1);
    }
    http.end();

    if (acc.length() == 0) {
        if (errMsg.length()) return errMsg;
        streamFallback = true;  // empty stream, try a regular request
        return "(empty answer)";
    }

    if (pt <= 0) pt = body.length() / 3;
    if (ct <= 0) ct = acc.length() / 3;
    tokIn += pt;
    tokOut += ct;
    costRub += (crub > 0) ? crub : ((pt * price_in + ct * price_out) / 1000000.0f + srv);
    markScoresDirty();

    acc.replace("**", "");
    acc.replace("`", "");
    ok = true;
    return acc;
}

// ================= CHAT COMMANDS =================
void showChatHeader() {
    addChatText("ROCKET // AI", TFT_GREEN);
    addChatText("Tab: RU/EN | Fn+;/.: scroll | /help", TFT_DARKGREY);
}

// ROCKET picks long-term facts from the recent chat itself and appends them to memory
String memLearn() {
    if (history.size() < 2) return "Nothing to learn yet: chat with me first.";
    String conv;
    for (size_t i = 0; i < history.size(); i++) {
        conv += (history[i].role[0] == 'u') ? "Owner: " : "ROCKET: ";
        conv += history[i].text;
        conv += "\n";
    }
    String q = "Here is the recent conversation:\n" + conv + "\nAlready known about the owner:\n" + memoryText +
               "\n\nWrite ONLY new long-term facts about the owner (character, interests, studies, work, habits, preferences). "
               "Do NOT write one-off events, plans for specific days, exams, meetings, mood. "
               "One fact per line, short, at most 4 lines, no greetings or comments. If there is nothing new, answer with one word: NONE.";
    bool ok = false;
    String r = askLLM(q, false, 200, 30000, ok);
    if (!ok) return r;
    int added = 0, st = 0;
    while (st <= (int)r.length()) {
        int nl = r.indexOf('\n', st);
        String ln = (nl < 0) ? r.substring(st) : r.substring(st, nl);
        st = (nl < 0) ? (int)r.length() + 1 : nl + 1;
        ln.trim();
        while (ln.length() > 0 && (ln[0] == '-' || ln[0] == '*' || ln[0] == '.' || ln[0] == ' ' || (ln[0] >= '0' && ln[0] <= '9'))) ln.remove(0, 1);
        if (ln.length() < 6 || ln.length() > 160 || ln.startsWith("NONE")) continue;
        if (memoryText.indexOf(ln) >= 0) continue;
        if (addMemory(ln)) added++;
    }
    if (added == 0) return "Found nothing new.";
    return "New facts remembered: " + String(added);
}

void handleCommand(const String& line) {
    String cmd = line;
    String arg = "";
    int sp = line.indexOf(' ');
    if (sp > 0) {
        cmd = line.substring(0, sp);
        arg = line.substring(sp + 1);
    }
    cmd.toLowerCase();
    arg.trim();
    addChatText("> " + line, TFT_CYAN);

    if (cmd == "/help") {
        addChatText("/clear - new conversation", TFT_DARKGREY);
        addChatText("/memory - what I know about you", TFT_DARKGREY);
        addChatText("/remember text - remember a fact", TFT_DARKGREY);
        addChatText("/forget [N] - erase memory or item N", TFT_DARKGREY);
        addChatText("/learn - learn facts from the chat", TFT_DARKGREY);
        addChatText("/todo text, /todos, /ok N - tasks", TFT_DARKGREY);
        addChatText("/note text, /notes - notes", TFT_DARKGREY);
        addChatText("/weather - weather, /roast - ROCKET roasts you", TFT_DARKGREY);
        addChatText("/time - date and time", TFT_DARKGREY);
        addChatText("/event DD.MM [HH:MM] text - add to calendar", TFT_DARKGREY);
        addChatText("/events, /done N - list and delete", TFT_DARKGREY);
        addChatText("/news [topic] - news from the internet", TFT_DARKGREY);
        addChatText("/web question - force a web search, /web on|off", TFT_DARKGREY);
        addChatText("/status - network, tokens, spending", TFT_DARKGREY);
        addChatText("/cost - total spent, /cost reset - zero it", TFT_DARKGREY);
        addChatText("/bright 1-9 - screen brightness", TFT_DARKGREY);
        addChatText("/wifi on|off - turn Wi-Fi on/off", TFT_DARKGREY);
        addChatText("Commands work in the EN layout (Tab)", TFT_DARKGREY);
    } else if (cmd == "/clear" || cmd == "/new") {
        chatLines.clear();
        history.clear();
        if (initSD() && SD.exists(HIST_PATH)) SD.remove(HIST_PATH);
        showChatHeader();
        addChatText("Conversation cleared.", TFT_GREEN);
    } else if (cmd == "/memory") {
        std::vector<String> mv = memLines();
        if (mv.empty()) addChatText("(memory is empty)", TFT_DARKGREY);
        for (size_t i = 0; i < mv.size(); i++) addChatText(String((int)i + 1) + ". " + mv[i], TFT_DARKGREY);
        if (!mv.empty()) addChatText("/forget N - delete item, /learn - learn from chat", TFT_DARKGREY);
    } else if (cmd == "/remember") {
        if (arg.length() == 0) addChatText("Usage: /remember text", TFT_RED);
        else if (addMemory(arg)) addChatText("Remembered.", TFT_GREEN);
        else addChatText("Failed: memory is full or SD is unavailable.", TFT_RED);
    } else if (cmd == "/forget") {
        if (arg.length() == 0) {
            memoryText = "";
            saveMemory();
            addChatText("Memory erased.", TFT_GREEN);
        } else {
            int n = arg.toInt();
            std::vector<String> mv = memLines();
            if (n >= 1 && n <= (int)mv.size()) {
                mv.erase(mv.begin() + (n - 1));
                memRebuild(mv);
                addChatText("Item " + String(n) + " deleted.", TFT_GREEN);
            } else {
                addChatText("Usage: /forget N (number from /memory) or /forget", TFT_RED);
            }
        }
    } else if (cmd == "/todo") {
        if (!todoLoaded) todoLoad();
        if (arg.length() == 0) addChatText("Usage: /todo task text", TFT_RED);
        else { todos.push_back(arg); todoSave(); addChatText("Task added: " + arg, TFT_GREEN); }
    } else if (cmd == "/todos") {
        if (!todoLoaded) todoLoad();
        if (todos.empty()) addChatText("(no tasks)", TFT_DARKGREY);
        for (size_t i = 0; i < todos.size(); i++) addChatText(String((int)i + 1) + ". " + todos[i], TFT_DARKGREY);
    } else if (cmd == "/ok") {
        if (!todoLoaded) todoLoad();
        int n = arg.toInt();
        if (n < 1 || n > (int)todos.size()) addChatText("Usage: /ok N (number from /todos)", TFT_RED);
        else { todos.erase(todos.begin() + (n - 1)); todoSave(); addChatText("Done, task completed.", TFT_GREEN); }
    } else if (cmd == "/note") {
        if (arg.length() == 0) addChatText("Usage: /note text", TFT_RED);
        else { noteAppend(arg); addChatText("Note saved.", TFT_GREEN); }
    } else if (cmd == "/notes") {
        std::vector<String> nv = noteTail(6);
        if (nv.empty()) addChatText("(no notes)", TFT_DARKGREY);
        for (size_t i = 0; i < nv.size(); i++) addChatText(nv[i], TFT_DARKGREY);
    } else if (cmd == "/weather") {
        addChatText("Fetching weather...", TFT_ORANGE);
        redrawAI();
        if (weatherUpdate(true)) addChatText(wxContext(), TFT_GREEN);
        else addChatText("Could not get the weather (no network?).", TFT_RED);
    } else if (cmd == "/learn") {
        addChatText("Analyzing the conversation...", TFT_ORANGE);
        redrawAI();
        addChatText(memLearn(), TFT_GREEN);
    } else if (cmd == "/time") {
        String tc = timeContext();
        if (tc.length() > 0) addChatText(tc, TFT_GREEN);
        else addChatText("Time not received yet: Wi-Fi required.", TFT_RED);
    } else if (cmd == "/event") {
        calEnsure();
        long d = 0;
        int m = -1;
        String tx;
        if (arg.length() == 0 || !calParse(arg, d, m, tx)) {
            addChatText("Usage: /event DD.MM [HH:MM] text, or today/tomorrow. Needs the time (Wi-Fi).", TFT_RED);
        } else {
            CalEv e;
            e.day = d; e.mins = m; e.text = tx;
            calEvents.push_back(e);
            calSort();
            calSave();
            addChatText("In calendar: " + calLine(d, m, tx, todayKey()), TFT_GREEN);
        }
    } else if (cmd == "/events") {
        calEnsure();
        long t = todayKey();
        if (calEvents.empty()) addChatText("(no events)", TFT_DARKGREY);
        for (size_t i = 0; i < calEvents.size(); i++) {
            String ln = t ? calLine(calEvents[i].day, calEvents[i].mins, calEvents[i].text, t) : calEvents[i].text;
            addChatText(String((int)i + 1) + ". " + ln, TFT_DARKGREY);
        }
    } else if (cmd == "/done") {
        calEnsure();
        int n = arg.toInt();
        if (n < 1 || n > (int)calEvents.size()) {
            addChatText("Usage: /done N (number from /events)", TFT_RED);
        } else {
            calEvents.erase(calEvents.begin() + (n - 1));
            calSave();
            addChatText("Event deleted.", TFT_GREEN);
        }
    } else if (cmd == "/web") {
        if (arg == "on") { web_search = true; saveScores(); addChatText("Search enabled permanently: ROCKET decides when to google (paid per search on Polza).", TFT_GREEN); }
        else if (arg == "off") { web_search = false; saveScores(); addChatText("Search disabled permanently. /news and /web still work on demand.", TFT_GREEN); }
        else addChatText("Usage: /web question, or /web on|off", TFT_RED);
    } else if (cmd == "/cost") {
        if (arg == "reset") {
            tokIn = 0; tokOut = 0; costRub = 0;
            saveScores();
            addChatText("Spending counter reset.", TFT_GREEN);
        } else {
            char b[72];
            snprintf(b, sizeof(b), "Total spent: %.2f", sessionCost());
            addChatText(String(b), TFT_GREEN);
            snprintf(b, sizeof(b), "Tokens: in %lu, out %lu", tokIn, tokOut);
            addChatText(String(b), TFT_DARKGREY);
            addChatText("/cost reset - zero the counter", TFT_DARKGREY);
        }
    } else if (cmd == "/status") {
        char b[72];
        addChatText("Model: " + ai_model, TFT_DARKGREY);
        snprintf(b, sizeof(b), "Tokens in:%lu out:%lu", tokIn, tokOut);
        addChatText(String(b), TFT_DARKGREY);
        snprintf(b, sizeof(b), "Total spent ~%.3f", sessionCost());
        addChatText(String(b), TFT_DARKGREY);
        bool wc = (WiFi.status() == WL_CONNECTED);
        snprintf(b, sizeof(b), "WiFi:%s RSSI:%d Bat:%d%% Heap:%u", wc ? "ok" : "off", wc ? WiFi.RSSI() : 0,
                 batteryPercent(), (unsigned)ESP.getFreeHeap());
        addChatText(String(b), TFT_DARKGREY);
    } else if (cmd == "/bright") {
        int n = arg.toInt();
        if (n >= 1 && n <= 9) {
            brightLevel = n;
            applyBrightness();
            saveScores();
            addChatText("Brightness: " + String(n), TFT_GREEN);
        } else {
            addChatText("Usage: /bright 1-9", TFT_RED);
        }
    } else if (cmd == "/wifi") {
        if (arg == "off") {
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
            wifiStarted = false;
            ntpStarted = false;
            aiWifiConnecting = false;
            addChatText("Wi-Fi turned off.", TFT_GREEN);
        } else if (arg == "on") {
            if (wifi_ssid.length() == 0) {
                addChatText("No WiFi: add one in the Wi-Fi Manager (menu)", TFT_RED);
            } else {
                WiFi.mode(WIFI_STA);
                WiFi.begin(wifi_ssid.c_str(), wifi_pass.c_str());
                wifiStarted = true;
                aiWifiConnecting = true;
                aiWifiTimer = millis();
                addChatText("Connecting to WiFi...", TFT_ORANGE);
            }
        } else {
            addChatText("Usage: /wifi on|off", TFT_RED);
        }
    } else {
        addChatText("Unknown command. /help", TFT_RED);
    }
}

void initAITerminal() {
    setChatFont();
    lineH = canvas.fontHeight();
    if (lineH < 8) lineH = 10;
    sepY = 135 - lineH - 4;
    viewLines = sepY / lineH;

    chatLines.clear();
    chatScrollY = 0;
    inputBuffer = "";
    chatEnterAt = millis();
    loadHistory();

    showChatHeader();
    if (history.size() > 0) {
        addChatText("(I remember the last messages: " + String((int)history.size()) + ")", TFT_DARKGREY);
        // show the last exchange in grey so you can see where you stopped
        size_t from = history.size() >= 2 ? history.size() - 2 : 0;
        for (size_t i = from; i < history.size(); i++) {
            String t = history[i].text;
            utf8Trim(t, 220);
            addChatText(String(history[i].role[0] == 'u' ? "> " : "") + t, TFT_DARKGREY);
        }
    }

    if (!sdReady) addChatText("SD card not found (FAT32?)", TFT_RED);
    else if (cfgError) addChatText("config.json: JSON syntax error", TFT_RED);
    if (api_key.length() == 0) addChatText("No api_key in /config.json", TFT_RED);

    if (wifi_ssid.length() == 0) {
        addChatText("No WiFi: add one in the Wi-Fi Manager (menu)", TFT_RED);
        aiWifiConnecting = false;
    } else if (WiFi.status() == WL_CONNECTED) {
        addChatText("WiFi connected", TFT_GREEN);
        aiWifiConnecting = false;
    } else {
        addChatText("Connecting to WiFi...", TFT_ORANGE);
        if (!wifiStarted) {
            WiFi.mode(WIFI_STA);
            WiFi.begin(wifi_ssid.c_str(), wifi_pass.c_str());
            wifiStarted = true;
        }
        aiWifiConnecting = true;
        aiWifiTimer = millis();
    }
    redrawAI();
}

void loopAI() {
    bool dirty = false;

    if (aiWifiConnecting) {
        if (WiFi.status() == WL_CONNECTED) {
            addChatText("WiFi connected", TFT_GREEN);
            aiWifiConnecting = false;
            dirty = true;
        } else if (millis() - aiWifiTimer > 15000) {
            addChatText("WiFi timeout. Offline.", TFT_RED);
            aiWifiConnecting = false;
            dirty = true;
        }
    }

    // Greeting once per power-on: wait for NTP time (but no longer than 6 seconds after entering the chat)
    if (!greeted && greeting_enabled && !aiWifiConnecting && api_key.length() > 0 && WiFi.status() == WL_CONNECTED &&
        (timeContext().length() > 0 || millis() - chatEnterAt > 6000)) {
        greeted = true;
        while (chatLines.size() > 200) chatLines.erase(chatLines.begin());
        size_t gi = chatLines.size();
        printToAI("ROCKET is thinking...", TFT_ORANGE);
        String gp = String("The owner has just opened the chat. Greet them. ") + timeContext() +
                    " Reply with ONE short sentence (up to 20 words) in your sarcastic style, play on the time of day and, if relevant, "
                    "mention one fact about them from memory (do not recite everything). No markdown.";
        bool gok = false;
        String gr = askLLM(gp, false, 150, 20000, gok);
        if (gi <= chatLines.size()) chatLines.erase(chatLines.begin() + gi, chatLines.end());
        if (gok) addChatText(gr, TFT_WHITE);
        dirty = true;
    }

    if (ev.arrowEdge == ARROW_UP && chatScrollY > 0) {
        chatScrollY = max(0, chatScrollY - 3);
        dirty = true;
    }
    if (ev.arrowEdge == ARROW_DOWN) {
        int maxScroll = max(0, (int)chatLines.size() - viewLines);
        if (chatScrollY < maxScroll) {
            chatScrollY = min(maxScroll, chatScrollY + 3);
            dirty = true;
        }
    }

    if (ev.tab || ev.fnSpace) {
        isRussianLayout = !isRussianLayout;
        dirty = true;
    }

    if (ev.del && inputBuffer.length() > 0) {
        utf8PopBack(inputBuffer);
        dirty = true;
    }

    for (char c : ev.chars) {
        if (c < 32 || c > 126) continue;
        if (inputBuffer.length() > 400) break;
        if (isRussianLayout) appendRu(inputBuffer, c);
        else inputBuffer += c;
        dirty = true;
    }

    if (ev.enter && inputBuffer.length() > 0 && !aiWifiConnecting) {
        String p = inputBuffer;
        inputBuffer = "";
        String shown = p;
        bool toAI = !p.startsWith("/");
        if (!toAI) {
            String low = p;
            low.toLowerCase();
            if (low == "/news" || low.startsWith("/news ")) {
                String topic = (p.length() > 6) ? p.substring(6) : String("");
                topic.trim();
                p = String("Find the most important fresh news on the internet") +
                    (topic.length() > 0 ? String(" on the topic: ") + topic : String(" for today")) +
                    ". Give 4-5 short points with dates and numbers. Only what you actually found, no inventions; if you found nothing, say so.";
                webOnce = true;
                toAI = true;
            } else if (low == "/roast") {
                p = String("Roast the owner based on their game stats: snake ") + String(snakeHighScore) + ", tetris " + String(tetrisHighScore) +
                    ", race " + String(raceHighScore) + ", pong " + String(pongHighScore) + ", Flappy " + String(flappyHighScore) +
                    ", platformer " + String(runHighScore) + ", Breakout " + String(brickHighScore) + ", 2048 " + String(g2048HighScore) +
                    "; games played " + String(gamesPlayed) + ". At most 4 sentences, sharp but friendly, with one specific number.";
                toAI = true;
            } else if (low.startsWith("/web ") && low != "/web on" && low != "/web off") {
                p = p.substring(5);
                p.trim();
                if (p.length() == 0) p = shown;
                else { webOnce = true; toAI = true; }
            }
        }
        if (!toAI) {
            handleCommand(p);
        } else {
            printToAI("> " + shown, TFT_CYAN);
            while (chatLines.size() > 200) chatLines.erase(chatLines.begin());  // room for the streamed reply
            size_t thinkIdx = chatLines.size();
            printToAI("ROCKET is thinking...", TFT_ORANGE);

            bool ok = false;
            String ans;
            if (stream_enabled) {
                ans = askStream(p, ok, thinkIdx);
                if (!ok && streamFallback) ans = askLLM(p, true, ai_max_tokens, 120000, ok);
            } else {
                ans = askLLM(p, true, ai_max_tokens, 120000, ok);  // blocking call, up to 120 s
            }

            if (thinkIdx <= chatLines.size()) chatLines.erase(chatLines.begin() + thinkIdx, chatLines.end());
            webOnce = false;
            if (scoreDirty) saveScores();
            if (ok) {
                history.push_back({"user", p});
                String h = ans;
                utf8Trim(h, 700);
                history.push_back({"assistant", h});
                while (history.size() > 12) history.erase(history.begin());
                saveHistory();
                addChatText(ans, TFT_WHITE);
            } else {
                addChatText(ans, TFT_RED);
            }
        }
        dirty = true;
    }

    if (dirty) redrawAI();
}

// ----- ROCKET's comment on the game-over screen -----
static std::vector<String> wrapLines(const String& text, int maxW, int maxLines) {
    std::vector<String> out;
    String cur;
    int n = text.length();
    int i = 0;
    while (i < n && (int)out.size() < maxLines) {
        int len = utf8CharLen((uint8_t)text[i]);
        if (i + len > n) len = n - i;
        String ch = text.substring(i, i + len);
        i += len;
        if (cur.length() > 0 && canvas.textWidth((cur + ch).c_str()) > maxW) {
            int sp = cur.lastIndexOf(' ');
            if (sp > 0 && ch != " ") {
                out.push_back(cur.substring(0, sp));
                cur = cur.substring(sp + 1) + ch;
            } else {
                out.push_back(cur);
                cur = (ch == " ") ? String("") : ch;
            }
        } else {
            cur += ch;
        }
    }
    if (cur.length() > 0 && (int)out.size() < maxLines) out.push_back(cur);
    return out;
}

void noteRecord() {
    static const char* PH[8] = {"At last!", "Whoa, nice one!", "You're on fire!", "What speed!",
                                "Good for something after all", "Awesome!", "You'll tear it all up", "A record, wow!"};
    bannerText = PH[random(0, 8)];
    bannerUntil = millis() + 2500;
}

// sliding banner: slides down smoothly, then slides back out
void drawBanner() {
    unsigned long now = millis();
    if (now >= bannerUntil) return;
    long left = (long)(bannerUntil - now);
    long since = 2500 - left;
    float k = 1.0f;
    if (since < 220) k = since / 220.0f;
    else if (left < 220) k = left / 220.0f;
    if (k < 0) k = 0;
    float e = 1.0f - (1.0f - k) * (1.0f - k);
    int y = 24 - (int)((1.0f - e) * 44);
    setChatFont();
    aaRR(8, y, 224, 26, 7, TFT_BLACK);
    canvas.drawRoundRect(8, y, 224, 26, 7, TFT_YELLOW);
    canvas.setTextDatum(textdatum_t::top_center);
    canvas.setTextColor(TFT_YELLOW);
    canvas.drawString("NEW RECORD!", 120, y + 3);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString(bannerText, 120, y + 14);
    canvas.setTextDatum(textdatum_t::top_left);
    setUiFont();
}

void drawGameComment() {
    if (!commentBusy && gameComment.length() == 0) return;
    setChatFont();
    canvas.fillRect(4, 88, 232, 44, TFT_BLACK);
    canvas.drawRect(4, 88, 232, 44, TFT_GREEN);
    canvas.setTextColor(TFT_GREEN);
    if (commentBusy) {
        canvas.drawString("ROCKET is thinking...", 9, 92);
    } else {
        std::vector<String> ls = wrapLines(gameComment, 222, 3);
        for (size_t i = 0; i < ls.size(); i++) canvas.drawString(ls[i], 9, 91 + (int)i * 11);
    }
    setUiFont();
}

// ================= 2. SNAKE =================
const int SN_COLS = 29, SN_ROWS = 14, SN_OX = 4, SN_OY = 21, SN_CELL = 8;
struct Pt { int x, y; };
std::vector<Pt> snake;
Pt snakeApple = {0, 0};
int sDirX = 1, sDirY = 0, sNextX = 1, sNextY = 0;
int sScore = 0;
bool sGameOver = false;
unsigned long sLastTick = 0;

void spawnSnakeApple() {
    if ((int)snake.size() >= SN_COLS * SN_ROWS) return;
    bool occupied;
    do {
        snakeApple.x = random(0, SN_COLS);
        snakeApple.y = random(0, SN_ROWS);
        occupied = false;
        for (auto& p : snake) {
            if (p.x == snakeApple.x && p.y == snakeApple.y) { occupied = true; break; }
        }
    } while (occupied);
}

void initSnake() {
    snake.clear();
    snake.push_back({14, 7});
    snake.push_back({13, 7});
    snake.push_back({12, 7});
    sDirX = sNextX = 1;
    sDirY = sNextY = 0;
    sScore = 0;
    sGameOver = false;
    spawnSnakeApple();
    sLastTick = millis();
    gameComment = "";
    gameCommentDone = false;
    roundRecord = false;
}

void drawSnake() {
    canvas.fillSprite(TFT_BLACK);
    setUiFont();
    char buf[48];
    snprintf(buf, sizeof(buf), "SNAKE | SCORE:%03d  HI:%03d", sScore, snakeHighScore);
    drawBar(TFT_CYAN, buf, 20);
    canvas.drawRect(0, 20, 240, 115, TFT_CYAN);
    aaCirc(SN_OX + snakeApple.x * SN_CELL + 4, SN_OY + snakeApple.y * SN_CELL + 4, 3, TFT_RED);
    for (size_t i = 0; i < snake.size(); i++) {
        aaRect(SN_OX + snake[i].x * SN_CELL, SN_OY + snake[i].y * SN_CELL, 7, 7,
                        (i == 0) ? TFT_WHITE : TFT_GREEN);
    }
    if (sGameOver) { centerText("GAME OVER  [ENTER]", 62, TFT_RED); drawGameComment(); }
    drawBanner();
    canvas.pushSprite(0, 0);
}

void snakeGameOver() {
    sGameOver = true;
    if (scoreDirty) saveScores();
}

void updateSnake() {
    if (sGameOver) return;
    sDirX = sNextX;
    sDirY = sNextY;
    Pt h = {snake[0].x + sDirX, snake[0].y + sDirY};
    if (h.x < 0 || h.x >= SN_COLS || h.y < 0 || h.y >= SN_ROWS) { snakeGameOver(); return; }

    bool eat = (h.x == snakeApple.x && h.y == snakeApple.y);
    size_t limit = snake.size() - (eat ? 0 : 1);  // the tail frees up if we are not eating
    for (size_t i = 0; i < limit; i++) {
        if (snake[i].x == h.x && snake[i].y == h.y) { snakeGameOver(); return; }  // ran into itself
    }

    snake.insert(snake.begin(), h);
    if (eat) {
        sScore += 10;
        if (sScore > snakeHighScore) { if (!roundRecord && snakeHighScore > 0) noteRecord(); roundRecord = true; snakeHighScore = sScore; markScoresDirty(); }
        spawnSnakeApple();
    } else {
        snake.pop_back();
    }
}

void loopSnake() {
    if (handlePause(sGameOver, drawSnake)) return;
    if (ev.arrowEdge == ARROW_LEFT  && sDirX != 1)  { sNextX = -1; sNextY = 0; }
    if (ev.arrowEdge == ARROW_RIGHT && sDirX != -1) { sNextX = 1;  sNextY = 0; }
    if (ev.arrowEdge == ARROW_UP    && sDirY != 1)  { sNextX = 0;  sNextY = -1; }
    if (ev.arrowEdge == ARROW_DOWN  && sDirY != -1) { sNextX = 0;  sNextY = 1; }
    if (ev.enter && sGameOver) { initSnake(); drawSnake(); return; }

    static const int SN_BASE[3] = {170, 140, 105};
    static const int SN_MIN[3] = {95, 70, 50};
    unsigned long interval = max(SN_MIN[gameDiff], SN_BASE[gameDiff] - (sScore / 10) * 3);
    if (millis() - sLastTick >= interval) {
        sLastTick = millis();
        updateSnake();
        drawSnake();
    }
}

// ================= 3. TETRIS =================
const int T_COLS = 10, T_ROWS = 12, T_CELL = 9, T_OX = 75, T_OY = 24;
uint8_t tField[T_ROWS][T_COLS];
int cur[4][2];
int tId = 0, pieceX = 0, pieceY = 0;
int tScore = 0, tLines = 0;
bool tGameOver = false;
unsigned long tLastTick = 0;

// Cell coordinates relative to the pivot point
const int SHAPES[7][4][2] = {
    {{-1,0},{0,0},{1,0},{2,0}},    // I
    {{0,0},{1,0},{0,1},{1,1}},     // O
    {{-1,0},{0,0},{1,0},{0,1}},    // T
    {{0,0},{1,0},{-1,1},{0,1}},    // S
    {{-1,0},{0,0},{0,1},{1,1}},    // Z
    {{-1,0},{0,0},{1,0},{1,1}},    // J
    {{-1,0},{0,0},{1,0},{-1,1}}    // L
};
const uint16_t T_COLORS[7] = {TFT_CYAN, TFT_YELLOW, TFT_MAGENTA, TFT_GREEN, TFT_RED, TFT_BLUE, TFT_ORANGE};
const int LINE_SCORE[5] = {0, 100, 300, 500, 800};

bool tFits(const int p[4][2], int px, int py) {
    for (int i = 0; i < 4; i++) {
        int nx = px + p[i][0];
        int ny = py + p[i][1];
        if (nx < 0 || nx >= T_COLS || ny >= T_ROWS) return false;
        if (ny >= 0 && tField[ny][nx]) return false;
    }
    return true;
}

void spawnTetrisPiece() {
    tId = random(0, 7);
    pieceX = T_COLS / 2;
    pieceY = 0;
    for (int i = 0; i < 4; i++) {
        cur[i][0] = SHAPES[tId][i][0];
        cur[i][1] = SHAPES[tId][i][1];
    }
    if (!tFits(cur, pieceX, pieceY)) {
        tGameOver = true;
        if (scoreDirty) saveScores();
    }
}

void initTetris() {
    memset(tField, 0, sizeof(tField));
    tScore = 0;
    tLines = 0;
    tGameOver = false;
    gameComment = "";
    gameCommentDone = false;
    roundRecord = false;
    spawnTetrisPiece();
    tLastTick = millis();
}

void drawTetris() {
    canvas.fillSprite(TFT_BLACK);
    setUiFont();
    char buf[48];
    snprintf(buf, sizeof(buf), "TETRIS | SCORE:%04d  HI:%04d", tScore, tetrisHighScore);
    drawBar(TFT_MAGENTA, buf, 20);
    canvas.drawRect(T_OX - 1, T_OY - 1, T_COLS * T_CELL + 2, T_ROWS * T_CELL + 2, TFT_WHITE);
    for (int y = 0; y < T_ROWS; y++)
        for (int x = 0; x < T_COLS; x++)
            if (tField[y][x])
                aaRect(T_OX + x * T_CELL, T_OY + y * T_CELL, T_CELL - 1, T_CELL - 1, T_COLORS[tField[y][x] - 1]);
    if (!tGameOver) {
        for (int i = 0; i < 4; i++) {
            int ny = pieceY + cur[i][1];
            if (ny < 0) continue;
            aaRect(T_OX + (pieceX + cur[i][0]) * T_CELL, T_OY + ny * T_CELL,
                            T_CELL - 1, T_CELL - 1, T_COLORS[tId]);
        }
    } else {
        centerText("GAME OVER", 55, TFT_RED);
        centerText("[ENTER]", 68, TFT_RED);
        drawGameComment();
    }
    drawBanner();
    canvas.pushSprite(0, 0);
}

void lockTetrisPiece() {
    for (int i = 0; i < 4; i++) {
        int nx = pieceX + cur[i][0];
        int ny = pieceY + cur[i][1];
        if (ny < 0) { tGameOver = true; if (scoreDirty) saveScores(); return; }
        tField[ny][nx] = tId + 1;
    }
    int cleared = 0;
    for (int y = T_ROWS - 1; y >= 0;) {
        bool full = true;
        for (int x = 0; x < T_COLS; x++) if (!tField[y][x]) { full = false; break; }
        if (full) {
            for (int ty = y; ty > 0; ty--)
                for (int tx = 0; tx < T_COLS; tx++) tField[ty][tx] = tField[ty - 1][tx];
            for (int tx = 0; tx < T_COLS; tx++) tField[0][tx] = 0;
            cleared++;  // do not decrease y: a new row at this spot may also be full
        } else {
            y--;
        }
    }
    if (cleared > 0) {
        tLines += cleared;
        tScore += LINE_SCORE[cleared];
        if (tScore > tetrisHighScore) { if (!roundRecord && tetrisHighScore > 0) noteRecord(); roundRecord = true; tetrisHighScore = tScore; markScoresDirty(); }
    }
    spawnTetrisPiece();
}

void tetrisStepDown() {
    if (tGameOver) return;
    if (tFits(cur, pieceX, pieceY + 1)) pieceY++;
    else lockTetrisPiece();
}

void tetrisRotate() {
    if (tId == 1) return;  // the square does not rotate
    int r[4][2];
    for (int i = 0; i < 4; i++) {
        r[i][0] = -cur[i][1];
        r[i][1] = cur[i][0];
    }
    const int kicks[5] = {0, -1, 1, -2, 2};
    for (int k = 0; k < 5; k++) {
        if (tFits(r, pieceX + kicks[k], pieceY)) {
            for (int i = 0; i < 4; i++) { cur[i][0] = r[i][0]; cur[i][1] = r[i][1]; }
            pieceX += kicks[k];
            return;
        }
    }
}

void loopTetris() {
    if (handlePause(tGameOver, drawTetris)) return;
    bool redraw = false;

    if (ev.enter && tGameOver) { initTetris(); drawTetris(); return; }

    if (!tGameOver) {
        if (ev.arrowEdge == ARROW_LEFT  && tFits(cur, pieceX - 1, pieceY)) { pieceX--; redraw = true; }
        if (ev.arrowEdge == ARROW_RIGHT && tFits(cur, pieceX + 1, pieceY)) { pieceX++; redraw = true; }
        if (ev.arrowEdge == ARROW_DOWN) { tetrisStepDown(); tLastTick = millis(); redraw = true; }
        if (ev.arrowEdge == ARROW_UP)   { tetrisRotate(); redraw = true; }
        if (ev.space) {  // hard drop
            while (tFits(cur, pieceX, pieceY + 1)) pieceY++;
            lockTetrisPiece();
            tLastTick = millis();
            redraw = true;
        }
    }

    static const int TT_BASE[3] = {800, 600, 420};
    static const int TT_MIN[3] = {200, 120, 80};
    unsigned long interval = max(TT_MIN[gameDiff], TT_BASE[gameDiff] - (tLines / 5) * 50);
    if (millis() - tLastTick >= interval) {
        tLastTick = millis();
        tetrisStepDown();
        redraw = true;
    }
    if (redraw) drawTetris();  // redraw right after the key press, not once per 600 ms
}

// ================= 4. RACE =================
const int LANE_X[3] = {77, 112, 147};  // car's left edge in each lane (road 50..190)
int pLane = 1, eLane = 1;
float enemyCarY = -30;
int rScore = 0;
bool rGameOver = false;
float rSpeed = 4.0f;
const float RC_START[3] = {3.0f, 4.0f, 5.5f};
const float RC_MAX[3] = {9.0f, 12.0f, 14.0f};
float rDash = 0;
unsigned long rLastTick = 0;

void initRace() {
    pLane = 1;
    eLane = random(0, 3);
    enemyCarY = -30;
    rScore = 0;
    rGameOver = false;
    rSpeed = RC_START[gameDiff];
    rDash = 0;
    rLastTick = millis();
    gameComment = "";
    gameCommentDone = false;
    roundRecord = false;
}

void drawRace() {
    canvas.fillSprite(TFT_BLACK);
    setUiFont();
    aaRect(40, 20, 10, 115, TFT_DARKGREY);
    aaRect(190, 20, 10, 115, TFT_DARKGREY);
    for (int sepX = 101; sepX <= 137; sepX += 36)
        for (int y = -20 + ((int)rDash % 20); y < 135; y += 20)
            if (y >= 20) aaRect(sepX, y, 2, 10, TFT_WHITE);
    aaRect(LANE_X[pLane], 105, 16, 24, TFT_GREEN);
    aaRect(LANE_X[eLane], (int)enemyCarY, 16, 24, TFT_RED);
    char buf[48];
    snprintf(buf, sizeof(buf), "RACE | SCORE:%03d  HI:%03d", rScore, raceHighScore);
    drawBar(TFT_ORANGE, buf, 20);
    if (rGameOver) { centerText("GAME OVER  [ENTER]", 62, TFT_RED); drawGameComment(); }
    drawBanner();
    canvas.pushSprite(0, 0);
}

void updateRace() {
    if (rGameOver) return;
    enemyCarY += rSpeed;
    rDash += rSpeed;
    if (enemyCarY > 135) {
        enemyCarY = -30;
        eLane = random(0, 3);
        rScore += 10;
        if (rSpeed < RC_MAX[gameDiff]) rSpeed += 0.3f;
        if (rScore > raceHighScore) { if (!roundRecord && raceHighScore > 0) noteRecord(); roundRecord = true; raceHighScore = rScore; markScoresDirty(); }
    }
    if (eLane == pLane && enemyCarY + 24 >= 105 && enemyCarY <= 129) {
        rGameOver = true;
        if (scoreDirty) saveScores();
    }
}

void loopRace() {
    if (handlePause(rGameOver, drawRace)) return;
    if (ev.arrowEdge == ARROW_LEFT  && pLane > 0) pLane--;
    if (ev.arrowEdge == ARROW_RIGHT && pLane < 2) pLane++;
    if (ev.enter && rGameOver) { initRace(); drawRace(); return; }

    if (millis() - rLastTick >= 30) {
        rLastTick = millis();
        updateRace();
        drawRace();
    }
}

// ================= 5. PONG =================
const int PAD_H = 24, PAD_W = 6, PL_X = 10, CPU_X = 224, FIELD_TOP = 20, FIELD_BOT = 135;
float paddlePlayerY = 55, paddleCpuY = 55;
float ballX = 120, ballY = 77, ballVx = -3.0f, ballVy = 1.5f;
int pScore = 0;
bool pGameOver = false;
unsigned long pLastTick = 0;
const float PONG_CPU[3] = {1.4f, 2.0f, 2.8f};

void serveBall() {
    ballX = 120;
    ballY = 77;
    ballVx = -3.0f;
    ballVy = (random(0, 2) ? 1.5f : -1.5f);
}

void initPong() {
    paddlePlayerY = 55;
    paddleCpuY = 55;
    pScore = 0;
    pGameOver = false;
    gameComment = "";
    gameCommentDone = false;
    roundRecord = false;
    serveBall();
    pLastTick = millis();
}

void drawPong() {
    canvas.fillSprite(TFT_BLACK);
    setUiFont();
    for (int y = FIELD_TOP; y < FIELD_BOT; y += 10) aaRect(119, y, 2, 5, TFT_DARKGREY);
    aaRect(PL_X, (int)paddlePlayerY, PAD_W, PAD_H, TFT_WHITE);
    aaRect(CPU_X, (int)paddleCpuY, PAD_W, PAD_H, TFT_WHITE);
    aaCirc((int)ballX, (int)ballY, 3, TFT_RED);
    char buf[40];
    snprintf(buf, sizeof(buf), "PONG | SCORE:%02d  HI:%02d", pScore, pongHighScore);
    drawBar(TFT_YELLOW, buf, 18);
    if (pGameOver) { centerText("GAME OVER  [ENTER]", 65, TFT_RED); drawGameComment(); }
    drawBanner();
    canvas.pushSprite(0, 0);
}

void updatePong() {
    if (pGameOver) return;

    // Player paddle: moves while the up/down arrow is held
    if (ev.arrowHeld == ARROW_UP)   paddlePlayerY -= 3;
    if (ev.arrowHeld == ARROW_DOWN) paddlePlayerY += 3;
    paddlePlayerY = constrain(paddlePlayerY, (float)FIELD_TOP, (float)(FIELD_BOT - PAD_H));

    ballX += ballVx;
    ballY += ballVy;

    // Walls
    if (ballY < FIELD_TOP + 3) { ballY = FIELD_TOP + 3; ballVy = fabsf(ballVy); }
    if (ballY > FIELD_BOT - 3) { ballY = FIELD_BOT - 3; ballVy = -fabsf(ballVy); }

    // CPU: tracks the ball only when it flies toward it
    float cpuCenter = paddleCpuY + PAD_H / 2.0f;
    if (ballVx > 0) {
        float cpuSpd = PONG_CPU[gameDiff];
        if (ballY > cpuCenter + 3) paddleCpuY += cpuSpd;
        else if (ballY < cpuCenter - 3) paddleCpuY -= cpuSpd;
    } else {
        if (cpuCenter < 77) paddleCpuY += 1;
        else if (cpuCenter > 78) paddleCpuY -= 1;
    }
    paddleCpuY = constrain(paddleCpuY, (float)FIELD_TOP, (float)(FIELD_BOT - PAD_H));

    // Player paddle (area check, not a single point, so the ball does not pass through)
    if (ballVx < 0 && ballX - 3 <= PL_X + PAD_W && ballX + 3 >= PL_X &&
        ballY + 3 >= paddlePlayerY && ballY - 3 <= paddlePlayerY + PAD_H) {
        ballVx = min(fabsf(ballVx) * 1.05f, 7.0f);
        ballX = PL_X + PAD_W + 3;
        ballVy = ((ballY - (paddlePlayerY + PAD_H / 2.0f)) / (PAD_H / 2.0f)) * 3.0f;
        if (fabsf(ballVy) < 0.5f) ballVy = (ballVy < 0) ? -0.5f : 0.5f;
        pScore++;
        if (pScore > pongHighScore) { if (!roundRecord && pongHighScore > 0) noteRecord(); roundRecord = true; pongHighScore = pScore; markScoresDirty(); }
    }

    // CPU paddle
    if (ballVx > 0 && ballX + 3 >= CPU_X && ballX - 3 <= CPU_X + PAD_W &&
        ballY + 3 >= paddleCpuY && ballY - 3 <= paddleCpuY + PAD_H) {
        ballVx = -ballVx;
        ballX = CPU_X - 3;
        ballVy += (ballY - (paddleCpuY + PAD_H / 2.0f)) * 0.1f;
        ballVy = constrain(ballVy, -5.0f, 5.0f);
    }

    if (ballX < 0) {
        pGameOver = true;
        if (scoreDirty) saveScores();
    }
    if (ballX > 240) serveBall();  // CPU missed the ball
}

void loopPong() {
    if (handlePause(pGameOver, drawPong)) return;
    if (ev.enter && pGameOver) { initPong(); drawPong(); return; }

    if (millis() - pLastTick >= 30) {
        pLastTick = millis();
        updatePong();
        drawPong();
    }
}

// ================= PAUSE (P key) =================
bool handlePause(bool over, void (*drawFn)()) {
    bool toggle = false;
    for (char c : ev.chars) if (c == 'p' || c == 'P') toggle = true;
    if (over) { paused = false; return false; }
    if (toggle) {
        paused = !paused;
        pauseDrawn = false;
        if (!paused) {  // leaving pause: reset game timers to avoid a jerk
            sLastTick = tLastTick = rLastTick = pLastTick = millis();
            drawFn();
        }
    }
    if (paused) {
        if (!pauseDrawn) {
            drawFn();
            canvas.fillRect(60, 52, 120, 26, TFT_BLACK);
            canvas.drawRect(60, 52, 120, 26, TFT_YELLOW);
            setUiFont();
            centerText("PAUSED", 56, TFT_YELLOW);
            centerText("[P] resume", 67, TFT_DARKGREY);
            canvas.pushSprite(0, 0);
            pauseDrawn = true;
        }
        return true;
    }
    return false;
}

// ================= HALL OF FAME / INFO =================
void drawHall() {
    canvas.fillSprite(TFT_BLACK);
    setUiFont();
    drawBar(TFT_YELLOW, "HALL OF FAME / INFO", 18);
    char buf[48];
    canvas.setTextColor(TFT_WHITE);
    snprintf(buf, sizeof(buf), "SNAKE  %d", snakeHighScore);   canvas.drawString(buf, 8, 22);
    snprintf(buf, sizeof(buf), "TETRIS %d", tetrisHighScore);  canvas.drawString(buf, 124, 22);
    snprintf(buf, sizeof(buf), "RACE   %d", raceHighScore);    canvas.drawString(buf, 8, 33);
    snprintf(buf, sizeof(buf), "PONG   %d", pongHighScore);    canvas.drawString(buf, 124, 33);
    canvas.setTextColor(TFT_CYAN);
    snprintf(buf, sizeof(buf), "Level: %s", DIFF_NAMES[gameDiff]);  canvas.drawString(buf, 8, 45);
    snprintf(buf, sizeof(buf), "Bright: %d", brightLevel);         canvas.drawString(buf, 124, 45);
    snprintf(buf, sizeof(buf), "Battery: %d%%", batteryPercent()); canvas.drawString(buf, 8, 56);
    snprintf(buf, sizeof(buf), "WiFi: %s", WiFi.status() == WL_CONNECTED ? "ok" : "off"); canvas.drawString(buf, 124, 56);
    snprintf(buf, sizeof(buf), "Tokens %lu/%lu ~%.2f", tokIn, tokOut, sessionCost()); canvas.drawString(buf, 8, 67);
    snprintf(buf, sizeof(buf), "Flap %d Run %d Brk %d 2048 %d", flappyHighScore, runHighScore, brickHighScore, g2048HighScore); canvas.drawString(buf, 8, 78);

    // ROCKET's tip of the day
    canvas.drawRect(4, 90, 232, 34, TFT_GREEN);
    setChatFont();
    if (tipBusy) {
        canvas.setTextColor(TFT_ORANGE);
        canvas.drawString("ROCKET is thinking...", 9, 94);
    } else if (tipText.length() == 0) {
        canvas.setTextColor(TFT_DARKGREY);
        canvas.drawString("Tip of the day: Wi-Fi needed, [R] to request", 9, 94);
    } else {
        canvas.setTextColor(TFT_GREEN);
        std::vector<String> ls = wrapLines(tipText, 222, 3);
        for (size_t i = 0; i < ls.size(); i++) canvas.drawString(ls[i], 9, 92 + (int)i * 10);
    }
    setUiFont();
    canvas.setTextColor(TFT_DARKGREY);
    canvas.drawString("[ENTER] back   [R] new tip", 5, 126);
    canvas.pushSprite(0, 0);
}

void fetchTip() {
    if (api_key.length() == 0 || WiFi.status() != WL_CONNECTED) { drawHall(); return; }
    tipBusy = true;
    drawHall();
    static const char* TOPICS[5] = {"coding", "productivity", "healthy habits", "rest and sleep", "learning"};
    String prompt = String("Give the owner a short TIP OF THE DAY (up to 20 words) on the topic: ") + TOPICS[random(0, 5)] + ". " + timeContext() +
                    " Speak in your sarcastic style, no markdown.";
    bool ok = false;
    String r = askLLM(prompt, false, 150, 20000, ok);
    tipBusy = false;
    tipTried = true;
    if (ok) {
        r.replace("\n", " ");
        utf8Trim(r, 260);
        tipText = r;
    }
    drawHall();
}

void loopHall() {
    for (char c : ev.chars) {
        if (c == 'r' || c == 'R') { fetchTip(); return; }
    }
    if (ev.enter || !ev.chars.empty()) backToMenuFwd();
}

// ================= ROCKET COMMENT AFTER A LOSS =================
// ================= ANIMATIONS (v6.1) =================
// ----- particles: sparks, smoke, bursts -----
struct Prt { float x, y, vx, vy, life, maxLife; uint16_t c; };
std::vector<Prt> prts;
static unsigned long prtLast = 0;
void spawnBurst(float x, float y, uint16_t c, int n) {
    for (int i = 0; i < n && prts.size() < 90; i++) {
        float a = random(0, 628) / 100.0f, sp = 30.0f + random(0, 70);
        Prt p;
        p.x = x; p.y = y;
        p.vx = cosf(a) * sp; p.vy = sinf(a) * sp - 20.0f;
        p.maxLife = 0.35f + random(0, 30) / 100.0f; p.life = p.maxLife;
        p.c = c;
        prts.push_back(p);
    }
}
// camX is the camera offset (for the platformer); particles live in world coordinates
void drawPrts(int camX) {
    unsigned long now = millis();
    float dt = (now - prtLast) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    prtLast = now;
    for (size_t i = 0; i < prts.size();) {
        prts[i].life -= dt;
        if (prts[i].life <= 0) { prts.erase(prts.begin() + i); continue; }
        prts[i].vy += 160.0f * dt;
        prts[i].x += prts[i].vx * dt;
        prts[i].y += prts[i].vy * dt;
        float f = prts[i].life / prts[i].maxLife;
        aaCirc((int)(prts[i].x - camX), (int)prts[i].y, 1 + (int)(f * 2.4f), mixC(prts[i].c, 0xFFFF, (int)(f * 140)));
        i++;
    }
}

// ----- smooth backlight fade when switching screens -----
static int baseBright() { return brightLevel * 28; }
static void fadeOut(int ms) {
    int b = baseBright(), steps = 8;
    for (int i = steps - 1; i >= 0; i--) { M5Cardputer.Display.setBrightness(b * i / steps); delay(ms / steps); }
}
static void fadeIn(int ms, int target) {
    int steps = 10;
    for (int i = 1; i <= steps; i++) { M5Cardputer.Display.setBrightness(target * i / steps); delay(ms / steps); }
}

// ----- boot screen: rocket lift-off, smoke, the title fades in -----
static int bootFade(int t, int start, int dur) {
    float k = (t - start) / (float)dur;
    if (k <= 0) return 0;
    if (k >= 1) return 256;
    return (int)((1.0f - (1.0f - k) * (1.0f - k)) * 256);
}
static void drawBootRocket(int top, int flame) {
    int dy = top - 8;
    uint16_t red = C565(235, 50, 50);
    aaCirc(44, 99 + dy, 9, C565(110, 46, 10));
    canvas.fillTriangle(37, 97 + dy, 51, 97 + dy, 44, 97 + dy + flame, C565(255, 150, 0));
    canvas.fillTriangle(40, 97 + dy, 48, 97 + dy, 44, 97 + dy + flame * 6 / 10, C565(255, 235, 80));
    canvas.fillTriangle(34, 76 + dy, 18, 104 + dy, 34, 94 + dy, red);
    canvas.fillTriangle(54, 76 + dy, 70, 104 + dy, 54, 94 + dy, red);
    aaRR(34, 38 + dy, 20, 54, 4, 0xFFFF);
    canvas.fillTriangle(44, 8 + dy, 34, 38 + dy, 54, 38 + dy, red);
    aaCirc(44, 58 + dy, 8, C565(30, 60, 220));
    aaCirc(44, 58 + dy, 6, C565(0, 235, 255));
    aaCirc(42, 56 + dy, 2, 0xFFFF);
    aaRR(34, 76 + dy, 20, 3, 1, red);
    aaRR(38, 92 + dy, 12, 5, 2, C565(110, 112, 120));
}
void bootAnim() {
    const int TOTAL = 2600;
    unsigned long t0 = millis();
    prts.clear();
    for (;;) {
        int t = (int)(millis() - t0);
        if (t > TOTAL) break;
        vGrad(0, 135, C565(2, 2, 14), C565(10, 12, 34));
        float tr = t < 1100 ? t * 0.003f : 3.3f + (t - 1100) * 0.001f;
        for (int i = 0; i < 26; i++) {
            float y = fmodf(((i * 37) % 135) + tr * (8.0f + (i % 5) * 10.0f), 135.0f);
            int x = (i * 53 + 17) % 240;
            int l = 90 + (int)(60 * sinf(t * 0.004f + i));
            if (i % 4 == 0) aaCirc(x, (int)y, 1, C565(l, l, l + 40));
            else canvas.drawPixel(x, (int)y, C565(l, l, l + 40));
        }
        float p = t < 1000 ? t / 1000.0f : 1.0f;
        float e = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
        int top = 140 - (int)(132 * e) + (t >= 1000 ? (int)(sinf((t - 1000) * 0.006f) * 1.5f) : 0);
        int flame = 12 + (int)random(0, 9) + (int)((1.0f - e) * 16);
        if (t < 1900) {
            Prt s;
            s.x = 44 + random(-3, 4); s.y = top + 100; s.vx = random(-12, 13); s.vy = 25.0f + random(0, 20);
            s.maxLife = 0.5f; s.life = 0.5f; s.c = C565(150, 150, 160);
            if (prts.size() < 60) prts.push_back(s);
        }
        drawPrts(0);
        drawBootRocket(top, flame);
        setUiFont();
        int a1 = bootFade(t, 800, 500);
        if (a1 > 0) {
            canvas.setFont(&fonts::DejaVu24);
            canvas.setTextColor(mixC(0x0000, 0xFFFF, a1));
            canvas.drawString("ROCKET", 92 + (256 - a1) * 24 / 256, 24);
            setUiFont();
        }
        int a2 = bootFade(t, 1000, 500);
        if (a2 > 0) aaRR(92, 54, imax(2, 132 * a2 / 256), 2, 1, C565(235, 50, 50));
        int a3 = bootFade(t, 1200, 400);
        if (a3 > 0) { canvas.setTextColor(mixC(0x0000, C565(0, 255, 0), a3)); canvas.drawString("CYBER-OS v6.1", 92, 62); }
        int a4 = bootFade(t, 1400, 400);
        if (a4 > 0) { canvas.setTextColor(mixC(0x0000, C565(150, 154, 170), a4)); canvas.drawString("Cardputer ADV AI", 92, 75); }
        float pr = t / (float)TOTAL;
        pr = pr * pr * (3.0f - 2.0f * pr);
        aaRR(92, 100, 132, 8, 4, C565(34, 36, 56));
        aaRR(92, 100, imax(8, (int)(132 * pr)), 8, 4, C565(255, 150, 60));
        canvas.pushSprite(0, 0);
        delay(1);
    }
    prts.clear();
}


// ================= v6.1: MASCOT AND NEW GAMES =================
static void shadowText(const char* s, int x, int y, uint16_t col) {
    canvas.setTextColor(0x0000);
    canvas.drawString(s, x + 1, y + 1);
    canvas.setTextColor(col);
    canvas.drawString(s, x, y);
}

static void bigNum(const char* s, int cx, int y, uint16_t col) {
    canvas.setFont(&fonts::DejaVu24);
    canvas.setTextDatum(textdatum_t::top_center);
    canvas.setTextColor(0x0000);
    canvas.drawString(s, cx + 1, y + 1);
    canvas.setTextColor(col);
    canvas.drawString(s, cx, y);
    canvas.setTextDatum(textdatum_t::top_left);
    setUiFont();
}

static void regRecord(int& hi, int sc) {
    if (sc > hi) {
        if (!roundRecord && hi > 0) noteRecord();
        roundRecord = true;
        hi = sc;
        markScoresDirty();
    }
}

static void gameOverOverlay() {
    centerText("GAME OVER  [ENTER]", 62, TFT_RED);
    drawGameComment();
}

static void softClouds(float scroll, float speed, int n, int baseY) {
    uint16_t w = C565(246, 250, 255);
    for (int i = 0; i < n; i++) {
        float cx = fmodf(i * 130.0f - scroll * speed, 390.0f);
        if (cx < 0) cx += 390.0f;
        cx -= 40;
        int cy = baseY + (i * 17) % 40;
        aaCirc((int)cx, cy, 7, w);
        aaCirc((int)cx + 9, cy + 2, 9, w);
        aaCirc((int)cx + 19, cy + 3, 6, w);
    }
}

// ROCKET mascot: orange blocky body, stub arms, four little legs.
// eyes: 0 open, 1 half-closed, 2 happy, 3 sad
void drawClawd(int cx, int cy, int W, int eyes, int legPhase, uint16_t col) {
    int bh = W * 62 / 100;
    int x0 = cx - W / 2, y0 = cy - bh / 2;
    uint16_t dark = C565(55, 30, 24);
    uint16_t shade = mixC(col, 0x0000, 70);
    int lw = imax(2, W / 9), lh = imax(3, W * 16 / 100);
    int lx[4] = {W * 14 / 100, W * 32 / 100, W * 56 / 100, W * 74 / 100};
    for (int i = 0; i < 4; i++) {
        int off = ((i + legPhase) & 1) ? 1 : 0;
        aaRR(x0 + lx[i], y0 + bh - 2 + off, lw, lh, 1, shade);
    }
    int aw = imax(3, W * 14 / 100), ah = imax(4, W * 22 / 100);
    aaRR(x0 - aw + 2, cy + bh * 5 / 100, aw, ah, 2, col);
    aaRR(x0 + W - 2, cy + bh * 5 / 100, aw, ah, 2, col);
    aaRR(x0, y0, W, bh, imax(3, W / 8), col);
    aaRR(x0 + W / 10, y0 + 2, W - W / 5, imax(2, bh / 10), 1, mixC(col, 0xFFFF, 70));
    int ew = imax(2, W * 9 / 100), eh = imax(3, W * 20 / 100);
    int ey = cy - bh / 6 - eh / 2;
    for (int s = -1; s <= 1; s += 2) {
        int ex = cx + s * (W * 22 / 100);
        if (eyes == 0 || eyes == 3) aaRR(ex - ew / 2, ey, ew, eh, ew / 2, dark);
        if (eyes == 1) aaLine(ex - ew, ey + eh / 2, ex + ew, ey + eh / 2, 1.2f, dark);
        if (eyes == 2) {
            aaLine(ex - ew, ey + eh * 0.65f, ex, ey + eh * 0.2f, 1.3f, dark);
            aaLine(ex, ey + eh * 0.2f, ex + ew, ey + eh * 0.65f, 1.3f, dark);
        }
        if (eyes == 3) {
            if (s < 0) aaLine(ex - ew, ey - 1, ex + ew, ey - 4, 1.2f, dark);
            else aaLine(ex - ew, ey - 4, ex + ew, ey - 1, 1.2f, dark);
        }
    }
}

// ================= 7. FLAPPY ROCKET =================
const int FL_BX = 62, FL_GROUND = 118;
bool flGameOver = false, flStarted = false;
int flScore = 0, flAnim = 0;
float flY = 60, flVy = 0, flScroll = 0;
float flPx[3];
int flGap[3];
bool flPass[3];
unsigned long flLast = 0;
bool flFlapQ = false;   // the key press is remembered until the next frame

int flGapH() {
    static const int G[3] = {60, 52, 46};
    return G[gameDiff];
}
void flNewGap(int i) {
    flGap[i] = (int)random(14, FL_GROUND - flGapH() - 14);
    flPass[i] = false;
}
void initFlappy() {
    flGameOver = false; flStarted = false; flScore = 0; flAnim = 0;
    flY = 60; flVy = 0; flScroll = 0;
    for (int i = 0; i < 3; i++) { flPx[i] = 250.0f + i * 100; flNewGap(i); }
    flLast = millis(); flFlapQ = false;
    gameComment = ""; gameCommentDone = false; roundRecord = false;
}
static void drawPipe(int x, int gapTop, int gapH) {
    uint16_t g1 = C565(66, 176, 60), g2 = C565(130, 224, 96), g3 = C565(34, 112, 44);
    int gb = gapTop + gapH;
    canvas.fillRect(x + 2, 0, 20, gapTop, g1);
    canvas.fillRect(x + 4, 0, 3, gapTop, g2);
    canvas.fillRect(x + 17, 0, 3, gapTop, g3);
    aaRR(x, gapTop - 9, 24, 9, 3, g1);
    canvas.drawFastHLine(x + 3, gapTop - 7, 16, g2);
    canvas.fillRect(x + 2, gb + 8, 20, FL_GROUND - gb - 8, g1);
    canvas.fillRect(x + 4, gb + 8, 3, FL_GROUND - gb - 8, g2);
    canvas.fillRect(x + 17, gb + 8, 3, FL_GROUND - gb - 8, g3);
    aaRR(x, gb, 24, 9, 3, g1);
    canvas.drawFastHLine(x + 3, gb + 2, 16, g2);
}
void drawFlappy() {
    vGrad(0, FL_GROUND, C565(70, 160, 240), C565(196, 230, 255));
    for (int i = 0; i < 4; i++) {
        float hx = fmodf(i * 90.0f - flScroll * 0.5f, 360.0f);
        if (hx < 0) hx += 360.0f;
        aaCirc((int)hx - 60, FL_GROUND + 12, 38, C565(128, 204, 146));
    }
    softClouds(flScroll, 0.25f, 3, 10);
    for (int i = 0; i < 3; i++) if (flPx[i] > -30 && flPx[i] < 245) drawPipe((int)flPx[i], flGap[i], flGapH());
    canvas.fillRect(0, FL_GROUND, 240, 135 - FL_GROUND, C565(226, 204, 124));
    canvas.fillRect(0, FL_GROUND, 240, 4, C565(92, 192, 72));
    int off = (int)fmodf(flScroll, 12.0f);
    for (int x = -off; x < 240; x += 12) canvas.fillRect(x, FL_GROUND + 9, 6, 3, C565(204, 178, 98));
    drawClawd(FL_BX, (int)flY, 20, flVy < -30 ? 2 : 0, flAnim, C565(217, 119, 87));
    char b[16];
    if (flStarted) { snprintf(b, sizeof(b), "%d", flScore); bigNum(b, 120, 4, 0xFFFF); }
    else centerText("SPACE / ENTER = FLAP", 30, 0xFFFF);
    snprintf(b, sizeof(b), "HI %d", flappyHighScore);
    shadowText(b, 200, 3, 0xFFFF);
    drawPrts(0);
    if (flGameOver) gameOverOverlay();
    drawBanner();
    canvas.pushSprite(0, 0);
}
void flDie() {
    flGameOver = true;
    if (scoreDirty) saveScores();
    spawnBurst(FL_BX, flY, C565(255, 150, 60), 22);
    for (int k = 0; k < 12; k++) { drawFlappy(); delay(28); }   // short explosion animation
}
void loopFlappy() {
    if (handlePause(flGameOver, drawFlappy)) { flLast = millis(); return; }
    if (ev.space || ev.fnSpace || ev.arrowEdge == ARROW_UP || (ev.enter && !flGameOver)) flFlapQ = true;
    if (flGameOver) { flFlapQ = false; if (ev.enter || ev.space) { initFlappy(); drawFlappy(); } return; }
    unsigned long now = millis();
    if (now - flLast < 25) return;
    float dt = (now - flLast) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    flLast = now;
    flAnim = (int)((now / 120) & 1);
    if (flFlapQ) { flFlapQ = false; flStarted = true; flVy = -150.0f; }
    if (flStarted) {
        static const float SP[3] = {56.0f, 68.0f, 82.0f};
        float sp = SP[gameDiff] + flScore * 1.2f;
        if (sp > 120.0f) sp = 120.0f;
        flVy += 480.0f * dt;
        flY += flVy * dt;
        flScroll += sp * dt;
        for (int i = 0; i < 3; i++) {
            flPx[i] -= sp * dt;
            if (flPx[i] < -26.0f) {
                float farX = flPx[0];
                for (int j = 1; j < 3; j++) if (flPx[j] > farX) farX = flPx[j];
                flPx[i] = farX + 100.0f;
                flNewGap(i);
            }
            if (!flPass[i] && flPx[i] + 24.0f < FL_BX - 7) {
                flPass[i] = true;
                flScore++;
                regRecord(flappyHighScore, flScore);
            }
            if (FL_BX + 7 > flPx[i] && FL_BX - 7 < flPx[i] + 24.0f) {
                if (flY - 6 < flGap[i] || flY + 7 > flGap[i] + flGapH()) { flDie(); break; }
            }
        }
        if (flY + 9 > FL_GROUND) flDie();
        if (flY < -6) { flY = -6; if (flVy < 0) flVy = 0; }
    } else {
        flY = 60 + sinf(now / 180.0f) * 4;
    }
    drawFlappy();
}

// ================= 8. ROCKET RUN (platformer) =================
struct RSeg { float x, w; };
struct RPlat { float x, y, w; };
struct REn { float x, dir, a, b; bool alive; };
struct RCoin { float x, y; bool on; };
std::vector<RSeg> ruSeg;
std::vector<RPlat> ruPl;
std::vector<REn> ruEn;
std::vector<RCoin> ruCo;
const int RU_GY = 104;
float ruX = 40, ruY = RU_GY, ruVx = 0, ruVy = 0, ruCam = 0, ruGenX = 0, ruMaxX = 40;
bool ruAir = false, ruGameOver = false;
int ruScore = 0, ruCoins = 0, ruStomps = 0, ruAnim = 0;
unsigned long ruLast = 0, ruJumpAt = 0;   // ruJumpAt: when jump was pressed (0 = not pressed)

void ruGen() {
    float gap = (ruGenX <= 0) ? 0.0f : (float)random(24, 40) + (float)imin(10, ruScore / 80) + gameDiff * 4.0f;
    float w = (float)random(90, 190);
    float sx = ruGenX + gap;
    RSeg s; s.x = sx; s.w = w;
    ruSeg.push_back(s);
    if (sx > 200 && w > 110 && random(100) < 55 + gameDiff * 10) {
        REn e; e.x = sx + w * 0.6f; e.dir = -1.0f; e.a = sx + 6; e.b = sx + w - 6; e.alive = true;
        ruEn.push_back(e);
    }
    if (random(100) < 50) {
        RPlat p; p.w = (float)random(36, 72);
        p.x = sx + (float)random(8, (int)(w - p.w));
        p.y = (float)(RU_GY - random(34, 46));
        ruPl.push_back(p);
        for (int k = 0; k < 3; k++) {
            RCoin c; c.x = p.x + 8 + k * ((p.w - 16) / 2); c.y = p.y - 12; c.on = true;
            ruCo.push_back(c);
        }
    }
    if (gap > 0) {
        for (int k = 0; k < 3; k++) {
            RCoin c; c.x = ruGenX + gap * (k + 1) / 4; c.y = (float)(RU_GY - 30 - (k == 1 ? 10 : 0)); c.on = true;
            ruCo.push_back(c);
        }
    }
    ruGenX = sx + w;
}
void initRun() {
    ruSeg.clear(); ruPl.clear(); ruEn.clear(); ruCo.clear();
    RSeg s; s.x = -60; s.w = 300;
    ruSeg.push_back(s);
    ruGenX = 240;
    while (ruGenX < 700) ruGen();
    ruX = 40; ruY = RU_GY; ruVx = 0; ruVy = 0; ruCam = 0; ruMaxX = 40;
    ruAir = false; ruGameOver = false; ruScore = 0; ruCoins = 0; ruStomps = 0;
    ruLast = millis(); ruJumpAt = 0;
    gameComment = ""; gameCommentDone = false; roundRecord = false;
}
void ruDie() {
    ruGameOver = true;
    if (scoreDirty) saveScores();
}
void drawRun() {
    uint16_t gold = C565(255, 206, 50);
    vGrad(0, RU_GY, C565(96, 172, 250), C565(206, 234, 255));
    aaCirc(206, 24, 14, C565(255, 240, 170));
    aaCirc(206, 24, 10, C565(255, 226, 110));
    for (int i = 0; i < 4; i++) {
        float hx = fmodf(i * 100.0f - ruCam * 0.35f, 400.0f);
        if (hx < 0) hx += 400.0f;
        aaCirc((int)hx - 80, RU_GY + 14, 44, C565(130, 206, 152));
    }
    softClouds(ruCam, 0.15f, 3, 14);
    canvas.fillRect(0, RU_GY, 240, 135 - RU_GY, C565(58, 28, 44));
    for (size_t i = 0; i < ruSeg.size(); i++) {
        int sx = (int)(ruSeg[i].x - ruCam), sw = (int)ruSeg[i].w;
        if (sx > 240 || sx + sw < 0) continue;
        aaRR(sx, RU_GY, sw, 40, 4, C565(152, 98, 60));
        aaRR(sx, RU_GY, sw, 8, 4, C565(98, 202, 84));
        canvas.drawFastHLine(sx + 3, RU_GY + 2, sw - 6, C565(152, 232, 122));
    }
    for (size_t i = 0; i < ruPl.size(); i++) {
        int px = (int)(ruPl[i].x - ruCam), pw = (int)ruPl[i].w, py = (int)ruPl[i].y;
        if (px > 240 || px + pw < 0) continue;
        aaRR(px, py, pw, 9, 3, C565(198, 112, 64));
        canvas.drawFastHLine(px + 3, py + 2, pw - 6, C565(240, 164, 104));
    }
    uint32_t now = millis();
    for (size_t i = 0; i < ruCo.size(); i++) {
        if (!ruCo[i].on) continue;
        int cx = (int)(ruCo[i].x - ruCam);
        if (cx < -8 || cx > 248) continue;
        int rw = 1 + (int)fabsf(cosf(now / 150.0f + ruCo[i].x * 0.1f) * 4.0f);
        aaRR(cx - rw, (int)ruCo[i].y - 5, rw * 2, 10, rw, gold);
    }
    for (size_t i = 0; i < ruEn.size(); i++) {
        if (!ruEn[i].alive) continue;
        int ex = (int)(ruEn[i].x - ruCam);
        if (ex < -10 || ex > 250) continue;
        aaRR(ex - 7, RU_GY - 11, 14, 11, 5, C565(142, 82, 52));
        aaCirc(ex - 3, RU_GY - 6, 2, 0xFFFF);
        aaCirc(ex + 3, RU_GY - 6, 2, 0xFFFF);
        aaCirc(ex - 3, RU_GY - 6, 1, 0x0000);
        aaCirc(ex + 3, RU_GY - 6, 1, 0x0000);
        aaRR(ex - 6, RU_GY - 2, 4, 3, 1, C565(70, 40, 30));
        aaRR(ex + 2, RU_GY - 2, 4, 3, 1, C565(70, 40, 30));
    }
    bool moving = fabsf(ruVx) > 8.0f && !ruAir;
    drawClawd((int)(ruX - ruCam), (int)ruY - 8, 16, ruGameOver ? 3 : (ruAir ? 2 : 0), moving ? ruAnim : 0, C565(217, 119, 87));
    char b[16];
    snprintf(b, sizeof(b), "%d", ruScore);
    bigNum(b, 120, 4, 0xFFFF);
    aaCirc(10, 10, 4, gold);
    snprintf(b, sizeof(b), "%d", ruCoins);
    shadowText(b, 18, 5, 0xFFFF);
    snprintf(b, sizeof(b), "HI %d", runHighScore);
    shadowText(b, 200, 3, 0xFFFF);
    drawPrts((int)ruCam);
    if (ruGameOver) gameOverOverlay();
    drawBanner();
    canvas.pushSprite(0, 0);
}
void loopRun() {
    if (handlePause(ruGameOver, drawRun)) { ruLast = millis(); return; }
    if (ruGameOver) { if (ev.enter || ev.space) { initRun(); drawRun(); } return; }
    if (ev.space || ev.fnSpace || ev.arrowEdge == ARROW_UP) ruJumpAt = millis();
    unsigned long now = millis();
    if (now - ruLast < 25) return;
    float dt = (now - ruLast) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    ruLast = now;
    ruAnim = (int)((now / 110) & 1);
    float ax = 0;
    if (ev.arrowHeld == ARROW_RIGHT) ax = 520.0f;
    else if (ev.arrowHeld == ARROW_LEFT) ax = -520.0f;
    ruVx += ax * dt;
    if (ax == 0) ruVx *= (1.0f - 6.0f * dt);
    if (ruVx > 95.0f) ruVx = 95.0f;
    if (ruVx < -55.0f) ruVx = -55.0f;
    if (ruJumpAt && now - ruJumpAt < 180 && !ruAir) { ruVy = -215.0f; ruAir = true; ruJumpAt = 0; }
    else if (ruJumpAt && now - ruJumpAt >= 180) ruJumpAt = 0;
    float prevY = ruY;
    ruVy += 640.0f * dt;
    ruY += ruVy * dt;
    ruX += ruVx * dt;
    float push = 12.0f + 6.0f * gameDiff + ruScore / 90.0f;
    ruCam += push * dt;
    if (ruX - 90 > ruCam) ruCam = ruX - 90;
    if (ruX < ruCam + 6) { ruX = ruCam + 6; if (ruVx < 0) ruVx = 0; }
    if (ruX > ruMaxX) ruMaxX = ruX;
    bool landed = false;
    if (ruVy >= 0) {
        for (size_t i = 0; i < ruSeg.size() && !landed; i++)
            if (ruX > ruSeg[i].x - 2 && ruX < ruSeg[i].x + ruSeg[i].w + 2 && prevY <= RU_GY + 0.5f && ruY >= RU_GY) { ruY = RU_GY; landed = true; }
        for (size_t i = 0; i < ruPl.size() && !landed; i++)
            if (ruX > ruPl[i].x - 3 && ruX < ruPl[i].x + ruPl[i].w + 3 && prevY <= ruPl[i].y + 0.5f && ruY >= ruPl[i].y) { ruY = ruPl[i].y; landed = true; }
    }
    if (landed) ruVy = 0;
    ruAir = !landed;
    if (ruY > 165) { ruDie(); drawRun(); return; }
    for (size_t i = 0; i < ruEn.size(); i++) {
        if (!ruEn[i].alive) continue;
        ruEn[i].x += ruEn[i].dir * 22.0f * dt;
        if (ruEn[i].x < ruEn[i].a) { ruEn[i].x = ruEn[i].a; ruEn[i].dir = 1.0f; }
        if (ruEn[i].x > ruEn[i].b) { ruEn[i].x = ruEn[i].b; ruEn[i].dir = -1.0f; }
        if (fabsf(ruX - ruEn[i].x) < 11.0f && ruY > RU_GY - 10 && ruY < RU_GY + 8) {
            if (ruVy > 0 && prevY <= RU_GY - 6) { ruEn[i].alive = false; ruVy = -150.0f; ruAir = true; ruStomps++; spawnBurst(ruEn[i].x, RU_GY - 5, C565(180, 110, 70), 12); }
            else { ruDie(); drawRun(); return; }
        }
    }
    for (size_t i = 0; i < ruCo.size(); i++) {
        if (ruCo[i].on && fabsf(ruX - ruCo[i].x) < 9.0f && fabsf((ruY - 7) - ruCo[i].y) < 10.0f) { ruCo[i].on = false; ruCoins++; spawnBurst(ruCo[i].x, ruCo[i].y, C565(255, 206, 50), 8); }
    }
    ruScore = (int)(ruMaxX / 10) + ruCoins * 5 + ruStomps * 10;
    regRecord(runHighScore, ruScore);
    while (ruGenX < ruCam + 420) ruGen();
    for (size_t i = 0; i < ruSeg.size();) { if (ruSeg[i].x + ruSeg[i].w < ruCam - 40) ruSeg.erase(ruSeg.begin() + i); else i++; }
    for (size_t i = 0; i < ruPl.size();) { if (ruPl[i].x + ruPl[i].w < ruCam - 40) ruPl.erase(ruPl.begin() + i); else i++; }
    for (size_t i = 0; i < ruEn.size();) { if (ruEn[i].x < ruCam - 40 || !ruEn[i].alive) ruEn.erase(ruEn.begin() + i); else i++; }
    for (size_t i = 0; i < ruCo.size();) { if (ruCo[i].x < ruCam - 30 || !ruCo[i].on) ruCo.erase(ruCo.begin() + i); else i++; }
    drawRun();
}

// ================= 9. BREAKOUT =================
uint8_t bkBr[5][10];
float bkPx = 120, bkBx = 120, bkBy = 110, bkVx = 0, bkVy = 0;
int bkLives = 3, bkScore = 0, bkLevel = 1;
bool bkGameOver = false, bkServe = true, bkLaunchQ = false;
unsigned long bkLast = 0;
const int BK_PY = 122;

int bkPW() {
    static const int W[3] = {46, 38, 30};
    return W[gameDiff];
}
float bkSpd() {
    static const float B[3] = {110.0f, 130.0f, 150.0f};
    return B[gameDiff] + (bkLevel - 1) * 12.0f;
}
void bkResetBall() {
    bkServe = true; bkLaunchQ = false;
    bkBx = bkPx; bkBy = BK_PY - 5; bkVx = 0; bkVy = 0;
}
void bkFill() {
    for (int r = 0; r < 5; r++) for (int c = 0; c < 10; c++) bkBr[r][c] = 1;
}
void initBreakout() {
    bkLives = 3; bkScore = 0; bkLevel = 1; bkGameOver = false; bkPx = 120;
    bkFill(); bkResetBall();
    bkLast = millis();
    gameComment = ""; gameCommentDone = false; roundRecord = false;
}
void drawBreakout() {
    vGrad(0, 135, C565(12, 18, 54), C565(2, 2, 14));
    canvas.drawFastHLine(0, 12, 240, C565(70, 80, 140));
    uint16_t rc[5] = {C565(240, 72, 84), C565(255, 152, 52), C565(250, 216, 62), C565(92, 216, 112), C565(72, 172, 255)};
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 10; c++) {
            if (!bkBr[r][c]) continue;
            int x = 5 + c * 23, y = 17 + r * 9;
            aaRR(x, y, 21, 7, 2, rc[r]);
            canvas.drawFastHLine(x + 2, y + 1, 17, mixC(rc[r], 0xFFFF, 110));
        }
    }
    int pw = bkPW();
    aaRR((int)bkPx - pw / 2, BK_PY, pw, 5, 2, C565(255, 170, 60));
    canvas.drawFastHLine((int)bkPx - pw / 2 + 3, BK_PY + 1, pw - 6, C565(255, 220, 150));
    aaCirc((int)bkBx, (int)bkBy, 3, 0xFFFF);
    char b[32];
    snprintf(b, sizeof(b), "SCORE %d  LV %d", bkScore, bkLevel);
    shadowText(b, 4, 1, 0xFFFF);
    for (int i = 0; i < bkLives; i++) aaCirc(232 - i * 10, 6, 3, C565(240, 72, 84));
    if (bkServe && !bkGameOver) centerText("SPACE = LAUNCH", 100, 0xFFFF);
    drawPrts(0);
    if (bkGameOver) gameOverOverlay();
    drawBanner();
    canvas.pushSprite(0, 0);
}
void loopBreakout() {
    if (handlePause(bkGameOver, drawBreakout)) { bkLast = millis(); return; }
    if (bkGameOver) { if (ev.enter || ev.space) { initBreakout(); drawBreakout(); } return; }
    if (bkServe && (ev.space || ev.fnSpace || ev.enter)) bkLaunchQ = true;
    unsigned long now = millis();
    if (now - bkLast < 25) return;
    float dt = (now - bkLast) / 1000.0f;
    if (dt > 0.05f) dt = 0.05f;
    bkLast = now;
    int pw = bkPW();
    if (ev.arrowHeld == ARROW_RIGHT) bkPx += 150.0f * dt;
    if (ev.arrowHeld == ARROW_LEFT) bkPx -= 150.0f * dt;
    if (bkPx < pw / 2 + 2) bkPx = (float)(pw / 2 + 2);
    if (bkPx > 238 - pw / 2) bkPx = (float)(238 - pw / 2);
    if (bkServe) {
        bkBx = bkPx; bkBy = BK_PY - 5;
        if (bkLaunchQ) {
            bkLaunchQ = false;
            float sp = bkSpd();
            bkVx = (random(2) ? 1.0f : -1.0f) * sp * 0.4f;
            bkVy = -sqrtf(sp * sp - bkVx * bkVx);
            bkServe = false;
        }
    } else {
        bkBx += bkVx * dt;
        bkBy += bkVy * dt;
        if (bkBx < 3) { bkBx = 3; bkVx = fabsf(bkVx); }
        if (bkBx > 237) { bkBx = 237; bkVx = -fabsf(bkVx); }
        if (bkBy < 15) { bkBy = 15; bkVy = fabsf(bkVy); }
        if (bkVy > 0 && bkBy + 3 >= BK_PY && bkBy + 3 <= BK_PY + 11 && fabsf(bkBx - bkPx) <= pw / 2 + 3) {
            float sp = bkSpd();
            float off = (bkBx - bkPx) / (pw / 2.0f + 3.0f);
            bkVx = sp * off * 0.85f;
            float rest = sp * sp - bkVx * bkVx;
            bkVy = -sqrtf(rest < 400.0f ? 400.0f : rest);
            bkBy = BK_PY - 3;
        }
        bool hit = false;
        for (int r = 0; r < 5 && !hit; r++) {
            for (int c = 0; c < 10 && !hit; c++) {
                if (!bkBr[r][c]) continue;
                float x = 5.0f + c * 23.0f, y = 17.0f + r * 9.0f;
                if (bkBx + 3 > x && bkBx - 3 < x + 21 && bkBy + 3 > y && bkBy - 3 < y + 7) {
                    bkBr[r][c] = 0;
                    bkScore += 10 + (4 - r) * 2;
                    {
                        uint16_t pc[5] = {C565(240, 72, 84), C565(255, 152, 52), C565(250, 216, 62), C565(92, 216, 112), C565(72, 172, 255)};
                        spawnBurst(5 + c * 23 + 10, 17 + r * 9 + 3, pc[r], 7);
                    }
                    regRecord(brickHighScore, bkScore);
                    float ox = fminf(bkBx + 3 - x, x + 21 - (bkBx - 3));
                    float oy = fminf(bkBy + 3 - y, y + 7 - (bkBy - 3));
                    if (ox < oy) bkVx = -bkVx; else bkVy = -bkVy;
                    hit = true;
                }
            }
        }
        if (bkBy > 138) {
            bkLives--;
            if (bkLives <= 0) { bkGameOver = true; if (scoreDirty) saveScores(); }
            else bkResetBall();
        }
        int left = 0;
        for (int r = 0; r < 5; r++) for (int c = 0; c < 10; c++) left += bkBr[r][c];
        if (left == 0) { bkLevel++; bkFill(); bkResetBall(); }
    }
    drawBreakout();
}

// ================= 10. 2048 =================
int tfB[4][4];
int tfScore = 0;
bool tfGameOver = false;
unsigned long tfLast = 0;

void tfSpawn() {
    int cells[16], n = 0;
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) if (tfB[r][c] == 0) cells[n++] = r * 4 + c;
    if (n == 0) return;
    int k = cells[random(n)];
    tfB[k / 4][k % 4] = (random(10) == 0) ? 4 : 2;
}
bool tfSlide(int dir) {  // 0 left, 1 right, 2 up, 3 down
    bool moved = false;
    for (int k = 0; k < 4; k++) {
        int line[4], out[4] = {0, 0, 0, 0};
        for (int i = 0; i < 4; i++) {
            int r = (dir == 2) ? i : (dir == 3 ? 3 - i : k);
            int c = (dir == 0) ? i : (dir == 1 ? 3 - i : k);
            line[i] = tfB[r][c];
        }
        int n = 0;
        bool merged = false;
        for (int i = 0; i < 4; i++) {
            if (!line[i]) continue;
            if (n > 0 && out[n - 1] == line[i] && !merged) { out[n - 1] *= 2; tfScore += out[n - 1]; merged = true; }
            else { out[n++] = line[i]; merged = false; }
        }
        for (int i = 0; i < 4; i++) {
            int r = (dir == 2) ? i : (dir == 3 ? 3 - i : k);
            int c = (dir == 0) ? i : (dir == 1 ? 3 - i : k);
            if (tfB[r][c] != out[i]) moved = true;
            tfB[r][c] = out[i];
        }
    }
    return moved;
}
bool tfCanMove() {
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        if (tfB[r][c] == 0) return true;
        if (c < 3 && tfB[r][c] == tfB[r][c + 1]) return true;
        if (r < 3 && tfB[r][c] == tfB[r + 1][c]) return true;
    }
    return false;
}
void initG2048() {
    memset(tfB, 0, sizeof(tfB));
    tfScore = 0; tfGameOver = false;
    tfSpawn(); tfSpawn();
    gameComment = ""; gameCommentDone = false; roundRecord = false;
    tfLast = 0;
}
static uint16_t tfColor(int v) {
    switch (v) {
        case 0: return C565(40, 46, 74);
        case 2: return C565(238, 228, 218);
        case 4: return C565(237, 224, 200);
        case 8: return C565(242, 177, 121);
        case 16: return C565(245, 149, 99);
        case 32: return C565(246, 124, 95);
        case 64: return C565(246, 94, 59);
        case 128: return C565(237, 207, 114);
        case 256: return C565(237, 204, 97);
        case 512: return C565(237, 200, 80);
        case 1024: return C565(237, 197, 63);
        default: return C565(237, 194, 46);
    }
}
void drawG2048() {
    vGrad(0, 135, C565(14, 18, 44), C565(4, 4, 16));
    canvas.setFont(&fonts::DejaVu18);
    canvas.setTextColor(C565(255, 200, 60));
    canvas.drawString("2048", 10, 14);
    setUiFont();
    char b[24];
    canvas.setTextColor(C565(150, 160, 190));
    canvas.drawString("SCORE", 10, 46);
    snprintf(b, sizeof(b), "%d", tfScore);
    canvas.setTextColor(0xFFFF);
    canvas.drawString(b, 10, 58);
    canvas.setTextColor(C565(150, 160, 190));
    canvas.drawString("BEST", 10, 78);
    snprintf(b, sizeof(b), "%d", g2048HighScore);
    canvas.setTextColor(0xFFFF);
    canvas.drawString(b, 10, 90);
    canvas.setTextColor(C565(110, 116, 140));
    canvas.drawString("arrows ; , . /", 10, 118);
    aaRR(122, 15, 112, 112, 6, C565(26, 30, 56));
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int v = tfB[r][c];
            int x = 127 + c * 27, y = 20 + r * 27;
            aaRR(x, y, 24, 24, 5, tfColor(v));
            if (v) {
                snprintf(b, sizeof(b), "%d", v);
                if (v >= 1024) canvas.setFont(&fonts::DejaVu9); else canvas.setFont(&fonts::DejaVu12);
                canvas.setTextDatum(textdatum_t::middle_center);
                canvas.setTextColor(v <= 4 ? C565(119, 110, 101) : 0xFFFF);
                canvas.drawString(b, x + 12, y + 12);
                canvas.setTextDatum(textdatum_t::top_left);
            }
        }
    }
    setUiFont();
    if (tfGameOver) gameOverOverlay();
    drawBanner();
    canvas.pushSprite(0, 0);
}
void loopG2048() {
    if (handlePause(tfGameOver, drawG2048)) return;
    if (tfGameOver) { if (ev.enter || ev.space) { initG2048(); drawG2048(); } return; }
    int dir = -1;
    if (ev.arrowEdge == ARROW_LEFT) dir = 0;
    if (ev.arrowEdge == ARROW_RIGHT) dir = 1;
    if (ev.arrowEdge == ARROW_UP) dir = 2;
    if (ev.arrowEdge == ARROW_DOWN) dir = 3;
    if (dir >= 0 && tfSlide(dir)) {
        tfSpawn();
        regRecord(g2048HighScore, tfScore);
        if (!tfCanMove()) { tfGameOver = true; if (scoreDirty) saveScores(); }
        drawG2048();
        tfLast = millis();
    }
    if (millis() - tfLast >= 100) { tfLast = millis(); drawG2048(); }
}

// ================= 11. ROCKET PET (virtual pet) =================
int petHunger = 70, petJoy = 70, petEnergy = 80, petClean = 80, petHealth = 100;
int petLevel = 1, petAcc = 0, petOwn = 0, petCoins = 10;
bool petSleeping = false, petDirty = false, petShop = false;
int petSel = 0, petShopSel = 0, petAnim = 0;
unsigned long petAnimUntil = 0, petSpeechUntil = 0, petLastDraw = 0, petLastSave = 0, petSecAt = 0, petIdleAt = 0, petSec = 0;
String petSpeech = "";
const char* PET_PATH = "/pet.json";

void petClamp() {
    petHunger = constrain(petHunger, 0, 100);
    petJoy = constrain(petJoy, 0, 100);
    petEnergy = constrain(petEnergy, 0, 100);
    petClean = constrain(petClean, 0, 100);
    petHealth = constrain(petHealth, 5, 100);
    petLevel = constrain(petLevel, 1, 9);
    if (petCoins < 0) petCoins = 0;
}
void loadPet() {
    if (!sdReady || !SD.exists(PET_PATH)) return;
    File f = SD.open(PET_PATH, "r");
    if (!f) return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) return;
    petHunger = doc["hunger"] | petHunger;
    petJoy = doc["joy"] | petJoy;
    petEnergy = doc["energy"] | petEnergy;
    petClean = doc["clean"] | petClean;
    petHealth = doc["health"] | petHealth;
    petLevel = doc["level"] | petLevel;
    petAcc = doc["acc"] | petAcc;
    petOwn = doc["own"] | petOwn;
    petCoins = doc["coins"] | petCoins;
    petSleeping = doc["sleep"] | false;
    petClamp();
}
void savePet() {
    petDirty = false;
    petLastSave = millis();
    if (!initSD()) return;
    File f = SD.open(PET_PATH, "w");
    if (!f) return;
    JsonDocument doc;
    doc["hunger"] = petHunger;
    doc["joy"] = petJoy;
    doc["energy"] = petEnergy;
    doc["clean"] = petClean;
    doc["health"] = petHealth;
    doc["level"] = petLevel;
    doc["acc"] = petAcc;
    doc["own"] = petOwn;
    doc["coins"] = petCoins;
    doc["sleep"] = petSleeping;
    serializeJson(doc, f);
    f.close();
}
// coins for a finished round (called from checkGameComment)
void petAddCoins(int sc) {
    int add = 2 + sc / 15;
    if (add > 25) add = 25;
    petCoins += add;
    petDirty = true;
}
void petSay(const char* s, unsigned long ms) {
    petSpeech = s;
    petSpeechUntil = millis() + ms;
}
void petIdle() {
    if (petSleeping) return;
    if (petHealth < 40) petSay("I feel awful. I need a pill", 4500);
    else if (petHunger < 25) petSay("I'm hungry!", 4500);
    else if (petClean < 25) petSay("It stinks in here. Wash me!", 4500);
    else if (petEnergy < 20) petSay("I'm sleepy. My eyes are closing", 4500);
    else if (petJoy < 25) petSay("I'm bored. Play with me", 4500);
    else {
        static const char* IDLE[6] = {"How's your code going?", "I'm ROCKET. Now with a body", "Play games, I need coins",
                                      "Don't slack off, boss", "Am I handsome? Don't answer", "Press Enter, I don't bite"};
        petSay(IDLE[random(6)], 4500);
    }
}
void petTickSec() {
    unsigned long s = petSec;
    if (petSleeping) {
        if (s % 3 == 0) petEnergy++;
        if (s % 90 == 0) petHunger--;
        if (petEnergy >= 100) {
            petEnergy = 100;
            petSleeping = false;
            applyBrightness();
            petSay("Well rested. What now?", 3500);
        }
    } else {
        if (s % 36 == 0) petHunger--;
        if (s % 48 == 0) petJoy--;
        if (s % 60 == 0) petClean--;
        if (s % 45 == 0) petEnergy--;
        if (s % 120 == 0 && petJoy > 60 && petHunger > 40) petCoins++;
    }
    if (s % 20 == 0) {
        if (petHunger < 15 || petClean < 15) petHealth--;
        else if (petHunger > 30) petHealth++;
    }
    petClamp();
    if (s % 30 == 0) petDirty = true;
}
int petLvPrice() { return 15 + petLevel * 12; }
void petAct(int i) {
    unsigned long now = millis();
    if (petSleeping && i != 2) { petSay("Zzz... don't wake me", 2500); return; }
    switch (i) {
        case 0:
            if (petHunger >= 95) petSay("Can't eat more. I'm not a bin", 3000);
            else if (petCoins < 3) petSay("No coins. Go play games", 3000);
            else { petCoins -= 3; petHunger += 30; petJoy += 4; petAnim = 1; petAnimUntil = now + 1200; petSay("Yum. Tasty", 2500); }
            break;
        case 1:
            if (petEnergy < 20) petSay("No energy. Let me sleep", 3000);
            else if (petHunger < 15) petSay("Feed me first", 3000);
            else { petJoy += 22; petEnergy -= 12; petHunger -= 6; petClean -= 4; petCoins += 2; petAnim = 2; petAnimUntil = now + 1600; petSay("Yay! Again! +2 coins", 2500); }
            break;
        case 2:
            petSleeping = !petSleeping;
            if (petSleeping) { M5Cardputer.Display.setBrightness(24); petSay("Zzz...", 2000); }
            else { applyBrightness(); petSay("Alright, I'm awake", 2500); }
            break;
        case 3:
            petClean = 100; petJoy += 2; petAnim = 3; petAnimUntil = now + 1500; petSay("All clean. Looking good", 2500);
            break;
        case 4:
            if (petHealth >= 90) petSay("I'm healthy, stop poking me", 3000);
            else if (petCoins < 8) petSay("A pill costs 8 coins", 3000);
            else { petCoins -= 8; petHealth += 45; petAnim = 4; petAnimUntil = now + 1400; petSay("Feeling better. Thanks", 2500); }
            break;
        case 5:
            petShop = true; petShopSel = 0;
            break;
    }
    petClamp();
    petDirty = true;
}
void petBuy(int i) {
    unsigned long now = millis();
    char b[48];
    if (i == 0) {
        if (petLevel >= 9) petSay("Max level. I'm a legend", 3000);
        else if (petCoins < petLvPrice()) petSay("Not enough coins", 3000);
        else {
            petCoins -= petLvPrice(); petLevel++; petAnim = 5; petAnimUntil = now + 2000;
            snprintf(b, sizeof(b), "LEVEL %d! I'm growing!", petLevel);
            petSay(b, 3500);
            petShop = false;
        }
    } else if (i >= 1 && i <= 3) {
        static const int PR[3] = {20, 30, 40};
        int bit = 1 << (i - 1);
        if (petOwn & bit) petAcc ^= bit;
        else if (petCoins < PR[i - 1]) petSay("Not enough coins", 3000);
        else { petCoins -= PR[i - 1]; petOwn |= bit; petAcc |= bit; petSay("Now I look great", 3000); petShop = false; }
    } else {
        petShop = false;
    }
    petClamp();
    petDirty = true;
}
void initPet() {
    petShop = false;
    petSecAt = petIdleAt = petLastSave = millis();
    petLastDraw = 0;
    if (petSleeping) M5Cardputer.Display.setBrightness(24);
    else petSay("Finally you came!", 4000);
}

static void petAccessories(int cx, int cy, int W, int acc) {
    int bh = W * 62 / 100;
    int y0 = cy - bh / 2;
    int ew = imax(2, W * 9 / 100), eh = imax(3, W * 20 / 100);
    int ey = cy - bh / 6 - eh / 2;
    if (acc & 1) {
        uint16_t gold = C565(255, 206, 50);
        int by = y0 - W * 8 / 100;
        aaRR(cx - W * 22 / 100, by, W * 44 / 100, W * 8 / 100 + 2, 2, gold);
        for (int k = -1; k <= 1; k++) {
            int tx = cx + k * (W * 15 / 100);
            canvas.fillTriangle(tx - W * 6 / 100, by + 1, tx + W * 6 / 100, by + 1, tx, by - W * 12 / 100, gold);
        }
        aaCirc(cx, by + W * 4 / 100, imax(1, W / 30), C565(220, 60, 70));
    }
    if (acc & 2) {
        uint16_t fr = C565(20, 20, 30), lens = C565(34, 44, 80);
        for (int s = -1; s <= 1; s += 2) {
            int ex = cx + s * (W * 22 / 100);
            aaRR(ex - ew * 2, ey - 2, ew * 4, eh + 5, 4, fr);
            aaRR(ex - ew * 2 + 2, ey, ew * 4 - 4, eh + 1, 3, lens);
            aaLine(ex - ew, ey + 2, ex, ey + 1, 1.0f, C565(150, 170, 220));
        }
        aaLine(cx - W * 22 / 100 + ew * 2, ey + eh / 2, cx + W * 22 / 100 - ew * 2, ey + eh / 2, 1.3f, fr);
    }
    if (acc & 4) {
        uint16_t red = C565(225, 55, 70);
        int by = y0 + bh - W * 6 / 100, s = imax(3, W * 10 / 100);
        canvas.fillTriangle(cx, by, cx - s * 2, by - s, cx - s * 2, by + s, red);
        canvas.fillTriangle(cx, by, cx + s * 2, by - s, cx + s * 2, by + s, red);
        aaCirc(cx, by, imax(2, s / 2), C565(160, 30, 45));
    }
}
static void petIcon(int idx, int cx, int cy, uint16_t bg) {
    switch (idx) {
        case 0:
            aaCirc(cx - 2, cy + 1, 5, C565(235, 60, 60));
            aaCirc(cx + 2, cy + 1, 5, C565(235, 60, 60));
            aaLine((float)cx, (float)(cy - 4), (float)(cx + 2), (float)(cy - 8), 1.3f, C565(110, 200, 90));
            break;
        case 1:
            aaCirc(cx, cy, 6, C565(250, 200, 60));
            aaLine((float)(cx - 5), (float)(cy - 1), (float)(cx + 5), (float)(cy + 2), 1.2f, C565(200, 60, 60));
            break;
        case 2:
            aaCirc(cx, cy, 6, C565(255, 235, 130));
            aaCirc(cx + 3, cy - 2, 5, bg);
            break;
        case 3:
            aaCirc(cx - 3, cy + 2, 4, C565(130, 215, 255));
            aaCirc(cx + 3, cy - 1, 3, C565(170, 230, 255));
            aaCirc(cx, cy - 5, 2, C565(210, 245, 255));
            break;
        case 4:
            aaRR(cx - 2, cy - 6, 4, 12, 1, 0xFFFF);
            aaRR(cx - 6, cy - 2, 12, 4, 1, C565(235, 60, 70));
            aaRR(cx - 2, cy - 6, 4, 12, 1, C565(235, 60, 70));
            aaRR(cx - 6, cy - 2, 12, 4, 1, 0xFFFF);
            aaRR(cx - 2, cy - 2, 4, 4, 1, C565(235, 60, 70));
            break;
        default:
            aaCirc(cx, cy, 6, C565(255, 206, 50));
            aaCirc(cx, cy, 3, C565(222, 160, 20));
            break;
    }
}

void drawPet() {
    unsigned long now = millis();
    bool sl = petSleeping;
    bool anim = petAnim != 0 && now < petAnimUntil;
    float t = now / 1000.0f;
    uint16_t gold = C565(255, 206, 50);
    vGrad(0, 92, sl ? C565(16, 18, 44) : C565(255, 229, 196), sl ? C565(10, 12, 32) : C565(246, 196, 156));
    canvas.fillRect(0, 92, 240, 43, sl ? C565(34, 26, 36) : C565(170, 122, 86));
    canvas.drawFastHLine(0, 92, 240, sl ? C565(56, 44, 64) : C565(128, 88, 60));
    aaRR(184, 28, 40, 36, 4, sl ? C565(34, 40, 86) : C565(150, 210, 250));
    aaCirc(204, 42, 6, sl ? C565(255, 240, 170) : C565(255, 222, 96));
    canvas.drawRoundRect(184, 28, 40, 36, 4, sl ? C565(60, 60, 110) : C565(140, 96, 66));
    setUiFont();

    // bars: hunger, joy, energy, cleanliness
    uint16_t bc[4] = {C565(255, 150, 50), C565(255, 210, 60), C565(90, 160, 255), C565(90, 220, 240)};
    int vals[4] = {petHunger, petJoy, petEnergy, petClean};
    for (int i = 0; i < 4; i++) {
        int x = 4 + i * 58;
        aaCirc(x + 3, 6, 3, bc[i]);
        aaRR(x + 9, 3, 44, 6, 3, C565(34, 28, 46));
        int fw = vals[i] * 44 / 100;
        if (fw > 0) aaRR(x + 9, 3, imax(fw, 4), 6, 3, vals[i] < 25 ? C565(240, 70, 70) : bc[i]);
    }
    char b[32];
    snprintf(b, sizeof(b), "LV%d", petLevel);
    shadowText(b, 4, 13, 0xFFFF);
    aaCirc(50, 19, 3, C565(235, 60, 80));
    aaRR(56, 16, 60, 6, 3, C565(34, 28, 46));
    aaRR(56, 16, imax(petHealth * 60 / 100, 4), 6, 3, C565(235, 60, 80));
    aaCirc(196, 19, 4, gold);
    snprintf(b, sizeof(b), "%d", petCoins);
    shadowText(b, 204, 13, 0xFFFF);

    // the pet
    int W = imin(70, 54 + petLevel * 2);
    int bh = W * 62 / 100;
    int cx = 120, cyBase = 62;
    int bob = sl ? (int)(sinf(t * 1.6f) * 1.5f) : (int)(sinf(t * 3.0f) * 2.0f);
    if (anim && petAnim == 2) bob = -(int)fabsf(sinf(t * 9.0f) * 14.0f);
    int cy = cyBase + bob;
    int footY = cyBase + bh / 2 + imax(3, W * 16 / 100);
    aaRR(cx - W * 4 / 10, footY - 1, W * 8 / 10, 5, 2, sl ? C565(22, 16, 26) : C565(140, 98, 70));
    uint16_t col = C565(217, 119, 87);
    if (petHealth < 40) col = mixC(col, C565(120, 190, 90), 110);
    if (sl) col = mixC(col, C565(10, 10, 40), 110);
    int eyes = 0;
    bool blink = ((now / 100) % 33) == 0;
    bool needy = petHunger < 25 || petClean < 25 || petEnergy < 20 || petJoy < 25 || petHealth < 40;
    if (sl) eyes = 1;
    else if (anim && petAnim != 4) eyes = 2;
    else if (needy) eyes = 3;
    else if (petJoy > 75) eyes = 2;
    else if (blink) eyes = 1;
    int leg = (anim && petAnim == 2) ? (int)((now / 150) & 1) : 0;
    drawClawd(cx, cy, W, eyes, leg, col);
    petAccessories(cx, cy, W, petAcc);

    // effects
    float rf = anim ? (petAnimUntil - now) / 1500.0f : 0.0f;
    if (anim && petAnim == 1) aaCirc(cx, cy + bh / 4, 1 + (int)(5 * (rf > 1 ? 1 : rf)), C565(235, 60, 60));
    if (anim && petAnim == 2) aaCirc(cx + W / 2 + 14, cy + bh / 2 - 6 - (int)fabsf(sinf(t * 9.0f) * 18.0f), 5, C565(250, 200, 60));
    if (anim && petAnim == 3) {
        for (int k = 0; k < 6; k++) {
            int bx = cx - W / 2 + k * W / 5 + 4, by = cy + bh / 2 - (int)((now / 25 + k * 17) % (unsigned long)bh);
            aaCirc(bx, by, 3 + (k & 1), C565(190, 236, 255));
        }
    }
    if (anim && petAnim == 4) {
        int yy = cy - bh / 2 - 8 - (int)((1.0f - (rf > 1 ? 1 : rf)) * 12);
        aaRR(cx - 2, yy - 6, 4, 12, 1, C565(235, 60, 70));
        aaRR(cx - 6, yy - 2, 12, 4, 1, C565(235, 60, 70));
    }
    if (anim && petAnim == 5) {
        for (int k = 0; k < 6; k++) {
            float a = t * 3.0f + k * 1.047f;
            aaCirc(cx + (int)(cosf(a) * (W / 2 + 10)), cy + (int)(sinf(a) * (bh / 2 + 8)), 2, gold);
        }
    }
    if (!sl && petClean < 40) {
        int px = cx + W / 2 + 16, py = footY - 6;
        uint16_t br = C565(120, 78, 50);
        aaCirc(px, py, 5, br); aaCirc(px, py - 5, 4, br); aaCirc(px, py - 9, 3, br);
        if (petClean < 25) aaLine((float)(px - 4), (float)(py - 14), (float)(px - 2), (float)(py - 22), 1.1f, C565(120, 170, 80));
    }
    if (eyes == 3 && !sl) aaCirc(cx - W * 22 / 100 - 1, cy - bh / 6 + W * 10 / 100 + (int)fmodf(t * 18.0f, 12.0f), 2, C565(110, 170, 255));
    if (sl) {
        canvas.setFont(&fonts::DejaVu12);
        canvas.setTextColor(C565(200, 210, 255));
        for (int k = 0; k < 3; k++) {
            float ph = fmodf(t * 0.8f + k * 0.33f, 1.0f);
            canvas.drawString("Z", cx + W / 2 - 4 + (int)(ph * 22), cy - bh / 2 - (int)(ph * 26));
        }
        setUiFont();
    }

    // speech bubble
    if (petSpeech.length() > 0 && now < petSpeechUntil) {
        setChatFont();
        aaRR(25, 24, 190, 16, 6, 0xFFFF);
        canvas.fillTriangle(114, 38, 126, 38, 120, 46, 0xFFFF);
        canvas.setTextColor(C565(50, 40, 60));
        canvas.setTextDatum(textdatum_t::top_center);
        std::vector<String> ls = wrapLines(petSpeech, 180, 1);
        if (ls.size() > 0) canvas.drawString(ls[0], 120, 27);
        canvas.setTextDatum(textdatum_t::top_left);
        setUiFont();
    }

    // caption and action buttons
    static const char* NAMES[6] = {"Feed  -3 coins", "Play  +2 coins", "Sleep", "Wash", "Heal  -8 coins", "Shop"};
    setChatFont();
    canvas.setTextDatum(textdatum_t::top_center);
    canvas.setTextColor(sl ? C565(190, 200, 240) : 0xFFFF);
    canvas.drawString((sl && petSel == 2) ? "Wake up" : NAMES[petSel], 120, 97);
    canvas.setTextDatum(textdatum_t::top_left);
    setUiFont();
    for (int i = 0; i < 6; i++) {
        int x = 5 + i * 39, y = 110;
        uint16_t bg = (i == petSel) ? C565(64, 44, 74) : C565(44, 32, 56);
        if (i == petSel) aaRR(x - 1, y - 1, 36, 25, 6, C565(255, 140, 60));
        aaRR(x, y, 34, 23, 5, bg);
        petIcon(i, x + 17, y + 11, bg);
    }

    // shop
    if (petShop) {
        aaRR(24, 22, 192, 86, 8, C565(30, 22, 44));
        canvas.drawRoundRect(24, 22, 192, 86, 8, C565(255, 140, 60));
        setChatFont();
        static const char* SN[3] = {"Crown", "Glasses", "Bow tie"};
        static const int PR[3] = {20, 30, 40};
        for (int i = 0; i < 5; i++) {
            int y = 27 + i * 16;
            bool sel = (i == petShopSel);
            aaRR(30, y, 180, 14, 4, sel ? C565(255, 140, 60) : C565(48, 38, 66));
            canvas.setTextColor(sel ? 0x0000 : 0xFFFF);
            char nm[32], pr[16];
            pr[0] = 0;
            if (i == 0) {
                if (petLevel >= 9) snprintf(nm, sizeof(nm), "Max level");
                else { snprintf(nm, sizeof(nm), "Level %d -> %d", petLevel, petLevel + 1); snprintf(pr, sizeof(pr), "%d", petLvPrice()); }
            } else if (i <= 3) {
                int bit = 1 << (i - 1);
                snprintf(nm, sizeof(nm), "%s", SN[i - 1]);
                if (petOwn & bit) snprintf(pr, sizeof(pr), "%s", (petAcc & bit) ? "worn" : "owned");
                else snprintf(pr, sizeof(pr), "%d", PR[i - 1]);
            } else snprintf(nm, sizeof(nm), "Back");
            canvas.drawString(nm, 36, y + 2);
            canvas.setTextDatum(textdatum_t::top_right);
            canvas.drawString(pr, 204, y + 2);
            canvas.setTextDatum(textdatum_t::top_left);
        }
        setUiFont();
    }
    canvas.pushSprite(0, 0);
}

void loopPet() {
    unsigned long now = millis();
    if (now - petSecAt >= 1000) { petSecAt = now; petSec++; petTickSec(); }
    if (petShop) {
        if (ev.arrowEdge == ARROW_UP && petShopSel > 0) petShopSel--;
        if (ev.arrowEdge == ARROW_DOWN && petShopSel < 4) petShopSel++;
        if (ev.enter) petBuy(petShopSel);
        if (ev.del) petShop = false;
    } else {
        if (ev.arrowEdge == ARROW_LEFT && petSel > 0) petSel--;
        if (ev.arrowEdge == ARROW_RIGHT && petSel < 5) petSel++;
        if (ev.enter) petAct(petSel);
        for (char c : ev.chars) if (c >= '1' && c <= '6') { petSel = c - '1'; petAct(petSel); }
    }
    if (now >= petSpeechUntil && now - petIdleAt > 15000) { petIdleAt = now; petIdle(); }
    if (petDirty && now - petLastSave > 60000) savePet();
    if (now - petLastDraw >= 40) { petLastDraw = now; drawPet(); }
}

// ================= 12. CLOCK AND CALENDAR =================
#include <sys/time.h>
void drawClock() {
    struct tm ti;
    bool ok = getLocalTime(&ti, 0);
    vGrad(0, 135, C565(14, 18, 50), C565(3, 3, 14));
    if (!ok) {
        setChatFont();
        canvas.setTextColor(C565(255, 200, 90));
        canvas.setTextDatum(textdatum_t::top_center);
        canvas.drawString("Time not received. Wi-Fi needed.", 120, 50);
        canvas.drawString("R - retry sync", 120, 66);
        canvas.setTextDatum(textdatum_t::top_left);
        setUiFont();
        canvas.pushSprite(0, 0);
        return;
    }
    static const char* WD[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* MON[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    char b[48];
    canvas.setFont(&fonts::DejaVu40);
    canvas.setTextColor(0xFFFF);
    snprintf(b, sizeof(b), "%02d:%02d", ti.tm_hour, ti.tm_min);
    canvas.drawString(b, 10, 2);
    {   // smooth seconds bar under the time
        struct timeval tv;
        gettimeofday(&tv, NULL);
        float frac = (ti.tm_sec + tv.tv_usec / 1000000.0f) / 60.0f;
        aaRR(10, 44, 220, 3, 1, C565(34, 40, 70));
        aaRR(10, 44, imax(3, (int)(220 * frac)), 3, 1, C565(255, 150, 60));
    }
    canvas.setFont(&fonts::DejaVu18);
    canvas.setTextColor(C565(255, 150, 60));
    snprintf(b, sizeof(b), "%02d", ti.tm_sec);
    canvas.drawString(b, 140, 24);
    setChatFont();
    canvas.setTextColor(C565(150, 200, 255));
    snprintf(b, sizeof(b), "%s, %d %s", WD[ti.tm_wday], ti.tm_mday, MON[ti.tm_mon]);
    canvas.drawString(b, 10, 49);
    if (wxCode >= 0) {
        String w = String(wxTemp) + " C, " + wxText(wxCode);
        utf8Trim(w, 30);
        canvas.setTextColor(C565(255, 200, 120));
        canvas.drawString(w, 150, 5);
        canvas.setTextColor(C565(150, 200, 255));
    }

    calEnsure();
    long t = todayKey();
    long tn = dayNumber(t);
    int rows = (int)calEvents.size() < 4 ? (int)calEvents.size() : 4;
    if (rows == 0) {
        canvas.setTextColor(C565(120, 126, 150));
        canvas.drawString("No events. In chat: /event 25.12 text", 10, 74);
    }
    for (int i = 0; i < rows; i++) {
        int y = 66 + i * 16;
        long dl = dayNumber(calEvents[i].day) - tn;
        uint16_t chip = dl <= 0 ? C565(240, 80, 80) : (dl <= 2 ? C565(255, 160, 50) : C565(80, 150, 240));
        aaRR(6, y, 54, 13, 5, chip);
        String lab = (dl <= 0) ? String("today") : (dl == 1) ? String("tomorrow") : (String((int)dl) + " d.");
        canvas.setTextColor(0x0000);
        canvas.setTextDatum(textdatum_t::top_center);
        canvas.drawString(lab, 33, y + 1);
        canvas.setTextDatum(textdatum_t::top_left);
        String tx = calEvents[i].text;
        if (calEvents[i].mins >= 0) { snprintf(b, sizeof(b), "%02d:%02d ", calEvents[i].mins / 60, calEvents[i].mins % 60); tx = String(b) + tx; }
        utf8Trim(tx, 56);
        canvas.setTextColor(0xFFFF);
        canvas.drawString(tx, 66, y + 1);
    }
    setUiFont();
    canvas.pushSprite(0, 0);
}
void loopClock() {
    static unsigned long last = 0;
    unsigned long now = millis();
    if (WiFi.status() == WL_CONNECTED) weatherUpdate(false);
    for (char c : ev.chars) if (c == 'r' || c == 'R') { ntpStarted = false; ensureNtp(); weatherUpdate(true); }
    if (now - last >= 66) { last = now; drawClock(); }
}

// ================= 13. WI-FI MANAGER (v6.1) =================
void drawWifiMgr();
struct WNet { String s, p; };
std::vector<WNet> wnets;                 // saved networks
const char* WNET_PATH = "/wifi.json";
struct WScan { String ssid; int rssi; bool open; };
std::vector<WScan> wscan;                // scan result
int wState = 0;                          // 0 list, 1 password entry, 2 connecting, 3 result, 4 internet check
int wSel = 0;
String wPass = "", wTarget = "", wMsg = "";
bool wOk = false, wManual = false;
unsigned long wConnAt = 0, wDrawAt = 0;

int wnetFind(const String& ssid) {
    for (size_t i = 0; i < wnets.size(); i++) if (wnets[i].s == ssid) return (int)i;
    return -1;
}
void saveWifiNets() {
    if (!initSD()) return;
    File f = SD.open(WNET_PATH, "w");
    if (!f) return;
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (size_t i = 0; i < wnets.size(); i++) {
        JsonObject o = arr.add<JsonObject>();
        o["s"] = wnets[i].s;
        o["p"] = wnets[i].p;
    }
    serializeJson(doc, f);
    f.close();
}
void loadWifiNets() {
    wnets.clear();
    if (!initSD() || !SD.exists(WNET_PATH)) return;
    File f = SD.open(WNET_PATH, "r");
    if (!f) return;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) return;
    for (JsonObject o : doc.as<JsonArray>()) {
        WNet n;
        n.s = o["s"] | "";
        n.p = o["p"] | "";
        if (n.s.length() > 0) wnets.push_back(n);
    }
}
void wnetSave(const String& ssid, const String& pass) {
    int k = wnetFind(ssid);
    if (k >= 0) wnets[k].p = pass;
    else { WNet n; n.s = ssid; n.p = pass; wnets.push_back(n); }
    saveWifiNets();
}
static void wifiBegin(const String& ssid, const String& pass) {
    WiFi.disconnect();
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), pass.c_str());
    WiFi.setSleep(true);
    wifiStarted = true;
    wConnAt = millis();
}
// Auto-connect at power-on: network from config.json + saved ones; pick the strongest visible.
void wifiAutoConnect() {
    loadWifiNets();
    if (wifi_ssid.length() > 0 && wnetFind(wifi_ssid) < 0) { WNet n; n.s = wifi_ssid; n.p = wifi_pass; wnets.push_back(n); }
    WiFi.mode(WIFI_STA);
    if (wnets.size() > 1) {
        int n = WiFi.scanNetworks();
        int best = -1, bestR = -1000;
        for (int i = 0; i < n; i++) {
            int k = wnetFind(WiFi.SSID(i));
            if (k >= 0 && WiFi.RSSI(i) > bestR) { bestR = WiFi.RSSI(i); best = k; }
        }
        WiFi.scanDelete();
        if (best >= 0) { wifi_ssid = wnets[best].s; wifi_pass = wnets[best].p; }
    }
    if (wifi_ssid.length() > 0) wifiBegin(wifi_ssid, wifi_pass);
}
static void wifiDoScan() {
    wscan.clear();
    WiFi.mode(WIFI_STA);
    int n = WiFi.scanNetworks();
    for (int i = 0; i < n; i++) {
        String ss = WiFi.SSID(i);
        if (ss.length() == 0) continue;
        int idx = -1;
        for (size_t k = 0; k < wscan.size(); k++) if (wscan[k].ssid == ss) { idx = (int)k; break; }
        if (idx >= 0) { if (WiFi.RSSI(i) > wscan[idx].rssi) wscan[idx].rssi = WiFi.RSSI(i); continue; }
        WScan w;
        w.ssid = ss;
        w.rssi = WiFi.RSSI(i);
        w.open = (WiFi.encryptionType(i) == WIFI_AUTH_OPEN);
        wscan.push_back(w);
    }
    WiFi.scanDelete();
    std::sort(wscan.begin(), wscan.end(), [](const WScan& a, const WScan& b) { return a.rssi > b.rssi; });
    wSel = 0;
}
// 0 internet works, 1 network needs a browser login (captive portal), 2 no internet
static int wifiPortalCheck() {
    WiFiClient c;
    HTTPClient h;
    h.setConnectTimeout(4000);
    h.setTimeout(4000);
    h.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if (!h.begin(c, "http://connectivitycheck.gstatic.com/generate_204")) return 2;
    int code = h.GET();
    h.end();
    if (code == 204) return 0;
    if (code > 0) return 1;
    return 2;
}
static void wifiStartConnect(const String& ssid, const String& pass) {
    wTarget = ssid;
    wPass = pass;
    wifiBegin(ssid, pass);
    wState = 2;
}
void initWifiMgr() {
    wState = 4;
    wMsg = "Scanning networks...";
    drawWifiMgr();
    wifiDoScan();
    wState = 0;
    wPass = "";
}

static void wifiBars(int x, int y, int rssi, uint16_t col) {
    int lv = rssi > -55 ? 4 : (rssi > -65 ? 3 : (rssi > -75 ? 2 : 1));
    for (int i = 0; i < 4; i++) {
        int h = 3 + i * 2;
        aaRR(x + i * 4, y + 9 - h, 3, h, 1, i < lv ? col : C565(70, 76, 100));
    }
}
static void wifiLock(int x, int y, uint16_t col) {
    aaRR(x, y + 3, 7, 6, 1, col);
    canvas.drawRoundRect(x + 1, y, 5, 6, 2, col);
}
void drawWifiMgr() {
    vGrad(0, 135, C565(10, 12, 32), C565(2, 2, 10));
    for (int y = 0; y < 18; y++) canvas.drawFastHLine(0, y, 240, mixC(C565(24, 64, 176), C565(0, 150, 230), y * 256 / 18));
    canvas.setFont(&fonts::DejaVu12);
    canvas.setTextColor(0xFFFF);
    canvas.drawString("Wi-Fi", 8, 3);
    setChatFont();
    String cur = (WiFi.status() == WL_CONNECTED) ? (String("Now: ") + WiFi.SSID()) : String("Not connected");
    utf8Trim(cur, 40);
    canvas.setTextColor(0xFFFF);
    canvas.drawString(cur, 62, 4);
    if (wState == 0) {
        int cnt = (int)wscan.size();
        if (cnt == 0) {
            canvas.setTextColor(C565(255, 200, 90));
            canvas.drawString("No networks found. R - scan", 10, 50);
        }
        int top = constrain(wSel - 2, 0, imax(0, cnt - 5));
        for (int i = 0; i < 5 && top + i < cnt; i++) {
            int idx = top + i, y = 21 + i * 19;
            bool sel = (idx == wSel);
            bool saved = wnetFind(wscan[idx].ssid) >= 0;
            bool conn = (WiFi.status() == WL_CONNECTED) && (WiFi.SSID() == wscan[idx].ssid);
            uint16_t fg = sel ? 0x0000 : 0xFFFF;
            aaRR(5, y, 226, 17, 6, sel ? C565(40, 220, 110) : C565(26, 32, 58));
            if (conn) aaCirc(13, y + 8, 3, sel ? C565(0, 90, 40) : C565(80, 255, 120));
            else if (saved) aaCirc(13, y + 8, 3, sel ? C565(120, 90, 0) : C565(255, 206, 50));
            String nm = wscan[idx].ssid;
            utf8Trim(nm, 30);
            canvas.setTextColor(fg);
            canvas.drawString(nm, 22, y + 3);
            if (!wscan[idx].open) wifiLock(194, y + 4, fg);
            wifiBars(208, y + 3, wscan[idx].rssi, fg);
        }
        canvas.setTextColor(C565(120, 126, 150));
        canvas.drawString("Enter ok  F forget  R rescan  H hidden", 5, 123);
    } else if (wState == 1 || wState == 5) {
        canvas.setTextColor(C565(160, 170, 200));
        canvas.drawString(wState == 5 ? "Hidden network name:" : "Network password:", 10, 28);
        if (wState == 1) {
            String nm = wTarget;
            utf8Trim(nm, 36);
            canvas.setTextColor(C565(90, 220, 240));
            canvas.drawString(nm, 10, 42);
        }
        aaRR(8, 62, 224, 22, 6, C565(26, 32, 58));
        String shown = (wState == 5) ? wTarget : wPass;
        if (shown.length() > 30) shown = shown.substring(shown.length() - 30);
        canvas.setTextColor(0xFFFF);
        canvas.drawString(shown + "_", 16, 68);
        canvas.setTextColor(C565(120, 126, 150));
        canvas.drawString(wState == 5 ? "Enter next  Del erase" : "Enter connect  Del erase", 10, 98);
        canvas.drawString("Tab back", 10, 110);
    } else if (wState == 2 || wState == 4) {
        canvas.setTextColor(C565(255, 200, 90));
        String t = (wState == 2) ? (String("Connecting: ") + wTarget) : wMsg;
        utf8Trim(t, 44);
        canvas.drawString(t, 10, 40);
        int w = (int)((millis() - wConnAt) * 224 / 15000);
        if (wState == 4) w = (int)((millis() / 12) % 224);
        aaRR(8, 70, 224, 8, 4, C565(34, 28, 46));
        aaRR(8, 70, imax(6, imin(w, 224)), 8, 4, C565(255, 150, 60));
    } else {
        canvas.setTextColor(wOk ? C565(80, 255, 120) : C565(255, 90, 90));
        std::vector<String> ls = wrapLines(wMsg, 224, 6);
        for (size_t i = 0; i < ls.size() && i < 6; i++) canvas.drawString(ls[i], 10, 26 + (int)i * 12);
        canvas.setTextColor(C565(120, 126, 150));
        canvas.drawString("MAC: " + WiFi.macAddress(), 10, 104);
        canvas.drawString("Enter - back to list", 10, 116);
    }
    setUiFont();
    canvas.pushSprite(0, 0);
}
static void wifiFinish() {
    wnetSave(wTarget, wPass);
    wifi_ssid = wTarget;
    wifi_pass = wPass;
    ntpStarted = false;
    wState = 4;
    wMsg = "Checking internet...";
    drawWifiMgr();
    int r = wifiPortalCheck();
    wOk = true;
    if (r == 0) wMsg = "Connected. Internet works. Network saved.";
    else if (r == 1) wMsg = "Connected, but the network wants a browser login (registration page). Without it the board has no internet. Network saved. Give the admin the MAC below or share internet from your phone.";
    else wMsg = "Connected, but there is no internet. If this is a phone hotspot, check mobile data on the phone: some carriers limit tethering by plan.";
    wState = 3;
}
void loopWifiMgr() {
    unsigned long now = millis();
    if (wState == 0) {
        int cnt = (int)wscan.size();
        if (ev.arrowEdge == ARROW_UP && wSel > 0) wSel--;
        if (ev.arrowEdge == ARROW_DOWN && wSel < cnt - 1) wSel++;
        for (char c : ev.chars) {
            if (c == 'r' || c == 'R') {
                wState = 4; wMsg = "Scanning networks..."; drawWifiMgr();
                wifiDoScan(); wState = 0;
            }
            if (c == 'h' || c == 'H') { wManual = true; wTarget = ""; wPass = ""; wState = 5; }
            if ((c == 'f' || c == 'F') && cnt > 0) {
                int k = wnetFind(wscan[wSel].ssid);
                if (k >= 0) { wnets.erase(wnets.begin() + k); saveWifiNets(); }
            }
        }
        if (ev.enter && cnt > 0) {
            wManual = false;
            const WScan& w = wscan[wSel];
            int k = wnetFind(w.ssid);
            wPass = "";
            wTarget = w.ssid;
            if (k >= 0) wifiStartConnect(w.ssid, wnets[k].p);
            else if (w.open) wifiStartConnect(w.ssid, "");
            else wState = 1;
        }
    } else if (wState == 1) {
        for (char c : ev.chars) if (c >= 32 && c < 127 && wPass.length() < 63) wPass += c;
        if (ev.del && wPass.length() > 0) wPass.remove(wPass.length() - 1);
        if (ev.tab) wState = 0;
        if (ev.enter && (wPass.length() > 0 || wManual)) wifiStartConnect(wTarget, wPass);
    } else if (wState == 5) {
        for (char c : ev.chars) if (c >= 32 && c < 127 && wTarget.length() < 32) wTarget += c;
        if (ev.del && wTarget.length() > 0) wTarget.remove(wTarget.length() - 1);
        if (ev.tab) wState = 0;
        if (ev.enter && wTarget.length() > 0) { wPass = ""; wState = 1; }
    } else if (wState == 2) {
        wl_status_t st = WiFi.status();
        if (st == WL_CONNECTED) wifiFinish();
        else if (now - wConnAt > 15000 || (st == WL_CONNECT_FAILED && now - wConnAt > 2000)) {
            wOk = false;
            if (st == WL_NO_SSID_AVAIL) wMsg = "Network not found: too far, hidden, or 5 GHz only. For a hidden network press H in the list.";
            else if (st == WL_CONNECT_FAILED) wMsg = "Access point refused: wrong password or WPA3/Enterprise security. A phone hotspot needs WPA2-Personal and 2.4 GHz.";
            else wMsg = "No response from the access point. Check the password and that the hotspot is on (hotspot screen open).";
            if (wifi_ssid.length() > 0) wifiBegin(wifi_ssid, wifi_pass);   // return to the previous network
            wState = 3;
        }
        if (ev.tab) { if (wifi_ssid.length() > 0) wifiBegin(wifi_ssid, wifi_pass); wState = 0; }
    } else if (wState == 3) {
        if (ev.enter || ev.tab) wState = 0;
    }
    if (now - wDrawAt >= 150 || ev.enter || ev.tab || ev.del || ev.arrowEdge != ARROW_NONE) { wDrawAt = now; drawWifiMgr(); }
}

// ================= 14. TOOLS: calculator, timer, random, system (v5.5) =================
int tlTab = 0;                      // 0 calculator, 1 timer, 2 random, 3 system
String tlExpr = "", tlLast = "";
String tlHist[4];
static const char* calcP;
static bool calcErr = false;
static double calcExpr();
static void calcSkip() { while (*calcP == ' ') calcP++; }
static double calcPrim() {
    calcSkip();
    if (*calcP == '(') {
        calcP++;
        double v = calcExpr();
        calcSkip();
        if (*calcP == ')') calcP++; else calcErr = true;
        return v;
    }
    if (*calcP == '-') { calcP++; return -calcPrim(); }
    if (*calcP == '+') { calcP++; return calcPrim(); }
    char* e;
    double v = strtod(calcP, &e);
    if (e == calcP) { calcErr = true; return 0; }
    calcP = e;
    return v;
}
static double calcPow() {
    double b = calcPrim();
    calcSkip();
    if (*calcP == '^') { calcP++; return pow(b, calcPow()); }
    return b;
}
static double calcTerm() {
    double v = calcPow();
    for (;;) {
        calcSkip();
        if (*calcP == '*') { calcP++; v *= calcPow(); }
        else if (*calcP == '/') { calcP++; double d = calcPow(); if (d == 0) calcErr = true; else v /= d; }
        else if (*calcP == '%') { calcP++; double d = calcPow(); if (d == 0) calcErr = true; else v = fmod(v, d); }
        else return v;
    }
}
static double calcExpr() {
    double v = calcTerm();
    for (;;) {
        calcSkip();
        if (*calcP == '+') { calcP++; v += calcTerm(); }
        else if (*calcP == '-') { calcP++; v -= calcTerm(); }
        else return v;
    }
}
// evaluates an expression; ok=false on error
String calcEval(const String& expr, bool& ok) {
    calcP = expr.c_str();
    calcErr = false;
    double v = calcExpr();
    calcSkip();
    if (*calcP != 0) calcErr = true;
    if (calcErr || !(v == v) || v > 1e300 || v < -1e300) { ok = false; return "error"; }
    char b[32];
    snprintf(b, sizeof(b), "%.10g", v);
    ok = true;
    return String(b);
}

// ----- timer -----
// called from loop(): the alarm fires even outside the Tools section
void timerTick() {
    if (tmRunning && millis() >= tmEnd) {
        tmRunning = false;
        tmDone = true;
        tmLeftMs = 0;
    }
}
static unsigned long tmRemaining() { return tmRunning ? (tmEnd > millis() ? tmEnd - millis() : 0) : tmLeftMs; }

// ----- random -----
int tlRMode = 0, tlD1 = 1, tlD2 = 1, tlCoin = 0, tlBall = 0, tlNum = 0;

static void tlPips(int x, int y, int v) {
    aaRR(x, y, 40, 40, 8, 0xFFFF);
    int cx = x + 20, cy = y + 20, o = 11;
    uint16_t k = C565(30, 30, 40);
    if (v == 1 || v == 3 || v == 5) aaCirc(cx, cy, 4, k);
    if (v >= 2) { aaCirc(cx - o, cy - o, 4, k); aaCirc(cx + o, cy + o, 4, k); }
    if (v >= 4) { aaCirc(cx + o, cy - o, 4, k); aaCirc(cx - o, cy + o, 4, k); }
    if (v == 6) { aaCirc(cx - o, cy, 4, k); aaCirc(cx + o, cy, 4, k); }
}

void drawTools() {
    vGrad(0, 135, C565(12, 14, 40), C565(3, 3, 12));
    static const char* TN[4] = {"Calc", "Timer", "Dice", "Info"};
    for (int i = 0; i < 4; i++) {
        bool sel = (i == tlTab);
        aaRR(5 + i * 58, 3, 54, 16, 6, sel ? C565(255, 140, 60) : C565(30, 36, 64));
        canvas.setTextColor(sel ? 0x0000 : 0xFFFF);
        canvas.setTextDatum(textdatum_t::top_center);
        canvas.drawString(TN[i], 32 + i * 58, 7);
        canvas.setTextDatum(textdatum_t::top_left);
    }
    char b[48];
    if (tlTab == 0) {
        aaRR(6, 25, 228, 22, 6, C565(26, 32, 58));
        canvas.setFont(&fonts::DejaVu12);
        canvas.setTextColor(0xFFFF);
        String shown = tlExpr;
        if (shown.length() > 24) shown = shown.substring(shown.length() - 24);
        canvas.drawString(shown + "_", 12, 30);
        canvas.setFont(&fonts::DejaVu18);
        canvas.setTextColor(C565(80, 255, 120));
        canvas.drawString(tlLast.length() ? ("= " + tlLast) : String(""), 8, 52);
        setUiFont();
        canvas.setTextColor(C565(150, 160, 190));
        for (int i = 0; i < 4; i++) canvas.drawString(tlHist[i], 10, 78 + i * 11);
        setChatFont();
        canvas.setTextColor(C565(120, 126, 150));
        canvas.drawString("Enter =   Del erase   x = multiply", 6, 124);
    } else if (tlTab == 1) {
        unsigned long rem = tmRemaining(), total = (unsigned long)TM_PRESETS[tmPreset] * 60000UL;
        float frac = total ? (float)rem / (float)total : 0;
        if (frac > 1) frac = 1;
        int cx = 66, cy = 82;
        bool flash = tmDone && ((millis() / 400) & 1);
        for (int i = 0; i < 48; i++) {
            float a0 = i * 6.2832f / 48, a1 = (i + 1) * 6.2832f / 48;
            bool on = (i < (int)(frac * 48 + 0.5f)) && !tmDone;
            aaLine(cx + sinf(a0) * 40, cy - cosf(a0) * 40, cx + sinf(a1) * 40, cy - cosf(a1) * 40, 3.0f,
                   flash ? C565(255, 70, 70) : (on ? C565(255, 150, 60) : C565(40, 46, 76)));
        }
        unsigned long s = (rem + 999) / 1000;
        snprintf(b, sizeof(b), "%02lu:%02lu", s / 60, s % 60);
        canvas.setFont(&fonts::DejaVu24);
        canvas.setTextDatum(textdatum_t::middle_center);
        canvas.setTextColor(tmDone ? C565(255, 90, 90) : 0xFFFF);
        canvas.drawString(b, cx, cy);
        canvas.setTextDatum(textdatum_t::top_left);
        setUiFont();
        for (int i = 0; i < 6; i++) {
            int x = 124 + (i % 3) * 38, y = 34 + (i / 3) * 26;
            aaRR(x, y, 34, 22, 6, i == tmPreset ? C565(255, 140, 60) : C565(30, 36, 64));
            snprintf(b, sizeof(b), "%d", TM_PRESETS[i]);
            canvas.setTextColor(i == tmPreset ? 0x0000 : 0xFFFF);
            canvas.setTextDatum(textdatum_t::top_center);
            canvas.drawString(b, x + 17, y + 7);
            canvas.setTextDatum(textdatum_t::top_left);
        }
        setChatFont();
        canvas.setTextColor(C565(150, 160, 190));
        canvas.drawString("min: keys 1-6", 124, 88);
        canvas.drawString("Enter start / pause", 124, 100);
        canvas.drawString("Del reset", 124, 112);
    } else if (tlTab == 2) {
        setChatFont();
        canvas.setTextColor(C565(150, 160, 190));
        canvas.drawString("1 dice  2 coin  3 ball  4 number", 6, 124);
        if (tlRMode == 1) { tlPips(50, 45, tlD1); tlPips(150, 45, tlD2); }
        if (tlRMode == 2) {
            aaCirc(120, 70, 30, C565(255, 206, 50));
            aaCirc(120, 70, 25, C565(230, 170, 30));
            canvas.setTextColor(0x0000);
            canvas.setTextDatum(textdatum_t::middle_center);
            canvas.drawString(tlCoin ? "TAILS" : "HEADS", 120, 70);
            canvas.setTextDatum(textdatum_t::top_left);
        }
        if (tlRMode == 3) {
            static const char* BALL[10] = {"Yes, no arguments", "No. Don't even think about it", "Ask later, I'm busy", "100%, boss", "Terrible idea",
                                           "The stars say: maybe", "Do it your way, as always", "Definitely yes", "Slim chances", "Do you even believe that?"};
            aaCirc(120, 70, 36, C565(20, 20, 32));
            aaCirc(120, 70, 33, C565(34, 34, 56));
            canvas.setTextColor(C565(180, 190, 255));
            canvas.setTextDatum(textdatum_t::middle_center);
            std::vector<String> ls = wrapLines(String(BALL[tlBall]), 56, 4);
            for (size_t i = 0; i < ls.size() && i < 4; i++) canvas.drawString(ls[i], 120, 56 + (int)i * 11);
            canvas.setTextDatum(textdatum_t::top_left);
        }
        if (tlRMode == 4) {
            canvas.setFont(&fonts::DejaVu40);
            canvas.setTextColor(0xFFFF);
            canvas.setTextDatum(textdatum_t::middle_center);
            snprintf(b, sizeof(b), "%d", tlNum);
            canvas.drawString(b, 120, 70);
            canvas.setTextDatum(textdatum_t::top_left);
        }
        if (tlRMode == 0) { canvas.setTextColor(0xFFFF); canvas.drawString("Press 1, 2, 3 or 4", 60, 62); }
        setUiFont();
    } else {
        setUiFont();
        canvas.setTextColor(0xFFFF);
        int y = 26;
        snprintf(b, sizeof(b), "Battery: %d%%", (int)M5Cardputer.Power.getBatteryLevel()); canvas.drawString(b, 10, y); y += 13;
        snprintf(b, sizeof(b), "Heap free: %u KB", (unsigned)(ESP.getFreeHeap() / 1024)); canvas.drawString(b, 10, y); y += 13;
        unsigned long up = millis() / 1000;
        snprintf(b, sizeof(b), "Uptime: %luh %02lum", up / 3600, (up / 60) % 60); canvas.drawString(b, 10, y); y += 13;
        snprintf(b, sizeof(b), "SD: %u MB", (unsigned)(SD.cardSize() / 1048576ULL)); canvas.drawString(b, 10, y); y += 13;
        snprintf(b, sizeof(b), "Spent: %.2f", sessionCost()); canvas.drawString(b, 10, y); y += 13;
        bool wc = (WiFi.status() == WL_CONNECTED);
        snprintf(b, sizeof(b), "WiFi: %s", wc ? "connected" : "off"); canvas.drawString(b, 10, y); y += 13;
        if (wc) {
            snprintf(b, sizeof(b), "IP: %s  %d dBm", WiFi.localIP().toString().c_str(), WiFi.RSSI()); canvas.drawString(b, 10, y); y += 13;
        }
        snprintf(b, sizeof(b), "MAC: %s", WiFi.macAddress().c_str()); canvas.drawString(b, 10, y);
    }
    setUiFont();
    canvas.pushSprite(0, 0);
}
void loopTools() {
    static unsigned long last = 0;
    bool force = false;
    if (ev.tab) { tlTab = (tlTab + 1) % 4; force = true; }
    if (tlTab == 0) {
        for (char c : ev.chars) {
            if (c == 'x' || c == 'X') c = '*';
            if (c == ',') c = '.';
            if (!((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' || c == '*' || c == '/' || c == '(' || c == ')' || c == '^' || c == '%')) continue;
            if (tlExpr.length() == 0 && tlLast.length() > 0 && (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '%')) tlExpr = tlLast;
            if (tlExpr.length() < 60) tlExpr += c;
            force = true;
        }
        if (ev.del && tlExpr.length() > 0) { tlExpr.remove(tlExpr.length() - 1); force = true; }
        if (ev.enter && tlExpr.length() > 0) {
            bool ok = false;
            String r = calcEval(tlExpr, ok);
            for (int i = 3; i > 0; i--) tlHist[i] = tlHist[i - 1];
            tlHist[0] = tlExpr + " = " + r;
            if (ok) { tlLast = r; tlExpr = "" ; }
            force = true;
        }
    } else if (tlTab == 1) {
        for (char c : ev.chars) if (c >= '1' && c <= '6' && !tmRunning) { tmPreset = c - '1'; tmLeftMs = (unsigned long)TM_PRESETS[tmPreset] * 60000UL; tmDone = false; force = true; }
        if (ev.enter) {
            if (tmDone) { tmDone = false; tmLeftMs = (unsigned long)TM_PRESETS[tmPreset] * 60000UL; }
            else if (tmRunning) { tmLeftMs = tmRemaining(); tmRunning = false; }
            else { tmEnd = millis() + tmLeftMs; tmRunning = true; }
            force = true;
        }
        if (ev.del) { tmRunning = false; tmDone = false; tmLeftMs = (unsigned long)TM_PRESETS[tmPreset] * 60000UL; force = true; }
    } else if (tlTab == 2) {
        for (char c : ev.chars) {
            if (c == '1') { tlRMode = 1; tlD1 = random(1, 7); tlD2 = random(1, 7); force = true; }
            if (c == '2') { tlRMode = 2; tlCoin = random(2); force = true; }
            if (c == '3') { tlRMode = 3; tlBall = random(10); force = true; }
            if (c == '4') { tlRMode = 4; tlNum = random(1, 101); force = true; }
        }
    }
    unsigned long now = millis();
    if (force || now - last >= 250) { last = now; drawTools(); }
}

void redrawCurrentGame() {
    switch (currentMode) {
        case APP_SNAKE:  drawSnake();  break;
        case APP_TETRIS: drawTetris(); break;
        case APP_RACE:   drawRace();   break;
        case APP_PONG:   drawPong();   break;
        case APP_FLAPPY: drawFlappy(); break;
        case APP_RUN:    drawRun();    break;
        case APP_BRICK:  drawBreakout(); break;
        case APP_2048:   drawG2048();  break;
        default: break;
    }
}

void checkGameComment() {
    bool over = false;
    const char* name = "";
    int sc = 0, hi = 0, gi = 0;
    switch (currentMode) {
        case APP_SNAKE:  over = sGameOver; name = "Snake";   sc = sScore; hi = snakeHighScore;  gi = 0; break;
        case APP_TETRIS: over = tGameOver; name = "Tetris";   sc = tScore; hi = tetrisHighScore; gi = 1; break;
        case APP_RACE:   over = rGameOver; name = "Race";    sc = rScore; hi = raceHighScore;   gi = 2; break;
        case APP_PONG:   over = pGameOver; name = "Pong"; sc = pScore; hi = pongHighScore;  gi = 3; break;
        case APP_FLAPPY: over = flGameOver; name = "Flappy";          sc = flScore; hi = flappyHighScore; gi = 4; break;
        case APP_RUN:    over = ruGameOver; name = "Platformer";      sc = ruScore; hi = runHighScore;    gi = 5; break;
        case APP_BRICK:  over = bkGameOver; name = "Breakout";        sc = bkScore; hi = brickHighScore;  gi = 6; break;
        case APP_2048:   over = tfGameOver; name = "2048";            sc = tfScore; hi = g2048HighScore;  gi = 7; break;
        default: return;
    }
    if (!over || gameCommentDone) return;
    gameCommentDone = true;
    gamesPlayed++;
    petAddCoins(sc);
    if (roundRecord) noRecStreak[gi] = 0; else noRecStreak[gi]++;
    if (!comments_enabled || api_key.length() == 0 || WiFi.status() != WL_CONNECTED) return;

    commentBusy = true;
    redrawCurrentGame();

    String prompt = String("The owner just lost a game: ") + name + ". Score " + String(sc) + ", record " + String(hi) +
                    ", difficulty " + DIFF_NAMES[gameDiff] + ".";
    if (roundRecord) prompt += " This is a NEW record.";
    if (noRecStreak[gi] >= 2) prompt += String(" This is already game ") + String(noRecStreak[gi]) + " in a row without a new record: tease them.";
    prompt += String(" Games played today: ") + String(gamesPlayed) + ". " + timeContext() +
              " React with ONE short sentence (up to 15 words) in your sarcastic style, no markdown.";
    bool ok = false;
    String r = askLLM(prompt, false, 120, 15000, ok);
    commentBusy = false;
    if (ok) {
        r.replace("\n", " ");
        utf8Trim(r, 200);
        gameComment = r;
    }
    redrawCurrentGame();
}

// ================= APP SWITCHING =================
void startAppRaw(int i) {
    paused = false;
    pauseDrawn = false;
    switch (i) {
        case 0: currentMode = APP_DEEPSEEK; initAITerminal(); break;
        case 1: currentMode = APP_SNAKE;    initSnake();  drawSnake();  break;
        case 2: currentMode = APP_TETRIS;   initTetris(); drawTetris(); break;
        case 3: currentMode = APP_RACE;     initRace();   drawRace();   break;
        case 4: currentMode = APP_PONG;     initPong();   drawPong();   break;
        case 5: currentMode = APP_HALL;     if (!tipTried) fetchTip(); else drawHall(); break;
        case 6: currentMode = APP_FLAPPY;   initFlappy();   drawFlappy();   break;
        case 7: currentMode = APP_RUN;      initRun();      drawRun();      break;
        case 8: currentMode = APP_BRICK;    initBreakout(); drawBreakout(); break;
        case 9: currentMode = APP_2048;     initG2048();    drawG2048();    break;
        case 10: currentMode = APP_PET;     initPet();      drawPet();      break;
        case 11: currentMode = APP_CLOCK;   calLoaded = false; drawClock(); break;
        case 12: currentMode = APP_WIFI;    initWifiMgr(); drawWifiMgr(); break;
        case 13: currentMode = APP_TOOLS;   drawTools(); break;
    }
}

void startApp(int i) {   // smooth backlight fade when entering an app
    fadeOut(80);
    startAppRaw(i);
    fadeIn(110, (i == 10 && petSleeping) ? 24 : baseBright());
}

void backToMenuRaw() {
    if (scoreDirty) saveScores();
    if (petDirty) savePet();
    currentMode = MAIN_MENU;
    drawMainMenu();
}

void backToMenu() {
    fadeOut(80);
    backToMenuRaw();
    fadeIn(110, baseBright());
}
void backToMenuFwd() { backToMenu(); }

void loopMenu() {
    bool redraw = false;
    int launch = -1;
    {
        static int lastMin = -1;
        static unsigned long lastTick = 0;
        struct tm ti;
        int mn = getLocalTime(&ti, 0) ? ti.tm_min : -2;
        if (mn != lastMin) { lastMin = mn; redraw = true; }                    // clock in the header
        if ((tmRunning || tmDone) && millis() - lastTick >= 500) { lastTick = millis(); redraw = true; }  // timer in the header
    }
    if (ev.arrowEdge == ARROW_LEFT && menuSelection > 0) { menuSelection--; redraw = true; }
    if (ev.arrowEdge == ARROW_RIGHT && menuSelection < TOTAL_APPS - 1) { menuSelection++; redraw = true; }
    if (ev.arrowEdge == ARROW_UP && menuSelection >= 4) { menuSelection -= 4; redraw = true; }
    if (ev.arrowEdge == ARROW_DOWN) {
        if (menuSelection + 4 < TOTAL_APPS) { menuSelection += 4; redraw = true; }
        else if (menuSelection < TOTAL_APPS - 1) { menuSelection = TOTAL_APPS - 1; redraw = true; }
    }
    for (char c : ev.chars) {
        if (c == 'd' || c == 'D') { gameDiff = (gameDiff + 1) % 3; markScoresDirty(); redraw = true; }
        if (c >= '1' && c <= '9' && (c - '1') < TOTAL_APPS) { menuSelection = c - '1'; launch = menuSelection; }
        if (c == '0' && TOTAL_APPS >= 10) { menuSelection = 9; launch = 9; }
    }
    if (ev.enter) launch = menuSelection;

    static unsigned long lastFrame = 0;   // the menu is animated: redraw at ~30 fps
    if (launch >= 0) startApp(MENU_ORDER[launch]);
    else if (redraw || millis() - lastFrame >= 33) { lastFrame = millis(); drawMainMenu(); }
}

// ================= ROCKET LOGO (boot screen) =================

void bootLogo() {
    bootAnim();
}

// ================= SETUP =================
void setup() {
    Serial.begin(115200);
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);  // true = enable the keyboard
    M5Cardputer.Display.setRotation(1);

    // One sprite for the whole runtime (no constant delete/create: it fragments the heap)
    canvas.setColorDepth(16);
    if (!canvas.createSprite(240, 135)) {
        M5Cardputer.Display.fillScreen(TFT_BLACK);
        M5Cardputer.Display.setTextColor(TFT_RED);
        M5Cardputer.Display.drawString("Sprite alloc failed", 10, 60);
        while (true) delay(1000);
    }

    loadConfig();
    loadScores();
    loadMemory();
    loadPet();
    applyBrightness();
    if (wifi_auto) wifiAutoConnect();   // network from config.json + saved (/wifi.json), pick the strongest visible
    Serial.printf("SD ready: %d, free heap: %u\n", sdReady, (unsigned)ESP.getFreeHeap());
    bootLogo();
    drawMainMenu();
}

// ================= LOOP =================
void loop() {
    M5Cardputer.update();
    pollKeys();
    timerTick();
    {   // battery saving: the screen dims without key presses (dim_s in config.json, 0 = off)
        static unsigned long lastAct = 0;
        static bool dimmed = false;
        if (M5Cardputer.Keyboard.isPressed()) {
            lastAct = millis();
            if (dimmed) { dimmed = false; if (!petSleeping) applyBrightness(); }
        } else if (dim_sec > 0 && !dimmed && !petSleeping &&
                   millis() - lastAct > (unsigned long)dim_sec * (currentMode == APP_DEEPSEEK ? 3UL : 1UL) * 1000UL) {
            dimmed = true;
            M5Cardputer.Display.setBrightness(12);
        }
    }

    // Global exit from an app: Fn + Del (or Fn + `)
    if (currentMode != MAIN_MENU && ev.exitCombo) {
        backToMenu();
        return;
    }

    switch (currentMode) {
        case MAIN_MENU:    loopMenu();   break;
        case APP_DEEPSEEK: loopAI();     break;
        case APP_SNAKE:    loopSnake();  break;
        case APP_TETRIS:   loopTetris(); break;
        case APP_RACE:     loopRace();   break;
        case APP_PONG:     loopPong();   break;
        case APP_HALL:     loopHall();   break;
        case APP_FLAPPY:   loopFlappy(); break;
        case APP_RUN:      loopRun();    break;
        case APP_BRICK:    loopBreakout(); break;
        case APP_2048:     loopG2048();  break;
        case APP_PET:      loopPet();    break;
        case APP_CLOCK:    loopClock();  break;
        case APP_WIFI:     loopWifiMgr(); break;
        case APP_TOOLS:    loopTools();   break;
    }

    checkGameComment();
    ensureNtp();

    // Write scores to SD only in the menu so a game does not freeze
    if (currentMode == MAIN_MENU && scoreDirty) saveScores();

    delay(1);
}
