#include "ClockAppInternal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// --- Settings buttons: 8 buttons in 4 rows of 2 ---

extern const TouchButton SETTINGS_BUTTONS[] = {
  {10,  106, 146, 28, "重新配网", ACTION_REPROVISION},
  {164, 106, 146, 28, "清除WiFi", ACTION_CLEAR_WIFI},
  {10,  140, 146, 28, "立即校时", ACTION_SYNC_TIME},
  {164, 140, 146, 28, "调整时间", ACTION_TIME_SET},
  {10,  174, 146, 28, "Web配置",  ACTION_WEB_START},
  {164, 174, 146, 28, "系统状态", ACTION_STATUS},
  {10,  208, 146, 28, "触摸校准", ACTION_RECALIBRATE},
  {164, 208, 146, 28, "返回",     ACTION_BACK}
};
extern const uint8_t SETTINGS_BUTTON_COUNT = sizeof(SETTINGS_BUTTONS) / sizeof(SETTINGS_BUTTONS[0]);

// Footer strip on the clock page — the month calendar opens from here.
// The label is painted by drawStaticLayout(), this array is for hit testing.
extern const TouchButton CLOCK_FOOTER_BUTTONS[] = {
  {84, 204, 106, 36, "月历", ACTION_CAL_OPEN}
};
extern const uint8_t CLOCK_FOOTER_BUTTON_COUNT = sizeof(CLOCK_FOOTER_BUTTONS) / sizeof(CLOCK_FOOTER_BUTTONS[0]);

// Month calendar: prev / next in the header, back in the bottom-right corner.
extern const TouchButton CALENDAR_BUTTONS[] = {
  {186, 4,   58, 26, "上月", ACTION_CAL_PREV},
  {250, 4,   64, 26, "下月", ACTION_CAL_NEXT},
  {250, 206, 66, 30, "返回", ACTION_BACK}
};
extern const uint8_t CALENDAR_BUTTON_COUNT = sizeof(CALENDAR_BUTTONS) / sizeof(CALENDAR_BUTTONS[0]);

// Manual time page: 4 columns x 3 rows.
extern const TouchButton TIME_SET_BUTTONS[] = {
  {10,  130, 74, 32, "年-", TS_YEAR_DOWN},
  {86,  130, 74, 32, "年+", TS_YEAR_UP},
  {162, 130, 74, 32, "月-", TS_MONTH_DOWN},
  {238, 130, 74, 32, "月+", TS_MONTH_UP},
  {10,  168, 74, 32, "日-", TS_DAY_DOWN},
  {86,  168, 74, 32, "日+", TS_DAY_UP},
  {162, 168, 74, 32, "时-", TS_HOUR_DOWN},
  {238, 168, 74, 32, "时+", TS_HOUR_UP},
  {10,  206, 74, 32, "分-", TS_MIN_DOWN},
  {86,  206, 74, 32, "分+", TS_MIN_UP},
  {162, 206, 74, 32, "保存", TS_SAVE},
  {238, 206, 74, 32, "返回", ACTION_BACK}
};
extern const uint8_t TIME_SET_BUTTON_COUNT = sizeof(TIME_SET_BUTTONS) / sizeof(TIME_SET_BUTTONS[0]);

// Calendar grid geometry (mirrored by calendarTapAt()).
static const int16_t CAL_GRID_X = 2;
static const int16_t CAL_GRID_Y = 60;
static const int16_t CAL_CELL_W = 45;
static const int16_t CAL_CELL_H = 24;
static const int16_t CAL_COLS = 7;
static const int16_t CAL_ROWS = 6;

// Calendar view state.
static int16_t calYear = 0;
static int16_t calMonth = 0;       // 1..12
static int16_t calSelectedDay = 0;
static bool calendarReady = false;

// Manual-time draft.
static struct tm timeSetDraft;

