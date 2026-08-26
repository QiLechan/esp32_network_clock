#include "ClockAppInternal.h"
#include <math.h>

// --- Settings buttons: 6 buttons in 3 rows of 2 ---

extern const TouchButton SETTINGS_BUTTONS[] = {
  {10,  108, 146, 34, "重新配网", ACTION_REPROVISION},
  {164, 108, 146, 34, "清除WiFi", ACTION_CLEAR_WIFI},
  {10,  148, 146, 34, "立即校时", ACTION_SYNC_TIME},
  {164, 148, 146, 34, "Web配置", ACTION_WEB_START},
  {10,  188, 146, 34, "触摸校准", ACTION_RECALIBRATE},
  {164, 188, 146, 34, "返回",     ACTION_BACK}
};
extern const uint8_t SETTINGS_BUTTON_COUNT = sizeof(SETTINGS_BUTTONS) / sizeof(SETTINGS_BUTTONS[0]);

static const char *const WEEKDAY_CN[] = {"日","一","二","三","四","五","六"};

// =========================================================================== //
// Static layout (frame + side panel — common to all faces)
// =========================================================================== //

void drawStaticLayout() {
  currentPage = PAGE_CLOCK;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);

  int16_t w = tft.width();
  int16_t h = tft.height();
  int16_t footerH = 36;
  int16_t scheduleW = 70;
  int16_t footerY = h - footerH;
  int16_t scheduleX = w - scheduleW;
  int16_t footerSplit1 = 84;
  int16_t footerSplit2 = 190;

  drawThickHLine(0, footerY, w, UI_FG);
  drawThickVLine(scheduleX, 0, h, UI_FG);
  drawThickVLine(footerSplit1, footerY, footerH, UI_FG);
  drawThickVLine(footerSplit2, footerY, footerH, UI_FG);

  drawTextUTF8(8, 24, UI_FG, "当前时间");
  drawTextUTF8(scheduleX + 22, 24, UI_FG, "信息");
  drawTextUTF8(scheduleX + 26, footerY + 23, UI_FG, "设置");

  drawFeaturePanels(true);
}

// =========================================================================== //
// Feature panels (weather + schedule in the side column)
// =========================================================================== //

void drawFeaturePanels(bool force) {
  static char oldWeather[32] = "";
  static char oldDetail[24] = "";
  static char oldSchedule[40] = "";

  if (currentPage != PAGE_CLOCK) return;
  if (!force && strcmp(oldWeather, weatherText) == 0 &&
      strcmp(oldDetail, weatherDetail) == 0 &&
      strcmp(oldSchedule, nextScheduleText) == 0) return;

  strncpy(oldWeather, weatherText, sizeof(oldWeather) - 1); oldWeather[sizeof(oldWeather) - 1] = '\0';
  strncpy(oldDetail, weatherDetail, sizeof(oldDetail) - 1); oldDetail[sizeof(oldDetail) - 1] = '\0';
  strncpy(oldSchedule, nextScheduleText, sizeof(oldSchedule) - 1); oldSchedule[sizeof(oldSchedule) - 1] = '\0';

  int16_t x = tft.width() - 68;
  tft.fillRect(x, 34, 66, 170, UI_BG);

  // Weather: split "晴 28°C" into name + temp
  String weather(weatherText);
  int ws = weather.indexOf(' ');
  if (ws > 0) {
    drawTextUTF8(x + 3, 52, UI_FG, weather.substring(0, ws).c_str());
    drawTextUTF8(x + 3, 70, UI_FG, weather.substring(ws + 1).c_str());
  } else {
    drawTextUTF8(x + 3, 52, UI_FG, weatherText);
  }
  // Hi/Lo detail
  if (weatherDetail[0] != '\0') {
    drawTextUTF8(x + 3, 90, ILI9341_DARKGREY, weatherDetail);
  }

  // Next schedule
  drawTextUTF8(x + 3, 112, ILI9341_DARKGREY, "下一项");
  String schedule(nextScheduleText);
  int ss = schedule.indexOf(' ');
  if (ss > 0) {
    drawTextUTF8(x + 3, 132, UI_FG, schedule.substring(0, ss).c_str());
    drawTextUTF8(x + 3, 152, UI_FG, schedule.substring(ss + 1).c_str());
  } else {
    drawTextUTF8(x + 3, 132, UI_FG, nextScheduleText);
  }
}

