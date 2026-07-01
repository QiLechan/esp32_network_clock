#include "ClockAppInternal.h"

extern const int16_t TOUCH_RAW_MIN_X = 200;
extern const int16_t TOUCH_RAW_MAX_X = 3900;
extern const int16_t TOUCH_RAW_MIN_Y = 200;
extern const int16_t TOUCH_RAW_MAX_Y = 3900;
extern const unsigned long TOUCH_DEBOUNCE_MS = 250;

void handleTouch() {
  if (!touch.touched() || millis() - lastTouchAt < TOUCH_DEBOUNCE_MS) {
    return;
  }

  TS_Point point = touch.getPoint();
  lastTouchAt = millis();

  if (currentPage == PAGE_CLOCK) {
    int16_t settingsX = tft.width() - 70;
    int16_t settingsY = tft.height() - 36;
    if (touchHitsRect(point, settingsX, settingsY, 70, 36)) {
      showSettingsPage();
    }
    return;
  }

  for (uint8_t i = 0; i < SETTINGS_BUTTON_COUNT; i++) {
    const TouchButton &button = SETTINGS_BUTTONS[i];
    if (touchHitsRect(point, button.x, button.y, button.w, button.h)) {
      handleSettingsAction(SETTINGS_BUTTONS[i].action);
      return;
    }
  }
}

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

  if (activeTouchTransform >= 0) {
    if (!mapTouchCandidate(point, activeTouchTransform, &x, &y)) {
      return false;
    }
    if (pointInRect(x, y, rectX, rectY, rectW, rectH)) {
      return true;
    }
    return false;
  }

  for (uint8_t i = 0; i < transformCount; i++) {
    if (!mapTouchCandidate(point, i, &x, &y)) {
      continue;
    }
    if (pointInRect(x, y, rectX, rectY, rectW, rectH)) {
      activeTouchTransform = i;
      Serial.print("Touch transform: ");
      Serial.println(activeTouchTransform);
      return true;
    }
  }
  return false;
}