// --- Local helpers (defined near their use, declared here for ordering) ---
static int16_t utf8PixelWidth(const char *text);
static void copyTruncatedUTF8(char *out, size_t outSize, const char *src, uint8_t maxPixels);
static int16_t daysInMonth(int16_t year, int16_t month);
static int16_t firstWeekdayOfMonth(int16_t year, int16_t month);
static bool scheduleOnWeekday(int16_t weekday);
static void normalizeTimeDraft();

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

  // Footer tap zones: label only, the zone itself is hit-tested (no box).
  for (uint8_t i = 0; i < CLOCK_FOOTER_BUTTON_COUNT; i++) {
    const TouchButton &b = CLOCK_FOOTER_BUTTONS[i];
    drawTextUTF8(b.x + (b.w - utf8PixelWidth(b.label)) / 2, b.y + 23, UI_FG, b.label);
  }

  drawFeaturePanels(true);
}

// =========================================================================== //
// Feature panels (weather + schedule in the side column)
// =========================================================================== //

void drawFeaturePanels(bool force) {
  static char oldSignature[160] = "";

  if (currentPage != PAGE_CLOCK) return;

  // A single signature for the whole column keeps the caching simple.
  String sig = String(weatherText);
  sig += '|'; sig += weatherDetail;
  sig += '|'; sig += airText;
  sig += '|'; sig += uvText;
  sig += '|'; sig += sunText;
  sig += '|'; sig += envSensorLine();
  sig += '|'; sig += nextScheduleText;

  if (!force && strcmp(oldSignature, sig.c_str()) == 0) return;
  strncpy(oldSignature, sig.c_str(), sizeof(oldSignature) - 1);
  oldSignature[sizeof(oldSignature) - 1] = '\0';

  int16_t x = tft.width() - 68;  // 252
  int16_t tx = x + 3;            // 255
  tft.fillRect(x, 34, 68, 170, UI_BG);

  // Weather: "晴 28°C" is shown as name + temperature on two lines.
  String weather(weatherText);
  int ws = weather.indexOf(' ');
  if (ws > 0) {
    drawTextUTF8(tx, 46, UI_FG, weather.substring(0, ws).c_str());
    drawTextUTF8(tx, 63, UI_FG, weather.substring(ws + 1).c_str());
  } else {
    drawTextUTF8(tx, 46, UI_FG, weatherText);
  }

  if (weatherDetail[0] != '\0') drawTextUTF8(tx, 80, ILI9341_DARKGREY, weatherDetail);
  drawTextUTF8(tx, 97, ILI9341_DARKGREY, airText[0] ? airText : "空气 --");
  if (uvText[0] != '\0') drawTextUTF8(tx, 114, ILI9341_DARKGREY, uvText);
  if (sunText[0] != '\0') drawTextUTF8(tx, 131, ILI9341_DARKGREY, sunText);

  // Indoor temperature + humidity (DHT, optional).
  if (envSensorConfigured()) {
    String indoor = "室内";
    indoor += envSensorLine();
    drawTextUTF8(tx, 148, ILI9341_DARKGREY, indoor.c_str());
  } else {
    drawTextUTF8(tx, 148, ILI9341_DARKGREY, "室内 未接");
  }

  // Next schedule: time on its own line, title truncated to the column width.
  drawTextUTF8(tx, 165, ILI9341_DARKGREY, "下一项");
  String schedule(nextScheduleText);
  int ss = schedule.indexOf(' ');
  if (ss > 0) {
    char titleBuf[24];
    copyTruncatedUTF8(titleBuf, sizeof(titleBuf), schedule.substring(ss + 1).c_str(), 60);
    char lineBuf[32];
    snprintf(lineBuf, sizeof(lineBuf), "%.5s %s", schedule.substring(0, ss).c_str(), titleBuf);
    drawTextUTF8(tx, 182, UI_FG, lineBuf);
  } else {
    drawTextUTF8(tx, 182, UI_FG, nextScheduleText);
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
  // Center the label horizontally and sit it on the vertical middle.
  int16_t tx = button.x + (button.w - utf8PixelWidth(button.label)) / 2;
  drawTextUTF8(tx, button.y + button.h / 2 + 6, UI_FG, button.label);
}

// =========================================================================== //
// Clock drawing — dispatches to face-specific renderers
// =========================================================================== //

// Forward declarations for face renderers (defined below).
void drawClockMinimal(struct tm &t, bool force);
void drawClockLarge(struct tm &t, bool force);
void drawClockAnalog(struct tm &t, bool force);

// Set while the "waiting for the network" hint occupies the clock pane; the
// first real time clears it so it cannot linger under a drawn face.
static bool clockPlaceholderVisible = false;

void drawClockPlaceholder(const char *text) {
  // Only the main clock pane (below the header rule, above the date row): the
  // side panel and footer keep whatever drawStaticLayout()/drawStatus() drew.
  tft.fillRect(0, 34, 250, 116, UI_BG);

  int16_t width = utf8PixelWidth(text);
  int16_t x = (250 - width) / 2;
  if (x < 6) x = 6;
  drawTextUTF8(x, 100, UI_FG, text);
  clockPlaceholderVisible = true;
}

void drawClock(bool force) {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    drawStatus("等时间");
    return;
  }

  if (clockPlaceholderVisible) {
    tft.fillRect(0, 34, 250, 116, UI_BG);
    clockPlaceholderVisible = false;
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

// Rough advance width of the 12px CJK font: half-width for ASCII, 12 for CJK.
static int16_t utf8PixelWidth(const char *text) {
  int16_t w = 0;
  for (const unsigned char *p = (const unsigned char *)text; p && *p; ) {
    if (*p < 0x80) {
      w += 6;
      p += 1;
    } else {
      w += 12;
      p += 3;
    }
  }
  return w;
}

// Copy at most maxPixels worth of characters, never splitting a UTF-8 sequence.
static void copyTruncatedUTF8(char *out, size_t outSize, const char *src, uint8_t maxPixels) {
  size_t o = 0;
  int16_t w = 0;
  for (const unsigned char *p = (const unsigned char *)src; p && *p && o + 4 < outSize; ) {
    uint8_t len = (*p < 0x80) ? 1 : 3;
    int16_t cw = (*p < 0x80) ? 6 : 12;
    if (w + cw > maxPixels) break;
    for (uint8_t i = 0; i < len && p[i] != 0; ++i) out[o++] = (char)p[i];
    w += cw;
    p += len;
  }
  out[o] = '\0';
}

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
  if (clockState == TIME_READY) {
    drawClock(true);
  } else {
    drawClockPlaceholder("正在联网同步时间...");
  }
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

    case ACTION_TIME_SET:
      showTimeSetPage();
      break;

    case ACTION_STATUS:
      showStatusPage();
      break;

    case ACTION_CAL_OPEN:
      showCalendarPage();
      break;

    case ACTION_BACK:
      showClockPage();
      break;
  }
}