// =========================================================================== //
// Settings page
// =========================================================================== //

void drawSettingsPage(bool force) {
  currentPage = PAGE_SETTINGS;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);

  int16_t w = tft.width();
  drawThickHLine(0, 32, w, UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "设置");

  drawSettingsInfoRows(force);
  for (uint8_t i = 0; i < SETTINGS_BUTTON_COUNT; i++) {
    drawButton(SETTINGS_BUTTONS[i]);
  }
}

void drawSettingsInfoRows(bool force) {
  static char lastWifiLine[48] = "";
  static char lastSsidLine[48] = "";
  static char lastIpLine[48] = "";

  String wifiLine = "WiFi: ";
  wifiLine += (WiFi.status() == WL_CONNECTED) ? "已连接" : "未连接";
  if (lastStatusText[0] != '\0') {
    wifiLine += " / ";
    wifiLine += lastStatusText;
  }

  String ssidLine = "SSID: ";
  if (WiFi.status() == WL_CONNECTED) {
    ssidLine += WiFi.SSID();
  } else {
    ssidLine += "无";
  }

  String ipLine = "IP: ";
  if (WiFi.status() == WL_CONNECTED) {
    ipLine += WiFi.localIP().toString();
    ipLine += "  ";
    ipLine += (clockState == TIME_READY) ? "已同步" : (clockState == SYNCING_TIME ? "同步中" : "等待");
  } else {
    ipLine += "-";
  }

  if (force ||
      strcmp(wifiLine.c_str(), lastWifiLine) != 0 ||
      strcmp(ssidLine.c_str(), lastSsidLine) != 0 ||
      strcmp(ipLine.c_str(), lastIpLine) != 0) {
    strncpy(lastWifiLine, wifiLine.c_str(), sizeof(lastWifiLine) - 1); lastWifiLine[sizeof(lastWifiLine) - 1] = '\0';
    strncpy(lastSsidLine, ssidLine.c_str(), sizeof(lastSsidLine) - 1); lastSsidLine[sizeof(lastSsidLine) - 1] = '\0';
    strncpy(lastIpLine, ipLine.c_str(), sizeof(lastIpLine) - 1);   lastIpLine[sizeof(lastIpLine) - 1] = '\0';

    tft.fillRect(8, 38, tft.width() - 16, 66, UI_BG);
    drawTextUTF8(12, 56, UI_FG, lastWifiLine);
    drawTextUTF8(12, 76, UI_FG, lastSsidLine);
    drawTextUTF8(12, 96, UI_FG, lastIpLine);
  }
}

// =========================================================================== //
// Button drawing
// =========================================================================== //

void drawButton(const TouchButton &button) {
  drawThickRect(button.x, button.y, button.w, button.h, UI_FG);
  // Vertically center the 12px font text in the button
  drawTextUTF8(button.x + 34, button.y + button.h / 2 + 6, UI_FG, button.label);
}

// =========================================================================== //
// Clock drawing — dispatches to face-specific renderers
// =========================================================================== //

// Forward declarations for face renderers (defined below).
void drawClockMinimal(struct tm &t, bool force);
void drawClockLarge(struct tm &t, bool force);
void drawClockAnalog(struct tm &t, bool force);

void drawClock(bool force) {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    drawStatus("等时间");
    return;
  }

  switch (deviceSettings.face) {
    case FACE_LARGE:  drawClockLarge(timeInfo, force); break;
    case FACE_ANALOG: drawClockAnalog(timeInfo, force); break;
    default:          drawClockMinimal(timeInfo, force); break;
  }
}

// --- Helper: format a date+weekday+lunar row ---

