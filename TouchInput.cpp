#include "ClockAppInternal.h"

extern const int16_t TOUCH_RAW_MIN_X = 200;
extern const int16_t TOUCH_RAW_MAX_X = 3900;
extern const int16_t TOUCH_RAW_MIN_Y = 200;
extern const int16_t TOUCH_RAW_MAX_Y = 3900;
extern const unsigned long TOUCH_DEBOUNCE_MS = 250;

// =========================================================================== //
// Touch calibration persistence
// =========================================================================== //

void loadTouchCalibration() {
  preferences.begin("clock-touch", true);
  int8_t saved = preferences.getChar("transform", -1);
  preferences.end();
  if (saved >= 0 && saved < 9) {
    activeTouchTransform = saved;
    Serial.print("Touch calibration loaded: transform ");
    Serial.println(saved);
  }
}

void saveTouchCalibration(int8_t transform) {
  preferences.begin("clock-touch", false);
  preferences.putChar("transform", (int8_t)transform);
  preferences.end();
}

// =========================================================================== //
// Touch point utilities
// =========================================================================== //

bool readTouchPoint(int16_t *screenX, int16_t *screenY) {
  TS_Point p = touch.getPoint();
  int16_t x = map(p.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
  int16_t y = map(p.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);

  *screenX = constrain(x, 0, tft.width() - 1);
  *screenY = constrain(y, 0, tft.height() - 1);
  return true;
}

bool pointInButton(int16_t x, int16_t y, const TouchButton &button) {
  return pointInRect(x, y, button.x, button.y, button.w, button.h);
}

bool pointInRect(int16_t x, int16_t y, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH) {
  return x >= rectX && x < rectX + rectW &&
         y >= rectY && y < rectY + rectH;
}

bool mapTouchCandidate(const TS_Point &point, uint8_t transform, int16_t *screenX, int16_t *screenY) {
  switch (transform) {
    case 0:
      if (point.x < 0 || point.x >= tft.width() || point.y < 0 || point.y >= tft.height()) {
        return false;
      }
      *screenX = point.x;
      *screenY = point.y;
      break;
    case 1:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);
      break;
    case 2:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.width() - 1, 0);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.height() - 1);
      break;
    case 3:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.width() - 1);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.height() - 1, 0);
      break;
    case 4:
      *screenX = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.width() - 1, 0);
      *screenY = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.height() - 1, 0);
      break;
    case 5:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.width() - 1);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.height() - 1);
      break;
    case 6:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.width() - 1, 0);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, 0, tft.height() - 1);
      break;
    case 7:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, 0, tft.width() - 1);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.height() - 1, 0);
      break;
    case 8:
      *screenX = map(point.y, TOUCH_RAW_MIN_Y, TOUCH_RAW_MAX_Y, tft.width() - 1, 0);
      *screenY = map(point.x, TOUCH_RAW_MIN_X, TOUCH_RAW_MAX_X, tft.height() - 1, 0);
      break;
    default:
      return false;
  }

  *screenX = constrain(*screenX, 0, tft.width() - 1);
  *screenY = constrain(*screenY, 0, tft.height() - 1);
  return true;
}

bool touchHitsRect(const TS_Point &point, int16_t rectX, int16_t rectY, int16_t rectW, int16_t rectH) {
  const uint8_t transformCount = 9;
  int16_t x = 0;
  int16_t y = 0;

  // Fast path: use the known transform
  if (activeTouchTransform >= 0) {
    if (!mapTouchCandidate(point, activeTouchTransform, &x, &y)) {
      return false;
    }
    return pointInRect(x, y, rectX, rectY, rectW, rectH);
  }

  // Auto-calibrate: try all transforms, persist the first that hits
  for (uint8_t i = 0; i < transformCount; i++) {
    if (!mapTouchCandidate(point, i, &x, &y)) {
      continue;
    }
    if (pointInRect(x, y, rectX, rectY, rectW, rectH)) {
      activeTouchTransform = i;
      saveTouchCalibration(i);
      Serial.print("Touch transform auto-detected: ");
      Serial.println(i);
      return true;
    }
  }
  return false;
}

// =========================================================================== //
// Touch + gesture handler
// =========================================================================== //

static bool touchTracking = false;
static TS_Point touchStartPoint;

