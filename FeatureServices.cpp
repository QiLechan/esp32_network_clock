#include "ClockAppInternal.h"
#include <stdio.h>
#include <string.h>

// --- Globals required by the header but not owned by ClockApp.cpp ---

WebModeState webMode = WEB_OFF;
bool uiDark = false;
unsigned long lastThemeCheck = 0;
TaskHandle_t weatherTaskHandle = nullptr;

// Fields after `face` are the optional 2026-09 additions:
// screenOff, screenOffStart, screenOffEnd, autoBright, lightDarkTheme
ClockSettings deviceSettings = {"CST-8", 100, 12, 22, 7, 31.2304f, 121.4737f, 1, FACE_MINIMAL, 0, 1, 6, 0, 0};
ClockSchedule schedules[5] = {};
char weatherText[32] = "天气等待更新";
char weatherDetail[24] = "";
char nextScheduleText[40] = "暂无日程";

char airText[24] = "--";
char pmText[20] = "";
char uvText[16] = "";
char sunText[20] = "";
char sunsetText[20] = "";
int airAqi = -1;
bool screenOffActive = false;
uint32_t bootCount = 0;
uint32_t crashCount = 0;
char lastResetText[32] = "";

// Where the current clock value came from.
enum TimeSource { TIME_SRC_UNKNOWN = 0, TIME_SRC_NTP, TIME_SRC_SNAPSHOT, TIME_SRC_MANUAL };
static TimeSource timeSource = TIME_SRC_UNKNOWN;

static int lastAlertMinute = -1;
static unsigned long lastSnapshotSave = 0;

// Backlight PWM state (only meaningful when TFT_BACKLIGHT_PIN is wired).
#if TFT_BACKLIGHT_PIN >= 0
static int lastBrightness = -1;
#endif

static void copyText(char *target, size_t size, const String &value) {
  strncpy(target, value.c_str(), size - 1);
  target[size - 1] = '\0';
}

// =========================================================================== //
// Settings persistence
// =========================================================================== //

void loadFeatureSettings() {
  preferences.begin("clock-cfg", true);
  copyText(deviceSettings.timezone, sizeof(deviceSettings.timezone), preferences.getString("tz", "CST-8"));
  deviceSettings.brightness = preferences.getUChar("bright", 100);
  deviceSettings.nightBrightness = preferences.getUChar("night", 12);
  deviceSettings.nightStart = preferences.getUChar("night-s", 22);
  deviceSettings.nightEnd = preferences.getUChar("night-e", 7);
  deviceSettings.latitude = preferences.getFloat("lat", 31.2304f);
  deviceSettings.longitude = preferences.getFloat("lon", 121.4737f);
  deviceSettings.hour24 = preferences.getUChar("h24", 1);
  deviceSettings.face = preferences.getUChar("face", FACE_MINIMAL);
  deviceSettings.screenOff = preferences.getUChar("so", 0);
  deviceSettings.screenOffStart = preferences.getUChar("so-s", 1);
  deviceSettings.screenOffEnd = preferences.getUChar("so-e", 6);
  deviceSettings.autoBright = preferences.getUChar("ab", 0);
  deviceSettings.lightDarkTheme = preferences.getUChar("lt-dark", 0);
  preferences.end();
}

void saveFeatureSettings() {
  preferences.begin("clock-cfg", false);
  preferences.putString("tz", deviceSettings.timezone);
  preferences.putUChar("bright", deviceSettings.brightness);
  preferences.putUChar("night", deviceSettings.nightBrightness);
  preferences.putUChar("night-s", deviceSettings.nightStart);
  preferences.putUChar("night-e", deviceSettings.nightEnd);
  preferences.putFloat("lat", deviceSettings.latitude);
  preferences.putFloat("lon", deviceSettings.longitude);
  preferences.putUChar("h24", deviceSettings.hour24);
  preferences.putUChar("face", deviceSettings.face);
  preferences.putUChar("so", deviceSettings.screenOff);
  preferences.putUChar("so-s", deviceSettings.screenOffStart);
  preferences.putUChar("so-e", deviceSettings.screenOffEnd);
  preferences.putUChar("ab", deviceSettings.autoBright);
  preferences.putUChar("lt-dark", deviceSettings.lightDarkTheme);
  preferences.end();
}

// =========================================================================== //
// Schedule persistence
// =========================================================================== //

