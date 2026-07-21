#pragma once

#include <SPI.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_system.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <U8g2_for_Adafruit_GFX.h>
#include <XPT2046_Touchscreen.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

#if __has_include(".env")
#include ".env"
#endif

#ifndef WIFI_SSID_ENV
#define WIFI_SSID_ENV ""
#endif

#ifndef WIFI_PASSWORD_ENV
#define WIFI_PASSWORD_ENV ""
#endif

#if !defined(ESP32)
#error "This sketch requires an ESP32 board."
#endif

#define TFT_CS     10
#define TFT_RST    9
#define TFT_DC     8
#define TOUCH_CS   4

// Set this to the GPIO connected to the TFT backlight to enable PWM dimming.
// Keeping it at -1 is safe for displays whose backlight is wired directly to 3.3 V.
#ifndef TFT_BACKLIGHT_PIN
#define TFT_BACKLIGHT_PIN -1
#endif

extern const char *PROV_SERVICE_NAME;
extern const char *BLE_PROV_SERVICE_UUID;
extern const char *BLE_PROV_WIFI_CHAR_UUID;
extern const char *WIFI_SSID;
extern const char *WIFI_PASSWORD;
extern const char *TZ_INFO;
extern const char *NTP_SERVER_1;
extern const char *NTP_SERVER_2;
extern const char *NTP_SERVER_3;

extern Adafruit_ILI9341 tft;
extern U8G2_FOR_ADAFRUIT_GFX u8g2Fonts;
extern XPT2046_Touchscreen touch;
extern Preferences preferences;

extern const uint16_t UI_BG;
extern const uint16_t UI_FG;
extern const uint8_t UI_LINE;

enum ClockState {
  WAITING_FOR_WIFI,
  SYNCING_TIME,
  TIME_READY
};

enum UiPage {
  PAGE_CLOCK,
  PAGE_SETTINGS
};

enum ButtonAction {
  ACTION_REPROVISION,
  ACTION_CLEAR_WIFI,
  ACTION_SYNC_TIME,
  ACTION_BACK
};

struct TouchButton {
  int16_t x;
  int16_t y;
  int16_t w;
  int16_t h;
  const char *label;
  ButtonAction action;
};

extern ClockState clockState;
extern UiPage currentPage;
extern bool timeConfigured;
extern bool provisioningStarted;
extern bool pendingBleCredentials;
extern bool provisioningWifiAttemptActive;
extern unsigned long provisioningWifiAttemptStartedAt;
extern BLECharacteristic *provisioningWifiCharacteristic;
extern unsigned long wifiConnectStartedAt;
extern unsigned long lastClockDraw;
extern unsigned long lastSyncCheck;
extern unsigned long lastTouchAt;
extern unsigned long lastSettingsRefresh;
extern int8_t activeTouchTransform;
extern char lastTimeText[16];
extern char lastDateText[24];
extern char lastStatusText[48];
extern char pendingStatusText[48];
extern char pendingSsid[33];
extern char pendingPassword[65];
extern char activeProvisionSsid[33];
extern char activeProvisionPassword[65];
extern volatile bool pendingStatus;
extern portMUX_TYPE statusMux;

extern const int16_t TOUCH_RAW_MIN_X;
extern const int16_t TOUCH_RAW_MAX_X;
extern const int16_t TOUCH_RAW_MIN_Y;
extern const int16_t TOUCH_RAW_MAX_Y;
extern const unsigned long TOUCH_DEBOUNCE_MS;
extern const TouchButton SETTINGS_BUTTONS[];
extern const uint8_t SETTINGS_BUTTON_COUNT;

void drawStaticLayout();
void drawSettingsPage(bool force);
void drawSettingsInfoRows(bool force);
void drawButton(const TouchButton &button);
void drawClock(bool force);
void drawStatus(const char *status);
void drawTextUTF8(int16_t x, int16_t y, uint16_t color, const char *text);
void drawTitleUTF8(int16_t x, int16_t y, uint16_t color, const char *text);
void drawThickRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);
void drawThickHLine(int16_t x, int16_t y, int16_t w, uint16_t color);
void drawThickVLine(int16_t x, int16_t y, int16_t h, uint16_t color);
void queueStatus(const char *status);
void flushStatus();
bool isTimeSynced();
void startTimeSync();
void startProvisioning();
void processPendingBleCredentials();
void notifyProvisionStatus(const char *status);
void handleWifiEvent(arduino_event_t *event);
void handleTouch();
bool readTouchPoint(int16_t *screenX, int16_t *screenY);
bool pointInButton(int16_t x, int16_t y, const TouchButton &button);
bool pointInRect(int16_t x, int16_t y, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
bool mapTouchCandidate(const TS_Point &point, uint8_t transform, int16_t *screenX, int16_t *screenY);
bool touchHitsRect(const TS_Point &point, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH);
void showSettingsPage();
void showClockPage();
void handleSettingsAction(ButtonAction action);
void clearSavedWifiAndProvision();
const char *resetReasonText(esp_reset_reason_t reason);

struct ClockSettings {
  char timezone[48];
  uint8_t brightness;
  uint8_t nightBrightness;
  uint8_t nightStart;
  uint8_t nightEnd;
  float latitude;
  float longitude;
};

struct ClockSchedule {
  bool enabled;
  bool alarm;
  uint8_t hour;
  uint8_t minute;
  uint8_t weekMask;
  uint8_t noticeMask;
  char title[25];
  char description[49];
};

extern ClockSettings deviceSettings;
extern ClockSchedule schedules[5];
extern char weatherText[32];
extern char nextScheduleText[40];

void loadFeatureSettings();
void saveFeatureSettings();
void loadSchedules();
void updateBrightness();
void updateWeather();
void updateScheduleState();
bool processFeatureCommand(const String &value, String &response);
void drawFeaturePanels(bool force);