// =========================================================================== //
// Month calendar page
// =========================================================================== //

static int16_t daysInMonth(int16_t year, int16_t month) {
  static const uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 30;
  if (month == 2) {
    bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
    return leap ? 29 : 28;
  }
  return DAYS[month - 1];
}

// Weekday of the 1st of the month (0 = Sunday).
static int16_t firstWeekdayOfMonth(int16_t year, int16_t month) {
  struct tm t = {};
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = 1;
  t.tm_hour = 12;  // noon avoids DST edge cases
  t.tm_isdst = -1;
  if (mktime(&t) == (time_t)-1) return 0;
  return (int16_t)t.tm_wday;
}

// Any enabled schedule set for that weekday? (weekMask bit 0 = Sunday)
static bool scheduleOnWeekday(int16_t weekday) {
  for (uint8_t i = 0; i < 5; i++) {
    if (schedules[i].enabled && (schedules[i].weekMask & (1 << weekday))) return true;
  }
  return false;
}

void showCalendarPage() {
  struct tm now;
  if (getLocalTime(&now, 50)) {
    calYear = now.tm_year + 1900;
    calMonth = now.tm_mon + 1;
    calSelectedDay = now.tm_mday;
    calendarReady = true;
  } else {
    calendarReady = false;
  }
  drawCalendarPage(true);
}

