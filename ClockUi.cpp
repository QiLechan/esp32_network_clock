#include "ClockAppInternal.h"

extern const TouchButton SETTINGS_BUTTONS[] = {
  {10, 138, 146, 40, "重新配网", ACTION_REPROVISION},
  {164, 138, 146, 40, "清除WiFi", ACTION_CLEAR_WIFI},
  {10, 188, 146, 40, "立即校时", ACTION_SYNC_TIME},
  {164, 188, 146, 40, "返回", ACTION_BACK}
};
extern const uint8_t SETTINGS_BUTTON_COUNT = sizeof(SETTINGS_BUTTONS) / sizeof(SETTINGS_BUTTONS[0]);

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
  drawTextUTF8(8, footerY - 50, UI_FG, "日期");
  drawTextUTF8(scheduleX + 22, 24, UI_FG, "日程");
  drawTextUTF8(scheduleX + 26, footerY + 23, UI_FG, "设置");

  drawTextUTF8(scheduleX + 14, 62, ILI9341_DARKGREY, "暂无");
  drawTextUTF8(scheduleX + 14, 82, ILI9341_DARKGREY, "日程");
}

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
  static char lastTimeLine[48] = "";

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
  } else {
    ipLine += "-";
  }

  String timeLine = "时间: ";
  if (clockState == TIME_READY) {
    timeLine += "已同步";
  } else if (clockState == SYNCING_TIME) {
    timeLine += "同步中";
  } else {
    timeLine += "等待网络";
  }

  if (force ||
      strcmp(wifiLine.c_str(), lastWifiLine) != 0 ||
      strcmp(ssidLine.c_str(), lastSsidLine) != 0 ||
      strcmp(ipLine.c_str(), lastIpLine) != 0 ||
      strcmp(timeLine.c_str(), lastTimeLine) != 0) {
    strncpy(lastWifiLine, wifiLine.c_str(), sizeof(lastWifiLine) - 1);
    lastWifiLine[sizeof(lastWifiLine) - 1] = '\0';
    strncpy(lastSsidLine, ssidLine.c_str(), sizeof(lastSsidLine) - 1);
    lastSsidLine[sizeof(lastSsidLine) - 1] = '\0';
    strncpy(lastIpLine, ipLine.c_str(), sizeof(lastIpLine) - 1);
    lastIpLine[sizeof(lastIpLine) - 1] = '\0';
    strncpy(lastTimeLine, timeLine.c_str(), sizeof(lastTimeLine) - 1);
    lastTimeLine[sizeof(lastTimeLine) - 1] = '\0';

    tft.fillRect(8, 42, tft.width() - 16, 82, UI_BG);
    drawTextUTF8(12, 58, UI_FG, lastWifiLine);
    drawTextUTF8(12, 78, UI_FG, lastSsidLine);
    drawTextUTF8(12, 98, UI_FG, lastIpLine);
    drawTextUTF8(12, 118, UI_FG, lastTimeLine);
  }
}

void drawButton(const TouchButton &button) {
  drawThickRect(button.x, button.y, button.w, button.h, UI_FG);
  drawTextUTF8(button.x + 34, button.y + 25, UI_FG, button.label);
}

void drawClock(bool force) {
  struct tm timeInfo;
  if (!getLocalTime(&timeInfo, 100)) {
    drawStatus("等时间");
    return;
  }

  char dateText[24];
  char timeText[16];
  strftime(dateText, sizeof(dateText), "%Y-%m-%d", &timeInfo);
  strftime(timeText, sizeof(timeText), "%H:%M:%S", &timeInfo);

  if (force || strcmp(dateText, lastDateText) != 0) {
    strcpy(lastDateText, dateText);
    tft.fillRect(6, 150, 220, 32, UI_BG);
    tft.setTextColor(UI_FG, UI_BG);
    tft.setTextSize(3);
    tft.setCursor(8, 154);
    tft.print(dateText);
  }

  if (force || strcmp(timeText, lastTimeText) != 0) {
    strcpy(lastTimeText, timeText);
    tft.fillRect(6, 36, 242, 62, UI_BG);
    tft.setTextColor(UI_FG, UI_BG);
    tft.setTextSize(5);
    tft.setCursor(8, 46);
    tft.print(timeText);
  }
}

void drawStatus(const char *status) {
  if (strcmp(status, lastStatusText) == 0) {
    return;
  }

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

  if (shouldDraw) {
    drawStatus(status);
  }
}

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
  }
}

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

    case ACTION_BACK:
      showClockPage();
      break;
  }
}