void loadSchedules() {
  preferences.begin("clock-plan", true);
  for (uint8_t i = 0; i < 5; ++i) {
    char key[8];
    snprintf(key, sizeof(key), "s%u", i);
    String raw = preferences.getString(key, "");
    if (raw.length() == 0) continue;
    int p1 = raw.indexOf('|');
    int p2 = raw.indexOf('|', p1 + 1);
    int p3 = raw.indexOf('|', p2 + 1);
    int p4 = raw.indexOf('|', p3 + 1);
    int p5 = raw.indexOf('|', p4 + 1);
    int p6 = raw.indexOf('|', p5 + 1);
    int p7 = raw.indexOf('|', p6 + 1);
    if (p7 < 0) continue;
    schedules[i].enabled = raw.substring(0, p1).toInt() != 0;
    schedules[i].alarm = raw.substring(p1 + 1, p2).toInt() != 0;
    schedules[i].hour = raw.substring(p2 + 1, p3).toInt();
    schedules[i].minute = raw.substring(p3 + 1, p4).toInt();
    schedules[i].weekMask = raw.substring(p4 + 1, p5).toInt();
    schedules[i].noticeMask = raw.substring(p5 + 1, p6).toInt();
    copyText(schedules[i].title, sizeof(schedules[i].title), raw.substring(p6 + 1, p7));
    copyText(schedules[i].description, sizeof(schedules[i].description), raw.substring(p7 + 1));
  }
  preferences.end();
}

// =========================================================================== //
// Night theme + brightness
// =========================================================================== //

bool isNightHour(uint8_t hour) {
  if (deviceSettings.nightStart == deviceSettings.nightEnd) return false;
  if (deviceSettings.nightStart < deviceSettings.nightEnd)
    return hour >= deviceSettings.nightStart && hour < deviceSettings.nightEnd;
  return hour >= deviceSettings.nightStart || hour < deviceSettings.nightEnd;
}

// Prepare the backlight PWM channel. Arduino-ESP32 3.x requires an explicit
// ledcAttach() before analogWrite() can drive the pin; 2.x uses ledcSetup().
void backlightSetup() {
#if TFT_BACKLIGHT_PIN >= 0
  pinMode(TFT_BACKLIGHT_PIN, OUTPUT);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(TFT_BACKLIGHT_PIN, 5000, 8);
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BACKLIGHT_PIN, 0);
#endif
  analogWrite(TFT_BACKLIGHT_PIN, 255);
  lastBrightness = 255;
  Serial.print("Backlight PWM on GPIO");
  Serial.println(TFT_BACKLIGHT_PIN);
#else
  Serial.println("Backlight pin not wired (TFT_BACKLIGHT_PIN=-1)");
#endif
}

void updateBrightness() {
  // A blanked screen wins over every other brightness rule.
  int percent = 0;
  if (!screenOffActive) {
    struct tm now;
    bool atNight = getLocalTime(&now, 5) && isNightHour(now.tm_hour);
    percent = atNight ? deviceSettings.nightBrightness : deviceSettings.brightness;

    // Ambient-light tracking (only useful when the backlight is PWM driven).
    int ambient = lightSensorPercent();
    if (deviceSettings.autoBright && ambient >= 0) {
      const int floorPct = 8;   // never go fully black while awake
      int top = percent < floorPct ? floorPct : percent;
      percent = floorPct + (top - floorPct) * ambient / 100;
    }
  }
  percent = constrain(percent, 0, 100);

#if TFT_BACKLIGHT_PIN >= 0
  int duty = map(percent, 0, 100, 0, 255);
  if (duty != lastBrightness) {
    lastBrightness = duty;
    analogWrite(TFT_BACKLIGHT_PIN, duty);
  }
#else
  (void)percent;  // no PWM pin: the screen can only be blanked, not dimmed
#endif
}

// =========================================================================== //
// Weather fetch (background FreeRTOS task)
// =========================================================================== //

static const char *weatherName(int code) {
  if (code == 0) return "晴";
  if (code <= 3) return "多云";
  if (code == 45 || code == 48) return "雾";
  if (code <= 67) return "雨";
  if (code <= 77) return "雪";
  if (code <= 82) return "阵雨";
  if (code <= 86) return "阵雪";
  return "雷雨";
}