void drawCalendarPage(bool force) {
  static int16_t lastYear = -1;
  static int16_t lastMonth = -1;
  static int16_t lastSel = -1;
  if (!force && lastYear == calYear && lastMonth == calMonth && lastSel == calSelectedDay) return;
  lastYear = calYear;
  lastMonth = calMonth;
  lastSel = calSelectedDay;

  currentPage = PAGE_CALENDAR;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);
  drawThickHLine(0, 32, tft.width(), UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "月历");
  for (uint8_t i = 0; i < CALENDAR_BUTTON_COUNT; i++) drawButton(CALENDAR_BUTTONS[i]);

  if (!calendarReady) {
    drawTextUTF8(10, 80, ILI9341_RED, "等待时间同步");
    return;
  }

  char monthText[24];
  snprintf(monthText, sizeof(monthText), "%d年%d月", calYear, calMonth);
  drawTitleUTF8(96, 23, UI_FG, monthText);

  // Weekday header
  for (int16_t c = 0; c < CAL_COLS; c++) {
    drawTextUTF8(CAL_GRID_X + c * CAL_CELL_W + 17, CAL_GRID_Y - 8, UI_FG, WEEKDAY_CN[c]);
  }

  // Day grid
  int16_t startWeekday = firstWeekdayOfMonth(calYear, calMonth);
  int16_t total = daysInMonth(calYear, calMonth);

  struct tm now;
  bool haveNow = getLocalTime(&now, 20);
  int16_t todayYear = haveNow ? now.tm_year + 1900 : 0;
  int16_t todayMonth = haveNow ? now.tm_mon + 1 : 0;
  int16_t todayDay = haveNow ? now.tm_mday : 0;

  for (int16_t cell = 0; cell < CAL_COLS * CAL_ROWS; cell++) {
    int16_t day = cell - startWeekday + 1;
    if (day < 1 || day > total) continue;

    int16_t col = cell % CAL_COLS;
    int16_t row = cell / CAL_COLS;
    int16_t cx = CAL_GRID_X + col * CAL_CELL_W;
    int16_t cy = CAL_GRID_Y + row * CAL_CELL_H;

    bool isToday = (calYear == todayYear && calMonth == todayMonth && day == todayDay);
    bool isSelected = (day == calSelectedDay);

    uint16_t fg = UI_FG;
    if (isToday) fg = ILI9341_RED;
    else if (scheduleOnWeekday((int16_t)((startWeekday + day - 1) % 7))) fg = ILI9341_BLUE;

    if (isSelected) {
      tft.fillRect(cx + 2, cy + 2, CAL_CELL_W - 4, CAL_CELL_H - 4, UI_FG);
    }

    char num[4];
    snprintf(num, sizeof(num), "%d", day);
    tft.setTextColor(isSelected ? UI_BG : fg, isSelected ? UI_FG : UI_BG);
    tft.setTextSize(2);
    tft.setCursor(cx + (CAL_CELL_W - (int16_t)strlen(num) * 12) / 2, cy + 5);
    tft.print(num);
  }

  // Selected day details: solar date, weekday and lunar date.
  struct tm sel = {};
  sel.tm_year = calYear - 1900;
  sel.tm_mon = calMonth - 1;
  sel.tm_mday = calSelectedDay;
  sel.tm_hour = 12;
  sel.tm_isdst = -1;
  int16_t selWeekday = 0;
  if (mktime(&sel) != (time_t)-1) selWeekday = (int16_t)sel.tm_wday;

  char lunarBuf[20] = "";
  LunarDate lunar;
  if (solarToLunar(calYear, calMonth, calSelectedDay, lunar)) {
    lunarMonthDayText(lunar, lunarBuf, sizeof(lunarBuf));
  }

  char info[64];
  snprintf(info, sizeof(info), "%d月%d日 周%s %s", calMonth, calSelectedDay, WEEKDAY_CN[selWeekday], lunarBuf);
  drawTextUTF8(6, 226, UI_FG, info);
}

// Called by the touch handler: select a day cell. Returns true when a day was hit.
bool calendarTapAt(int16_t x, int16_t y) {
  if (!calendarReady) return false;
  if (x < CAL_GRID_X || y < CAL_GRID_Y) return false;

  int16_t col = (x - CAL_GRID_X) / CAL_CELL_W;
  int16_t row = (y - CAL_GRID_Y) / CAL_CELL_H;
  if (col >= CAL_COLS || row >= CAL_ROWS) return false;

  int16_t startWeekday = firstWeekdayOfMonth(calYear, calMonth);
  int16_t day = row * CAL_COLS + col - startWeekday + 1;
  if (day < 1 || day > daysInMonth(calYear, calMonth)) return false;

  calSelectedDay = day;
  drawCalendarPage(true);
  return true;
}