static void drawDateLunar(struct tm &t, int16_t y, bool force) {
  char dateText[24];
  strftime(dateText, sizeof(dateText), "%Y-%m-%d", &t);
  if (!force && strcmp(dateText, lastDateText) == 0) return;
  strcpy(lastDateText, dateText);

  tft.fillRect(6, y, 242, 24, UI_BG);
  // Date
  tft.setTextColor(UI_FG, UI_BG);
  tft.setTextSize(2);
  tft.setCursor(8, y + 2);
  tft.print(dateText);

  // Weekday
  char weekdayText[12];
  snprintf(weekdayText, sizeof(weekdayText), "星期%s", WEEKDAY_CN[t.tm_wday]);
  drawTextUTF8(150, y + 12, UI_FG, weekdayText);

  // Lunar
  LunarDate lunar;
  if (solarToLunar(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, lunar)) {
    char lunarBuf[20];
    lunarMonthDayText(lunar, lunarBuf, sizeof(lunarBuf));

    char yearBuf[16];
    lunarYearName(lunar.year, yearBuf, sizeof(yearBuf));

    char lunarLine[48];
    snprintf(lunarLine, sizeof(lunarLine), "%s %s", yearBuf, lunarBuf);
    drawTextUTF8(8, y + 22, ILI9341_DARKGREY, lunarLine);

    const char *fest = lunarFestival(lunar);
    if (fest) {
      drawTextUTF8(160, y + 22, ILI9341_RED, fest);
    }
  }
}

// --- Face 0: Minimal (time + date + weekday + lunar) ---