// US AQI bands line up with the Chinese 优/良/轻度/中度/重度/严重 bands, so the
// short label is shown on the panel and the long one on the status page.
static const char *aqiShortName(int aqi) {
  if (aqi <= 50) return "优";
  if (aqi <= 100) return "良";
  if (aqi <= 150) return "轻";
  if (aqi <= 200) return "中";
  if (aqi <= 300) return "重";
  return "严";
}

const char *aqiLongName(int aqi) {
  if (aqi < 0) return "--";
  if (aqi <= 50) return "优";
  if (aqi <= 100) return "良";
  if (aqi <= 150) return "轻度污染";
  if (aqi <= 200) return "中度污染";
  if (aqi <= 300) return "重度污染";
  return "严重污染";
}

// Open-Meteo returns ISO timestamps like "2026-09-18T05:32"; keep HH:MM only.
static void copyClockTime(char *out, size_t size, const char *prefix, const char *iso) {
  if (iso == nullptr) {
    out[0] = '\0';
    return;
  }
  const char *t = strchr(iso, 'T');
  if (t == nullptr || strlen(t) < 6) {
    out[0] = '\0';
    return;
  }
  snprintf(out, size, "%s%.5s", prefix, t + 1);
}

static bool fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(deviceSettings.latitude, 4) +
    "&longitude=" + String(deviceSettings.longitude, 4) +
    "&current=temperature_2m,weather_code"
    "&daily=temperature_2m_max,temperature_2m_min,sunrise,sunset"
    "&timezone=auto&forecast_days=1";

  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(url)) return false;

  int status = http.GET();
  bool ok = false;
  if (status == HTTP_CODE_OK) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
      float temperature = doc["current"]["temperature_2m"] | 0.0f;
      int code = doc["current"]["weather_code"] | -1;
      float tempMax = doc["daily"]["temperature_2m_max"][0] | 0.0f;
      float tempMin = doc["daily"]["temperature_2m_min"][0] | 0.0f;
      snprintf(weatherText, sizeof(weatherText), "%s %.0f°C", weatherName(code), temperature);
      snprintf(weatherDetail, sizeof(weatherDetail), "高%.0f° 低%.0f°", tempMax, tempMin);

      const char *sunriseIso = doc["daily"]["sunrise"][0] | "";
      const char *sunsetIso = doc["daily"]["sunset"][0] | "";
      copyClockTime(sunText, sizeof(sunText), "日出 ", sunriseIso);
      copyClockTime(sunsetText, sizeof(sunsetText), "日落 ", sunsetIso);
      ok = true;
    }
  }
  http.end();
  return ok;
}

// Air quality lives on a separate Open-Meteo host: AQI, PM2.5 and UV index.
static bool fetchAirQuality() {
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=" +
    String(deviceSettings.latitude, 4) + "&longitude=" + String(deviceSettings.longitude, 4) +
    "&current=us_aqi,pm2_5,uv_index&timezone=auto";

  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(url)) return false;

  int status = http.GET();
  bool ok = false;
  if (status == HTTP_CODE_OK) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
      airAqi = doc["current"]["us_aqi"] | -1;
      float pm = doc["current"]["pm2_5"] | 0.0f;
      float uv = doc["current"]["uv_index"] | -1.0f;
      if (airAqi >= 0) {
        snprintf(airText, sizeof(airText), "空气 %s%d", aqiShortName(airAqi), airAqi);
      } else {
        strncpy(airText, "--", sizeof(airText) - 1);
        airText[sizeof(airText) - 1] = '\0';
      }
      snprintf(pmText, sizeof(pmText), "PM %.0f", pm);
      if (uv >= 0.0f) snprintf(uvText, sizeof(uvText), "UV %.0f", uv);
      else strncpy(uvText, "UV --", sizeof(uvText) - 1);
      ok = true;
    }
  }
  http.end();
  return ok;
}

static void weatherTaskLoop(void *param) {
  (void)param;
  for (;;) {
    bool wxOk = fetchWeather();
    // Air quality is an optional extra: its success or failure must never
    // change the retry window, which follows the weather fetch alone.
    fetchAirQuality();
    // 30 min on success, 60 sec on failure, or wake early on notify.
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wxOk ? 30UL * 60UL * 1000UL : 60UL * 1000UL));
  }
}