void handleCalendarAction(ButtonAction action) {
  switch (action) {
    case ACTION_CAL_PREV:
      calMonth--;
      if (calMonth < 1) {
        calMonth = 12;
        calYear--;
      }
      drawCalendarPage(true);
      break;

    case ACTION_CAL_NEXT:
      calMonth++;
      if (calMonth > 12) {
        calMonth = 1;
        calYear++;
      }
      drawCalendarPage(true);
      break;

    case ACTION_BACK:
      showClockPage();
      break;

    default:
      break;
  }
}

// =========================================================================== //
// System status page (diagnostics)
// =========================================================================== //

void showStatusPage() {
  currentPage = PAGE_STATUS;
  lastSettingsRefresh = 0;
  drawStatusPage(true);
}

void drawStatusPage(bool force) {
  currentPage = PAGE_STATUS;

  // Build every line first so an unchanged page can skip the redraw entirely
  // (the uptime line only changes once a minute, but this runs every second).
  char lines[11][72];
  uint8_t used = 0;
  bool online = (WiFi.status() == WL_CONNECTED);

  snprintf(lines[used], sizeof(lines[0]), "固件 %s 协议 v%d", CLOCK_FIRMWARE_VERSION, CLOCK_PROTOCOL_VERSION);
  used++;

  if (online) snprintf(lines[used], sizeof(lines[0]), "IP %s", WiFi.localIP().toString().c_str());
  else snprintf(lines[used], sizeof(lines[0]), "IP 未连接");
  used++;

  if (online) snprintf(lines[used], sizeof(lines[0]), "WiFi %s  %d dBm", WiFi.SSID().c_str(), (int)WiFi.RSSI());
  else snprintf(lines[used], sizeof(lines[0]), "WiFi -");
  used++;

  unsigned long secs = millis() / 1000UL;
  snprintf(lines[used], sizeof(lines[0]), "运行 %lu天 %02lu:%02lu",
           secs / 86400UL, (secs % 86400UL) / 3600UL, (secs % 3600UL) / 60UL);
  used++;

  snprintf(lines[used], sizeof(lines[0]), "内存 空%uK 低%uK",
           (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getMinFreeHeap() / 1024));
  used++;

  snprintf(lines[used], sizeof(lines[0]), "启动 %lu 次 异常 %lu 次",
           (unsigned long)bootCount, (unsigned long)crashCount);
  used++;

  snprintf(lines[used], sizeof(lines[0]), "上次重启 %s", lastResetText);
  used++;

  snprintf(lines[used], sizeof(lines[0]), "时间来源 %s", timeSourceText());
  used++;

  if (airAqi >= 0) snprintf(lines[used], sizeof(lines[0]), "空气 %s%d  %s", aqiLongName(airAqi), airAqi, pmText);
  else snprintf(lines[used], sizeof(lines[0]), "空气 --");
  used++;

  if (envSensorConfigured()) {
    snprintf(lines[used], sizeof(lines[0]), "室内 %s  %s", envSensorLine(), envSensorDiagLine());
  } else {
    snprintf(lines[used], sizeof(lines[0]), "室内 未接传感器");
  }
  used++;

  if (lightSensorConfigured()) {
    snprintf(lines[used], sizeof(lines[0]), "光感 %s  原始 %d  息屏 %s",
             lightSensorLine(), lightSensorRaw(), deviceSettings.screenOff ? "开" : "关");
  } else {
    snprintf(lines[used], sizeof(lines[0]), "光感 未接线  息屏 %s", deviceSettings.screenOff ? "开" : "关");
  }
  used++;

  // Signature of everything that is on screen.
  String sig;
  for (uint8_t i = 0; i < used; i++) {
    sig += lines[i];
    sig += '\n';
  }
  static char oldSig[768] = "";
  if (!force && strcmp(oldSig, sig.c_str()) == 0) return;
  strncpy(oldSig, sig.c_str(), sizeof(oldSig) - 1);
  oldSig[sizeof(oldSig) - 1] = '\0';

  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);
  drawThickHLine(0, 32, tft.width(), UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "系统状态");
  drawTextUTF8(228, 23, ILI9341_DARKGREY, "点击返回");

  const int16_t step = 17;
  int16_t y = 50;
  for (uint8_t i = 0; i < used; i++) {
    uint16_t color = UI_FG;
    if (i == 1 && !online) color = ILI9341_RED;
    if (i == 5 && crashCount > 0) color = ILI9341_RED;
    drawTextUTF8(10, y, color, lines[i]);
    y += step;
  }
}