void handleTouch() {
  bool touched = touch.touched();

  // Finger lifted — end tracking
  if (!touched) {
    touchTracking = false;
    return;
  }

  TS_Point point = touch.getPoint();

  // --- New touch contact ---
  if (!touchTracking) {
    if (millis() - lastTouchAt < TOUCH_DEBOUNCE_MS) return;
    lastTouchAt = millis();
    touchTracking = true;
    touchStartPoint = point;

    // A blanked screen swallows the first tap: it only wakes the display.
    if (screenOffActive) {
      wakeScreen();
      touchTracking = false;
      return;
    }
    wakeScreen();  // keep the screen alive while the user is interacting

    // Handle tap actions immediately
    if (currentPage == PAGE_CLOCK) {
      int16_t settingsX = tft.width() - 70;
      int16_t settingsY = tft.height() - 36;
      if (touchHitsRect(point, settingsX, settingsY, 70, 36)) {
        touchTracking = false;
        showSettingsPage();
        return;
      }
      for (uint8_t i = 0; i < CLOCK_FOOTER_BUTTON_COUNT; i++) {
        const TouchButton &btn = CLOCK_FOOTER_BUTTONS[i];
        if (touchHitsRect(point, btn.x, btn.y, btn.w, btn.h)) {
          touchTracking = false;
          handleSettingsAction(btn.action);
          return;
        }
      }
    } else if (currentPage == PAGE_SETTINGS) {
      for (uint8_t i = 0; i < SETTINGS_BUTTON_COUNT; i++) {
        const TouchButton &btn = SETTINGS_BUTTONS[i];
        if (touchHitsRect(point, btn.x, btn.y, btn.w, btn.h)) {
          touchTracking = false;
          handleSettingsAction(btn.action);
          return;
        }
      }
    } else if (currentPage == PAGE_CALENDAR) {
      for (uint8_t i = 0; i < CALENDAR_BUTTON_COUNT; i++) {
        const TouchButton &btn = CALENDAR_BUTTONS[i];
        if (touchHitsRect(point, btn.x, btn.y, btn.w, btn.h)) {
          touchTracking = false;
          handleCalendarAction(btn.action);
          return;
        }
      }
      // Otherwise treat it as a day cell selection.
      int16_t sx = 0;
      int16_t sy = 0;
      if (activeTouchTransform >= 0 &&
          mapTouchCandidate(point, (uint8_t)activeTouchTransform, &sx, &sy) &&
          calendarTapAt(sx, sy)) {
        touchTracking = false;
        return;
      }
    } else if (currentPage == PAGE_TIME_SET) {
      for (uint8_t i = 0; i < TIME_SET_BUTTON_COUNT; i++) {
        const TouchButton &btn = TIME_SET_BUTTONS[i];
        if (touchHitsRect(point, btn.x, btn.y, btn.w, btn.h)) {
          touchTracking = false;
          handleTimeSetAction(btn.action);
          return;
        }
      }
    } else if (currentPage == PAGE_STATUS) {
      // Any tap on the diagnostics page goes back to the clock.
      touchTracking = false;
      showClockPage();
      return;
    } else if (currentPage == PAGE_WEB) {
      // Any tap on the web page exits back to the clock
      touchTracking = false;
      stopWebMode();
      showClockPage();
      return;
    }
    return;
  }

  // --- Continuing touch — check for horizontal swipe on clock page ---
  if (currentPage == PAGE_CLOCK && activeTouchTransform >= 0) {
    int16_t startX, startY, curX, curY;
    if (mapTouchCandidate(touchStartPoint, activeTouchTransform, &startX, &startY) &&
        mapTouchCandidate(point, activeTouchTransform, &curX, &curY)) {
      int16_t dx = curX - startX;
      int16_t dy = curY - startY;
      // Swipe: > 50px horizontal, and horizontal motion dominates
      if (abs(dx) > 50 && abs(dx) > abs(dy) * 2) {
        touchTracking = false;
        if (dx > 0) {
          // Swipe right → previous face
          deviceSettings.face = (deviceSettings.face + FACE_COUNT - 1) % FACE_COUNT;
        } else {
          // Swipe left → next face
          deviceSettings.face = (deviceSettings.face + 1) % FACE_COUNT;
        }
        saveFeatureSettings();
        // Force full clock redraw with the new face
        lastTimeText[0] = '\0';
        lastDateText[0] = '\0';
        drawClock(true);
      }
    }
  }
}