void startWeatherTask() {
  if (weatherTaskHandle == nullptr) {
    xTaskCreate(weatherTaskLoop, "weather", 8192, nullptr, 1, &weatherTaskHandle);
  }
}

void requestWeatherRefresh() {
  if (weatherTaskHandle != nullptr) {
    xTaskNotifyGive(weatherTaskHandle);
  }
}

// Backward-compat wrapper — ClockApp.cpp still calls this from the main loop.
// It simply ensures the background task is running.
void updateWeather() {
  startWeatherTask();
}

// =========================================================================== //
// Schedule state (next-up + reminders)
// =========================================================================== //

void updateScheduleState() {
  struct tm now;
  if (!getLocalTime(&now, 5)) return;

  int bestMinutes = 8 * 24 * 60;
  int best = -1;
  for (uint8_t i = 0; i < 5; ++i) {
    ClockSchedule &item = schedules[i];
    if (!item.enabled || item.weekMask == 0) continue;

    static const int noticeOffsets[] = {0, 5, 15, 30, 60};
    int nowAbsolute = now.tm_yday * 1440 + now.tm_hour * 60 + now.tm_min;
    for (uint8_t notice = 0; notice < 5; ++notice) {
      if (!(item.noticeMask & (1 << notice))) continue;
      int eventMinutes = item.hour * 60 + item.minute;
      int noticeMinutes = eventMinutes - noticeOffsets[notice];
      int noticeDay = now.tm_wday;
      if (noticeMinutes < 0) { noticeMinutes += 1440; noticeDay = (noticeDay + 1) % 7; }
      if ((item.weekMask & (1 << noticeDay)) && noticeMinutes == now.tm_hour * 60 + now.tm_min && lastAlertMinute != nowAbsolute) {
        lastAlertMinute = nowAbsolute;
        queueStatus(item.title);
        // A reminder must never be swallowed by the night screen-off window.
        if (screenOffActive) wakeScreen();
      }
    }

    for (int day = 0; day < 7; ++day) {
      int targetDay = (now.tm_wday + day) % 7;
      if (!(item.weekMask & (1 << targetDay))) continue;
      int delta = day * 1440 + item.hour * 60 + item.minute - now.tm_hour * 60 - now.tm_min;
      if (delta < 0) continue;
      if (delta < bestMinutes) { bestMinutes = delta; best = i; }
      break;
    }
  }
  if (best < 0) copyText(nextScheduleText, sizeof(nextScheduleText), "暂无日程");
  else snprintf(nextScheduleText, sizeof(nextScheduleText), "%02u:%02u %s", schedules[best].hour, schedules[best].minute, schedules[best].title);
}

// =========================================================================== //
// Time persistence, manual time, boot diagnostics
// =========================================================================== //

void markTimeSynced() {
  timeSource = TIME_SRC_NTP;
  saveTimeSnapshot();
}

// Persist the current clock so a power cut does not wipe it.
void saveTimeSnapshot() {
  struct tm now;
  if (!getLocalTime(&now, 5)) return;
  time_t epoch = mktime(&now);
  if (epoch <= 0) return;

  preferences.begin("clock-time", false);
  preferences.putUInt("epoch", (uint32_t)epoch);
  preferences.end();
  lastSnapshotSave = millis();
}

// Restore the last known time at boot so the clock runs while offline.
bool restoreTimeSnapshot() {
  preferences.begin("clock-time", true);
  uint32_t epoch = preferences.getUInt("epoch", 0);
  preferences.end();
  if (epoch < 1735689600UL) return false;  // earlier than 2025-01-01 => junk

  struct timeval tv;
  tv.tv_sec = (time_t)epoch;
  tv.tv_usec = 0;
  settimeofday(&tv, nullptr);
  timeSource = TIME_SRC_SNAPSHOT;
  return true;
}

void applyManualTime(struct tm &draft) {
  draft.tm_isdst = -1;
  time_t epoch = mktime(&draft);
  if (epoch <= 0) return;

  struct timeval tv;
  tv.tv_sec = epoch;
  tv.tv_usec = 0;
  settimeofday(&tv, nullptr);
  timeSource = TIME_SRC_MANUAL;
  saveTimeSnapshot();
  queueStatus("时间已设置");
}

