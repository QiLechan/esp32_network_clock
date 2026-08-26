#include "ClockAppInternal.h"

// --- Globals required by the header but not owned by ClockApp.cpp ---

WebModeState webMode = WEB_OFF;
bool uiDark = false;
unsigned long lastThemeCheck = 0;
TaskHandle_t weatherTaskHandle = nullptr;

ClockSettings deviceSettings = {"CST-8", 100, 12, 22, 7, 31.2304f, 121.4737f, 1, FACE_MINIMAL};
ClockSchedule schedules[5] = {};
char weatherText[32] = "天气等待更新";
char weatherDetail[24] = "";
char nextScheduleText[40] = "暂无日程";

static int lastBrightness = -1;
static int lastAlertMinute = -1;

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

void updateBrightness() {
#if TFT_BACKLIGHT_PIN >= 0
  struct tm now;
  uint8_t percent = deviceSettings.brightness;
  if (getLocalTime(&now, 5) && isNightHour(now.tm_hour)) percent = deviceSettings.nightBrightness;
  int duty = map(constrain(percent, 0, 100), 0, 100, 0, 255);
  if (duty != lastBrightness) {
    lastBrightness = duty;
    analogWrite(TFT_BACKLIGHT_PIN, duty);
  }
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

static bool fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(deviceSettings.latitude, 4) +
    "&longitude=" + String(deviceSettings.longitude, 4) +
    "&current=temperature_2m,weather_code"
    "&daily=temperature_2m_max,temperature_2m_min"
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
      ok = true;
    }
  }
  http.end();
  return ok;
}

static void weatherTaskLoop(void *param) {
  (void)param;
  for (;;) {
    bool ok = fetchWeather();
    // 30 min on success, 60 sec on failure, or wake early on notify.
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ok ? 30UL * 60UL * 1000UL : 60UL * 1000UL));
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
