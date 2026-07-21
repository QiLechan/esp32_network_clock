#include "ClockAppInternal.h"

ClockSettings deviceSettings = {"CST-8", 100, 12, 22, 7, 31.2304f, 121.4737f};
ClockSchedule schedules[5] = {};
char weatherText[32] = "天气等待更新";
char nextScheduleText[40] = "暂无日程";

static unsigned long lastWeatherUpdate = 0;
static int lastBrightness = -1;
static int lastAlertMinute = -1;

static void copyText(char *target, size_t size, const String &value) {
  strncpy(target, value.c_str(), size - 1);
  target[size - 1] = '\0';
}

void loadFeatureSettings() {
  preferences.begin("clock-cfg", true);
  copyText(deviceSettings.timezone, sizeof(deviceSettings.timezone), preferences.getString("tz", "CST-8"));
  deviceSettings.brightness = preferences.getUChar("bright", 100);
  deviceSettings.nightBrightness = preferences.getUChar("night", 12);
  deviceSettings.nightStart = preferences.getUChar("night-s", 22);
  deviceSettings.nightEnd = preferences.getUChar("night-e", 7);
  deviceSettings.latitude = preferences.getFloat("lat", 31.2304f);
  deviceSettings.longitude = preferences.getFloat("lon", 121.4737f);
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
  preferences.end();
}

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

static bool isNightHour(uint8_t hour) {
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

void updateWeather() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (lastWeatherUpdate != 0 && millis() - lastWeatherUpdate < 30UL * 60UL * 1000UL) return;
  lastWeatherUpdate = millis();
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(deviceSettings.latitude, 4) +
    "&longitude=" + String(deviceSettings.longitude, 4) + "&current=temperature_2m,weather_code&timezone=auto";
  HTTPClient http;
  http.setTimeout(6000);
  if (!http.begin(url)) return;
  int status = http.GET();
  if (status == HTTP_CODE_OK) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
      float temperature = doc["current"]["temperature_2m"] | 0.0f;
      int code = doc["current"]["weather_code"] | -1;
      snprintf(weatherText, sizeof(weatherText), "%s %.0f°C", weatherName(code), temperature);
    }
  }
  http.end();
}

void updateScheduleState() {
  struct tm now;
  if (!getLocalTime(&now, 5)) return;
  int weekdayBit = 1 << now.tm_wday;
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
    saveFeatureSettings();
    setenv("TZ", deviceSettings.timezone, 1); tzset();
    lastWeatherUpdate = 0;
    response = "CFG_OK";
    return true;
  }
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
    String raw = String(item.enabled ? 1 : 0) + "|" + (item.alarm ? 1 : 0) + "|" + item.hour + "|" + item.minute + "|" + item.weekMask + "|" + item.noticeMask + "|" + item.title + "|" + item.description;
    preferences.putString(key, raw); preferences.end();
    response = "SCHED_OK";
    return true;
  }
  return false;
}