const char *timeSourceText() {
  switch (timeSource) {
    case TIME_SRC_NTP: return "网络校时";
    case TIME_SRC_SNAPSHOT: return "断电保持";
    case TIME_SRC_MANUAL: return "手动设置";
    default: return "未校时";
  }
}

void recordBootInfo() {
  esp_reset_reason_t reason = esp_reset_reason();
  strncpy(lastResetText, resetReasonText(reason), sizeof(lastResetText) - 1);
  lastResetText[sizeof(lastResetText) - 1] = '\0';

  bool abnormal = (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
                   reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT ||
                   reason == ESP_RST_BROWNOUT);

  preferences.begin("clock-diag", false);
  bootCount = preferences.getUInt("boots", 0) + 1;
  crashCount = preferences.getUInt("crashes", 0) + (abnormal ? 1 : 0);
  preferences.putUInt("boots", bootCount);
  preferences.putUInt("crashes", crashCount);
  preferences.putUInt("last-reset", (uint32_t)reason);
  preferences.end();

  Serial.print("Boot #");
  Serial.print(bootCount);
  Serial.print(" (abnormal: ");
  Serial.print(crashCount);
  Serial.print("), previous reset: ");
  Serial.println(lastResetText);
}

// Called once per second: persist the clock every five minutes.
void updateTimePersistence() {
  if (clockState != TIME_READY) return;
  if (millis() - lastSnapshotSave >= 5UL * 60UL * 1000UL) saveTimeSnapshot();
}

// =========================================================================== //
// Chip / pin sanity
//
// "The sensor shows no data" is a cheap observation but an expensive one to act
// on: a wrong pin number, a pin the chip does not route to the GPIO matrix, a
// missing pull-up and a dead part all look identical on the wire — while the
// fixes are completely different. These tables let the firmware eliminate the
// cheapest cause first ("this chip cannot use that pin at all") before anybody
// starts swapping wires or changing resistors.
//
// Only chips this project actually ships on are enumerated. An unrecognised
// chip reports "cannot judge" rather than being guessed at, because a wrong
// "pin is unusable" verdict is worse than no verdict.
// =========================================================================== //

const char *boardChipModel() {
  static char model[24];
  if (model[0] == '\0') {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
    strncpy(model, ESP.getChipModel(), sizeof(model) - 1);
#else
    // getChipModel() only appeared in core 2.x. An older core still gets a
    // usable banner instead of a build error.
    strncpy(model, "ESP32", sizeof(model) - 1);
#endif
    model[sizeof(model) - 1] = '\0';
  }
  return model;
}

// Model name reduced to uppercase letters and digits: "ESP32-C5" -> "ESP32C5".
// The core has spelled the part differently across versions, and a pin table
// keyed on one exact spelling would quietly stop matching instead of failing
// loudly — the worst possible outcome for a safety check.
static const char *chipModelKey() {
  static char key[24];
  if (key[0] == '\0') {
    size_t n = 0;
    for (const char *p = boardChipModel(); *p != '\0' && n < sizeof(key) - 1; ++p) {
      char c = *p;
      if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) key[n++] = c;
    }
    key[n] = '\0';
  }
  return key;
}

static bool chipIs(const char *suffix) {  // suffix is short: "C5", "S3", ...
  const char *key = chipModelKey();
  size_t suffixLen = strlen(suffix);
  size_t keyLen = strlen(key);
  if (keyLen < suffixLen) return false;
  return strcmp(key + (keyLen - suffixLen), suffix) == 0;
}

// Short variant tag for the parts that get their own pin table, nullptr when
// the part is not one of them (which includes the classic ESP32).
static const char *chipVariant() {
  static const char *const variants[] = {"C5", "C6", "C3", "C2", "S3", "S2", "H2", "P4"};
  for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); ++i) {
    if (chipIs(variants[i])) return variants[i];
  }
  return nullptr;
}

// Classic ESP32. Checked as "starts with ESP32 and is not a known variant" so
// that a core that reports e.g. "ESP32-D0WD-V3" still lands here.
static bool chipIsClassicEsp32() {
  return chipVariant() == nullptr && strncmp(chipModelKey(), "ESP32", 5) == 0;
}