// =========================================================================== //
// Manual time page
// =========================================================================== //

static void normalizeTimeDraft() {
  int year = timeSetDraft.tm_year + 1900;
  if (year < 2024) year = 2024;
  if (year > 2099) year = 2099;
  timeSetDraft.tm_year = year - 1900;
  timeSetDraft.tm_isdst = -1;

  // mktime() rolls over out-of-range fields (month 13 -> next January), which is
  // exactly what the +/- buttons need.
  time_t t = mktime(&timeSetDraft);
  if (t <= 0) return;
  struct tm fixed;
  localtime_r(&t, &fixed);
  timeSetDraft = fixed;
}

void showTimeSetPage() {
  struct tm now;
  if (getLocalTime(&now, 50)) {
    timeSetDraft = now;
  } else {
    memset(&timeSetDraft, 0, sizeof(timeSetDraft));
    timeSetDraft.tm_year = 2026 - 1900;
    timeSetDraft.tm_mday = 1;
  }
  currentPage = PAGE_TIME_SET;
  drawTimeSetPage(true);
}

void drawTimeSetPage(bool force) {
  (void)force;
  currentPage = PAGE_TIME_SET;
  tft.setTextWrap(false);
  tft.fillScreen(UI_BG);
  drawThickHLine(0, 32, tft.width(), UI_FG);
  drawTitleUTF8(10, 23, UI_FG, "调整时间");
  drawTextUTF8(196, 23, ILI9341_DARKGREY, "保存后生效");

  int16_t wd = timeSetDraft.tm_wday;
  if (wd < 0 || wd > 6) wd = 0;

  // Date (ASCII digits via the built-in font)
  char dateBuf[16];
  snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d",
           timeSetDraft.tm_year + 1900, timeSetDraft.tm_mon + 1, timeSetDraft.tm_mday);
  tft.setTextColor(UI_FG, UI_BG);
  tft.setTextSize(2);
  tft.setCursor(16, 46);
  tft.print(dateBuf);

  char weekBuf[12];
  snprintf(weekBuf, sizeof(weekBuf), "周%s", WEEKDAY_CN[wd]);
  drawTextUTF8(160, 60, ILI9341_DARKGREY, weekBuf);

  // Time
  char timeBuf[12];
  snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", timeSetDraft.tm_hour, timeSetDraft.tm_min);
  tft.setTextSize(4);
  tft.setCursor(16, 76);
  tft.print(timeBuf);

  drawTextUTF8(16, 118, ILI9341_DARKGREY, "点下面按钮调整，最后点保存");

  for (uint8_t i = 0; i < TIME_SET_BUTTON_COUNT; i++) drawButton(TIME_SET_BUTTONS[i]);
}

void handleTimeSetAction(ButtonAction action) {
  switch (action) {
    case TS_YEAR_DOWN:  timeSetDraft.tm_year--; break;
    case TS_YEAR_UP:    timeSetDraft.tm_year++; break;
    case TS_MONTH_DOWN: timeSetDraft.tm_mon--;  break;
    case TS_MONTH_UP:   timeSetDraft.tm_mon++;  break;
    case TS_DAY_DOWN:   timeSetDraft.tm_mday--; break;
    case TS_DAY_UP:     timeSetDraft.tm_mday++; break;
    case TS_HOUR_DOWN:  timeSetDraft.tm_hour--; break;
    case TS_HOUR_UP:    timeSetDraft.tm_hour++; break;
    case TS_MIN_DOWN:   timeSetDraft.tm_min--;  break;
    case TS_MIN_UP:     timeSetDraft.tm_min++;  break;

    case TS_SAVE:
      applyManualTime(timeSetDraft);
      // A manually set clock is usable on its own: stop showing the network
      // placeholder and let the face run even while offline.
      if (isTimeSynced()) clockState = TIME_READY;
      showClockPage();
      return;

    case ACTION_BACK:
      showClockPage();
      return;

    default:
      return;
  }

  normalizeTimeDraft();
  drawTimeSetPage(true);
}