void drawClockMinimal(struct tm &t, bool force) {
  char timeKey[12];
  strftime(timeKey, sizeof(timeKey), "%H%M%S", &t);
  if (!force && strcmp(timeKey, lastTimeText) == 0) return;
  strcpy(lastTimeText, timeKey);

  int displayHour = t.tm_hour;
  char ampm = 0;
  if (!deviceSettings.hour24) {
    ampm = (t.tm_hour < 12) ? 'A' : 'P';
    displayHour = t.tm_hour % 12;
    if (displayHour == 0) displayHour = 12;
  }

  char timeText[16];
  if (deviceSettings.hour24)
    snprintf(timeText, sizeof(timeText), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  else
    snprintf(timeText, sizeof(timeText), "%d:%02d:%02d", displayHour, t.tm_min, t.tm_sec);

  // Draw time
  tft.fillRect(6, 36, 242, 62, UI_BG);
  tft.setTextColor(UI_FG, UI_BG);
  tft.setTextSize(5);
  tft.setCursor(8, 46);
  tft.print(timeText);

  if (ampm) {
    tft.setTextSize(2);
    tft.setCursor(232, 56);
    tft.print(ampm);
    tft.print('M');
  }

  drawDateLunar(t, 150, force);
}

// --- Face 1: Large (big HH:MM, compact info) ---

void drawClockLarge(struct tm &t, bool force) {
  // Only redraw when the minute changes
  char timeKey[12];
  strftime(timeKey, sizeof(timeKey), "%H%M", &t);
  if (!force && strcmp(timeKey, lastTimeText) == 0) {
    // Still check date change
    drawDateLunar(t, 180, force);
    return;
  }
  strcpy(lastTimeText, timeKey);

  int displayHour = t.tm_hour;
  char ampm = 0;
  if (!deviceSettings.hour24) {
    ampm = (t.tm_hour < 12) ? 'A' : 'P';
    displayHour = t.tm_hour % 12;
    if (displayHour == 0) displayHour = 12;
  }

  char timeText[16];
  if (deviceSettings.hour24)
    snprintf(timeText, sizeof(timeText), "%02d:%02d", t.tm_hour, t.tm_min);
  else
    snprintf(timeText, sizeof(timeText), "%d:%02d", displayHour, t.tm_min);

  // Clear main area
  tft.fillRect(0, 34, 250, 130, UI_BG);

  // Draw big time — size 7 for 24h, size 6 for 12h (leaves room for AM/PM)
  uint8_t ts = deviceSettings.hour24 ? 7 : 6;
  tft.setTextColor(UI_FG, UI_BG);
  tft.setTextSize(ts);
  tft.setCursor(20, 55);
  tft.print(timeText);

  if (ampm) {
    int16_t ampmX = 20 + 5 * (ts * 6) + 8;
    tft.setTextSize(3);
    tft.setCursor(ampmX, 65);
    tft.print(ampm);
    tft.print('M');
  }

  drawDateLunar(t, 160, force);
}

// --- Face 2: Analog (clock face with hands) ---

void drawClockAnalog(struct tm &t, bool force) {
  char timeKey[12];
  strftime(timeKey, sizeof(timeKey), "%H%M%S", &t);
  if (!force && strcmp(timeKey, lastTimeText) == 0) return;
  strcpy(lastTimeText, timeKey);

  int16_t cx = 120, cy = 92, r = 58;

  // Clear clock area
  tft.fillRect(0, 34, 250, 122, UI_BG);

  // Draw circle (2px thick)
  tft.drawCircle(cx, cy, r, UI_FG);
  tft.drawCircle(cx, cy, r - 1, UI_FG);

  // Hour markers (12 ticks)
  for (int i = 0; i < 12; i++) {
    float a = (i * 30 - 90) * PI / 180.0f;
    int16_t x1 = cx + (int16_t)((r - 10) * cosf(a));
    int16_t y1 = cy + (int16_t)((r - 10) * sinf(a));
    int16_t x2 = cx + (int16_t)((r - 2) * cosf(a));
    int16_t y2 = cy + (int16_t)((r - 2) * sinf(a));
    tft.drawLine(x1, y1, x2, y2, UI_FG);
  }

  // Hour hand (50% of radius)
  float ha = ((t.tm_hour % 12) * 30.0f + t.tm_min * 0.5f - 90) * PI / 180.0f;
  int16_t hx = cx + (int16_t)(r * 0.50f * cosf(ha));
  int16_t hy = cy + (int16_t)(r * 0.50f * sinf(ha));
  tft.drawLine(cx, cy, hx, hy, UI_FG);

  // Minute hand (75% of radius)
  float ma = (t.tm_min * 6.0f + t.tm_sec * 0.1f - 90) * PI / 180.0f;
  int16_t mx = cx + (int16_t)(r * 0.75f * cosf(ma));
  int16_t my = cy + (int16_t)(r * 0.75f * sinf(ma));
  tft.drawLine(cx, cy, mx, my, UI_FG);

  // Second hand (85% of radius, red)
  float sa = (t.tm_sec * 6.0f - 90) * PI / 180.0f;
  int16_t sx = cx + (int16_t)(r * 0.85f * cosf(sa));
  int16_t sy = cy + (int16_t)(r * 0.85f * sinf(sa));
  tft.drawLine(cx, cy, sx, sy, ILI9341_RED);

  // Center dot
  tft.fillCircle(cx, cy, 3, UI_FG);

  // Digital time + date below the dial
  int displayHour = t.tm_hour;
  char ampm = 0;
  if (!deviceSettings.hour24) {
    ampm = (t.tm_hour < 12) ? 'A' : 'P';
    displayHour = t.tm_hour % 12;
    if (displayHour == 0) displayHour = 12;
  }

  char timeText[16];
  if (deviceSettings.hour24)
    snprintf(timeText, sizeof(timeText), "%02d:%02d", t.tm_hour, t.tm_min);
  else
    snprintf(timeText, sizeof(timeText), "%d:%02d %cM", displayHour, t.tm_min, ampm);

  tft.fillRect(0, 158, 250, 20, UI_BG);
  tft.setTextColor(UI_FG, UI_BG);
  tft.setTextSize(2);
  tft.setCursor(88, 161);
  tft.print(timeText);

  drawDateLunar(t, 180, force);
}

// =========================================================================== //
// Status display
// =========================================================================== //

void drawStatus(const char *status) {
  if (strcmp(status, lastStatusText) == 0) return;

  strncpy(lastStatusText, status, sizeof(lastStatusText) - 1);
  lastStatusText[sizeof(lastStatusText) - 1] = '\0';

  if (currentPage == PAGE_SETTINGS) {
    drawSettingsInfoRows(true);
    Serial.println(status);
    return;
  }

  int16_t footerY = tft.height() - 36;
  tft.fillRect(2, footerY + UI_LINE, 80, 36 - UI_LINE * 2, UI_BG);
  drawTextUTF8(6, footerY + 23, UI_FG, status);

  Serial.println(status);
}

// =========================================================================== //
// Text rendering helpers
// =========================================================================== //

void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text) {
  u8g2Fonts.setFont(u8g2_font_wqy12_t_gb2312a);
  u8g2Fonts.setForegroundColor(color);
  u8g2Fonts.setBackgroundColor(UI_BG);
  u8g2Fonts.drawUTF8(x, y, text);
}

void drawTitleUTF8(int16_t x, int16_t y, uint16_t color, const char *text) {
  u8g2Fonts.setFont(u8g2_font_wqy16_t_gb2312a);
  u8g2Fonts.setForegroundColor(color);
  u8g2Fonts.setBackgroundColor(UI_BG);
  u8g2Fonts.drawUTF8(x, y, text);
}

void drawThickRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  for (uint8_t i = 0; i < UI_LINE; i++) {
    tft.drawRect(x + i, y + i, w - i * 2, h - i * 2, color);
  }
}

void drawThickHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  tft.fillRect(x, y - UI_LINE / 2, w, UI_LINE, color);
}

void drawThickVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  tft.fillRect(x - UI_LINE / 2, y, UI_LINE, h, color);
}

// =========================================================================== //
// Status queue (thread-safe)
// =========================================================================== //

void queueStatus(const char *status) {
  portENTER_CRITICAL(&statusMux);
  strncpy(pendingStatusText, status, sizeof(pendingStatusText) - 1);
  pendingStatusText[sizeof(pendingStatusText) - 1] = '\0';
  pendingStatus = true;
  portEXIT_CRITICAL(&statusMux);
}

void flushStatus() {
  char status[48];
  bool shouldDraw = false;

  portENTER_CRITICAL(&statusMux);
  if (pendingStatus) {
    strncpy(status, pendingStatusText, sizeof(status) - 1);
    status[sizeof(status) - 1] = '\0';
    pendingStatus = false;
    shouldDraw = true;
  }
  portEXIT_CRITICAL(&statusMux);

  if (shouldDraw) drawStatus(status);
}

// =========================================================================== //
// Page navigation
// =========================================================================== //

void showSettingsPage() {
  lastSettingsRefresh = 0;
  drawSettingsPage(true);
}

void showClockPage() {
  char statusCopy[sizeof(lastStatusText)];
  strncpy(statusCopy, lastStatusText, sizeof(statusCopy) - 1);
  statusCopy[sizeof(statusCopy) - 1] = '\0';

  lastTimeText[0] = '\0';
  lastDateText[0] = '\0';
  lastStatusText[0] = '\0';
  drawStaticLayout();
  drawStatus(statusCopy);
  if (clockState == TIME_READY) drawClock(true);
}

void showWebModePage() {
  currentPage = PAGE_WEB;
  drawWebModePage();
}

void drawWebModePage() {
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);

  drawThickHLine(0, 32, tft.width(), UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "Web 配置");

  int16_t y = 52;
  drawTextUTF8(10, y, UI_FG, "浏览器访问以下地址:");
  y += 24;

  if (webMode == WEB_STA && WiFi.status() == WL_CONNECTED) {
    String url = "http://";
    url += WiFi.localIP().toString();
    drawTextUTF8(10, y, UI_FG, url.c_str());
    y += 20;
    drawTextUTF8(10, y, ILI9341_DARKGREY, "或 http://clock.local");
    y += 24;
  } else if (webMode == WEB_AP) {
    drawTextUTF8(10, y, UI_FG, "http://192.168.4.1");
    y += 20;
    drawTextUTF8(10, y, ILI9341_DARKGREY, "连接 WiFi: ESP32_Clock");
    y += 24;
  } else {
    drawTextUTF8(10, y, ILI9341_RED, "未启动");
    y += 24;
  }

  drawTextUTF8(10, y, UI_FG, "可配置 WiFi / 查看设置");
  y += 20;
  drawTextUTF8(10, y, UI_FG, "可固件 OTA 升级");
  y += 30;

  // Back button
  drawThickRect(10, tft.height() - 44, 146, 34, UI_FG);
  drawTextUTF8(44, tft.height() - 22, UI_FG, "返回");
}

// =========================================================================== //
// Settings actions
// =========================================================================== //

void handleSettingsAction(ButtonAction action) {
  switch (action) {
    case ACTION_REPROVISION:
      startProvisioning();
      drawSettingsInfoRows(true);
      break;

    case ACTION_CLEAR_WIFI:
      clearSavedWifiAndProvision();
      break;

    case ACTION_SYNC_TIME:
      if (WiFi.status() == WL_CONNECTED) {
        startTimeSync();
      } else {
        drawStatus("未联网");
      }
      drawSettingsInfoRows(true);
      break;

    case ACTION_WEB_START:
      startWebMode();
      showWebModePage();
      break;

    case ACTION_RECALIBRATE:
      activeTouchTransform = -1;
      saveTouchCalibration(-1);
      drawStatus("请重新触摸");
      drawSettingsInfoRows(true);
      break;

    case ACTION_BACK:
      showClockPage();
      break;
  }
}