// nullptr = the pin is usable as a plain digital GPIO; otherwise a reason.
const char *digitalPinProblem(uint8_t pin) {
  const char *variant = chipVariant();

  if (variant != nullptr && strcmp(variant, "C5") == 0) {
    // C5 spends GPIO16..22 on the SPI0/1 flash + PSRAM bus and tops out at 28.
    if (pin >= 16 && pin <= 22) return "C5 的 GPIO16-22 被 SPI Flash 占用";
    if (pin > 28) return "C5 没有这个 GPIO (最大 28)";
    return nullptr;
  }
  if (variant != nullptr && strcmp(variant, "C6") == 0) {
    if (pin >= 24 && pin <= 30) return "C6 的 GPIO24-30 被 SPI Flash 占用";
    if (pin > 30) return "C6 没有这个 GPIO (最大 30)";
    return nullptr;
  }
  if (variant != nullptr && strcmp(variant, "C3") == 0) {
    if (pin >= 11 && pin <= 17) return "C3 的 GPIO11-17 被 SPI Flash 占用";
    if (pin > 21) return "C3 没有这个 GPIO (最大 21)";
    return nullptr;
  }
  if (variant != nullptr && (strcmp(variant, "S3") == 0 || strcmp(variant, "S2") == 0)) {
    if (pin >= 26 && pin <= 32) return "S2/S3 的 GPIO26-32 被 SPI Flash/PSRAM 占用";
    return nullptr;
  }
  if (variant != nullptr && strcmp(variant, "C2") == 0) {
    if (pin > 20) return "C2 没有这个 GPIO (最大 20)";
    return nullptr;
  }
  if (variant == nullptr && chipIsClassicEsp32()) {
    if (pin >= 6 && pin <= 11) return "ESP32 的 GPIO6-11 被 SPI Flash 占用";
    if (pin >= 34 && pin <= 39) return "ESP32 的 GPIO34-39 只能输入，做不了单总线输出";
    if (pin > 39) return "ESP32 没有这个 GPIO (最大 39)";
    return nullptr;
  }
  return nullptr;  // chip not in the table: do not guess
}

// >= 0 : ADC1 channel number
//  -1  : the chip is known and this pin has no ADC channel
//  -2  : the chip is not in the table, so nothing can be claimed
// The distinction matters: a photoresistor on a pin without an ADC reads a
// rock-steady 0, which is indistinguishable from "the room is pitch black".
int adcChannelOf(uint8_t pin) {
  const char *variant = chipVariant();

  if (variant != nullptr && strcmp(variant, "C5") == 0) {
    return (pin >= 1 && pin <= 6) ? (int)pin - 1 : -1;    // ADC1 = GPIO1..6
  }
  if (variant != nullptr && strcmp(variant, "C6") == 0) {
    return (pin <= 6) ? (int)pin : -1;                    // ADC1 = GPIO0..6
  }
  if (variant != nullptr && (strcmp(variant, "C3") == 0 || strcmp(variant, "C2") == 0)) {
    return (pin <= 4) ? (int)pin : -1;                    // ADC1 = GPIO0..4
  }
  if (variant != nullptr && (strcmp(variant, "S3") == 0 || strcmp(variant, "S2") == 0)) {
    return (pin >= 1 && pin <= 10) ? (int)pin - 1 : -1;   // ADC1 = GPIO1..10
  }
  if (variant == nullptr && chipIsClassicEsp32()) {       // classic ADC1
    switch (pin) {
      case 36: return 0;
      case 39: return 3;
      case 32: return 4;
      case 33: return 5;
      case 34: return 6;
      case 35: return 7;
      default: return -1;
    }
  }
  return -2;
}

// One screenful that answers "which chip am I on, and can the configured pins
// even work here?" — printed before any sensor is probed.
void boardInfoPrint() {
  Serial.println();
  Serial.println("--- chip ---");
  Serial.print("model : ");
  Serial.print(ESP.getChipModel());
  Serial.print("  rev ");
  Serial.print(ESP.getChipRevision());
  Serial.print("  cores ");
  Serial.print(ESP.getChipCores());
  Serial.print("  @");
  Serial.print(ESP.getCpuFreqMHz());
  Serial.println(" MHz");
  Serial.print("flash : ");
  Serial.print((unsigned)(ESP.getFlashChipSize() / 1024));
  Serial.print(" KB   sketch ");
  Serial.print((unsigned)(ESP.getSketchSize() / 1024));
  Serial.print(" KB   heap ");
  Serial.println((unsigned)(ESP.getFreeHeap() / 1024));
  Serial.print("idf   : ");
  Serial.println(ESP.getSdkVersion());

  Serial.print("pins  : ENV  ");
#if ENV_SENSOR_TYPE == 11 || ENV_SENSOR_TYPE == 22
  Serial.print("GPIO");
  Serial.print(ENV_SENSOR_PIN);
  {
    const char *problem = digitalPinProblem(ENV_SENSOR_PIN);
    if (problem != nullptr) {
      Serial.print("  <== 不可用: ");
      Serial.println(problem);
      Serial.println("        改接一根空闲 GPIO，并把 ClockAppInternal.h 里的 ENV_SENSOR_PIN 一起改掉");
    } else {
      Serial.println("  (数字口，可用)");
    }
  }
#else
  Serial.println("未启用 (ENV_SENSOR_TYPE=0)");
#endif

  Serial.print("        LIGHT ");
#if LIGHT_SENSOR_PIN >= 0
  Serial.print("GPIO");
  Serial.print(LIGHT_SENSOR_PIN);
  {
    int channel = adcChannelOf(LIGHT_SENSOR_PIN);
    if (channel >= 0) {
      Serial.print("  (ADC1_CH");
      Serial.print(channel);
      Serial.println("，可用)");
    } else if (channel == -1) {
      Serial.print("  <== 本芯片这个引脚没有 ADC，analogRead 只会恒为 0");
      Serial.println();
    } else {
      Serial.println("  (芯片型号未收录，跳过检查)");
    }
  }
#else
  Serial.println("未启用 (LIGHT_SENSOR_PIN=-1)");
#endif
  Serial.println();
}

// =========================================================================== //
// BLE command processing (CFG + SCHED writes)
// =========================================================================== //

static bool splitField(const String &source, int index, String &result) {
  int start = 0;
  for (int i = 0; i < index; ++i) {
    start = source.indexOf('|', start);
    if (start < 0) return false;
    ++start;
  }
  int end = source.indexOf('|', start);
  result = end < 0 ? source.substring(start) : source.substring(start, end);
  return true;
}

bool processFeatureCommand(const String &value, String &response) {
  // CFG|tz|bright|night|n-s|n-e|lat|lon|h24|face
  // Fields 8 (h24) and 9 (face) are optional — old Android apps can omit them.
  if (value.startsWith("CFG|")) {
    String field;
    if (!splitField(value, 1, field) || field.length() == 0 || field.length() >= (int)sizeof(deviceSettings.timezone)) return false;
    copyText(deviceSettings.timezone, sizeof(deviceSettings.timezone), field);
    splitField(value, 2, field); deviceSettings.brightness = constrain(field.toInt(), 0, 100);
    splitField(value, 3, field); deviceSettings.nightBrightness = constrain(field.toInt(), 0, 100);
    splitField(value, 4, field); deviceSettings.nightStart = constrain(field.toInt(), 0, 23);
    splitField(value, 5, field); deviceSettings.nightEnd = constrain(field.toInt(), 0, 23);
    splitField(value, 6, field); deviceSettings.latitude = field.toFloat();
    splitField(value, 7, field); deviceSettings.longitude = field.toFloat();
    // Optional field 8: 24-hour format (1=24h, 0=12h)
    if (splitField(value, 8, field) && field.length() > 0) {
      deviceSettings.hour24 = field.toInt() != 0 ? 1 : 0;
    }
    // Optional field 9: clock face index (0..FACE_COUNT-1)
    if (splitField(value, 9, field) && field.length() > 0) {
      deviceSettings.face = constrain(field.toInt(), 0, (int)(FACE_COUNT - 1));
    }
    // Optional field 10: screen-off during the deep-night window
    if (splitField(value, 10, field) && field.length() > 0) {
      deviceSettings.screenOff = field.toInt() != 0 ? 1 : 0;
    }
    if (splitField(value, 11, field) && field.length() > 0) {
      deviceSettings.screenOffStart = constrain(field.toInt(), 0, 23);
    }
    if (splitField(value, 12, field) && field.length() > 0) {
      deviceSettings.screenOffEnd = constrain(field.toInt(), 0, 23);
    }
    // Optional field 13: follow the ambient light sensor for brightness
    if (splitField(value, 13, field) && field.length() > 0) {
      deviceSettings.autoBright = field.toInt() != 0 ? 1 : 0;
    }
    // Optional field 14: dark theme when the room is dark
    if (splitField(value, 14, field) && field.length() > 0) {
      deviceSettings.lightDarkTheme = field.toInt() != 0 ? 1 : 0;
    }
    saveFeatureSettings();
    setenv("TZ", deviceSettings.timezone, 1); tzset();
    requestWeatherRefresh();
    response = "CFG_OK";
    return true;
  }

  // SCHED|slot|enabled|alarm|h|m|weekMask|noticeMask|title|description
  if (value.startsWith("SCHED|")) {
    String field;
    splitField(value, 1, field); int slot = field.toInt();
    if (slot < 0 || slot >= 5) return false;
    ClockSchedule &item = schedules[slot];
    splitField(value, 2, field); item.enabled = field.toInt() != 0;
    splitField(value, 3, field); item.alarm = field.toInt() != 0;
    splitField(value, 4, field); item.hour = constrain(field.toInt(), 0, 23);
    splitField(value, 5, field); item.minute = constrain(field.toInt(), 0, 59);
    splitField(value, 6, field); item.weekMask = constrain(field.toInt(), 0, 127);
    splitField(value, 7, field); item.noticeMask = constrain(field.toInt(), 0, 31);
    splitField(value, 8, field); copyText(item.title, sizeof(item.title), field);
    splitField(value, 9, field); copyText(item.description, sizeof(item.description), field);
    preferences.begin("clock-plan", false);
    char key[8]; snprintf(key, sizeof(key), "s%d", slot);
    // Cast uint8_t fields to int so String treats them as numbers, not chars.
    String raw = String(item.enabled ? 1 : 0) + "|" + (item.alarm ? 1 : 0) + "|" +
      (int)item.hour + "|" + (int)item.minute + "|" + (int)item.weekMask + "|" +
      (int)item.noticeMask + "|" + item.title + "|" + item.description;
    preferences.putString(key, raw); preferences.end();
    response = "SCHED_OK";
    return true;
  }
  return false;
}

// =========================================================================== //
// BLE GET response builders (called by Provisioning.cpp onWrite)
// =========================================================================== //

void buildCfgResponse(String &out) {
  out = "CFG_RSP|";
  out += deviceSettings.timezone;
  out += "|";
  out += String(deviceSettings.brightness);
  out += "|";
  out += String(deviceSettings.nightBrightness);
  out += "|";
  out += String(deviceSettings.nightStart);
  out += "|";
  out += String(deviceSettings.nightEnd);
  out += "|";
  out += String(deviceSettings.latitude, 4);
  out += "|";
  out += String(deviceSettings.longitude, 4);
  out += "|";
  out += String(deviceSettings.hour24);
  out += "|";
  out += String(deviceSettings.face);
  // Trailing 2026-09 additions (fields 10..14) — old apps ignore them.
  out += "|";
  out += String(deviceSettings.screenOff);
  out += "|";
  out += String(deviceSettings.screenOffStart);
  out += "|";
  out += String(deviceSettings.screenOffEnd);
  out += "|";
  out += String(deviceSettings.autoBright);
  out += "|";
  out += String(deviceSettings.lightDarkTheme);
}

void buildScheduleResponse() {
  if (provisioningWifiCharacteristic == nullptr) return;
  for (uint8_t i = 0; i < 5; ++i) {
    ClockSchedule &item = schedules[i];
    // Skip slots that were never configured.
    if (!item.enabled && item.weekMask == 0 && item.hour == 0 && item.minute == 0) continue;
    char buf[160];
    snprintf(buf, sizeof(buf), "SCHED|%d|%d|%d|%02d|%02d|%d|%d|%s|%s",
      i, item.enabled ? 1 : 0, item.alarm ? 1 : 0,
      item.hour, item.minute, item.weekMask, item.noticeMask,
      item.title, item.description);
    provisioningWifiCharacteristic->setValue(buf);
    provisioningWifiCharacteristic->notify();
    // Give the BLE stack time to flush each notification.
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  provisioningWifiCharacteristic->setValue("SCHED_END");
  provisioningWifiCharacteristic->notify();
}

void buildVerResponse(String &out) {
  out = "VER_RSP|";
  out += CLOCK_PROTOCOL_VERSION;
  out += "|";
  out += CLOCK_FIRMWARE_VERSION;
}
