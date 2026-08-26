#include "LunarCalendar.h"

// Lunar data table for 1900..2049 (150 entries). Each 20-bit value encodes one
// lunar year: bits 15..4 flag which of months 1..12 are "big" (30 days), bit 16
// marks the leap month as 30 days when set, and bits 3..0 give the leap month
// number (0 = no leap month). Verified against Spring Festival / leap-month /
// mid-autumn anchors in scripts/verify_lunar.py before porting.
static const uint32_t LUNAR_INFO[150] = {
0x04bd8,0x04ae0,0x0a570,0x054d5,0x0d260,0x0d950,0x16554,0x056a0,0x09ad0,0x055d2,
0x04ae0,0x0a5b6,0x0a4d0,0x0d250,0x1d255,0x0b540,0x0d6a0,0x0ada2,0x095b0,0x14977,
0x04970,0x0a4b0,0x0b4b5,0x06a50,0x06d40,0x1ab54,0x02b60,0x09570,0x052f2,0x04970,
0x06566,0x0d4a0,0x0ea50,0x06e95,0x05ad0,0x02b60,0x186e3,0x092e0,0x1c8d7,0x0c950,
0x0d4a0,0x1d8a6,0x0b550,0x056a0,0x1a5b4,0x025d0,0x092d0,0x0d2b2,0x0a950,0x0b557,
0x06ca0,0x0b550,0x15355,0x04da0,0x0a5d0,0x14573,0x052d0,0x0a9a8,0x0e950,0x06aa0,
0x0aea6,0x0ab50,0x04b60,0x0aae4,0x0a570,0x05260,0x0f263,0x0d950,0x05b57,0x056a0,
0x096d0,0x04dd5,0x04ad0,0x0a4d0,0x0d4d4,0x0d250,0x0d558,0x0b540,0x0b5a0,0x195a6,
0x095b0,0x049b0,0x0a974,0x0a4b0,0x0b27a,0x06a50,0x06d40,0x0af46,0x0ab60,0x09570,
0x04af5,0x04970,0x064b0,0x074a3,0x0ea50,0x06b58,0x055c0,0x0ab60,0x096d5,0x092e0,
0x0c960,0x0d954,0x0d4a0,0x0da50,0x07552,0x056a0,0x0abb7,0x025d0,0x092d0,0x0cab5,
0x0a950,0x0b4a0,0x0baa4,0x0ad50,0x055d9,0x04ba0,0x0a5b0,0x15176,0x052b0,0x0a930,
0x07954,0x06aa0,0x0ad50,0x05b52,0x04b60,0x0a6e6,0x0a4e0,0x0d260,0x0ea65,0x0d530,
0x05aa0,0x076a3,0x096d0,0x04bd7,0x04ad0,0x0a4d0,0x1d0b6,0x0d250,0x0d520,0x0dd45,
0x0b5a0,0x056d0,0x055b2,0x049b0,0x0a577,0x0a4b0,0x0aa50,0x1b255,0x06d20,0x0ada0,
};

static const int LUNAR_BASE_YEAR = 1900;
static const int LUNAR_COUNT = sizeof(LUNAR_INFO) / sizeof(LUNAR_INFO[0]);

static const char *const GAN  = "甲乙丙丁戊己庚辛壬癸";
static const char *const ZHI  = "子丑寅卯辰巳午未申酉戌亥";
static const char *const ZODIAC = "鼠牛虎兔龙蛇马羊猴鸡狗猪";
static const char *const MONTH_NAME = "正月二月三月四月五月六月七月八月九月十月冬月腊月";
static const char *const DAY_DIGITS = "日一二三四五六七八九";
static const char *const DAY_PREFIX = "初十廿卅";

// Days from 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's algorithm).
static long daysFromCivil(int y, int m, int d) {
  y -= (m <= 2);
  long era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned mp = (m + (m > 2 ? -3 : 9));
  unsigned doy = (153 * mp + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}

static uint8_t leapMonth(int y) {
  return LUNAR_INFO[y - LUNAR_BASE_YEAR] & 0xf;
}

static uint8_t leapDays(int y) {
  if (!leapMonth(y)) return 0;
  return (LUNAR_INFO[y - LUNAR_BASE_YEAR] & 0x10000) ? 30 : 29;
}

static uint8_t monthDays(int y, int m) {
  return (LUNAR_INFO[y - LUNAR_BASE_YEAR] & (0x10000 >> m)) ? 30 : 29;
}

static int lYearDays(int y) {
  int total = 348;
  for (uint16_t bit = 0x8000; bit > 0x8; bit >>= 1) {
    if (LUNAR_INFO[y - LUNAR_BASE_YEAR] & bit) total++;
  }
  return total + leapDays(y);
}

bool solarToLunar(int year, int month, int day, LunarDate &out) {
  long offset = daysFromCivil(year, month, day) - daysFromCivil(1900, 1, 31);
  if (offset < 0) { out = {0, 0, 0, false}; return false; }

  int y = LUNAR_BASE_YEAR;
  while (y < LUNAR_BASE_YEAR + LUNAR_COUNT) {
    int dy = lYearDays(y);
    if (offset < dy) break;
    offset -= dy;
    y++;
  }
  if (y >= LUNAR_BASE_YEAR + LUNAR_COUNT) { out = {0, 0, 0, false}; return false; }

  uint8_t leap = leapMonth(y);
  bool isLeap = false;
  int m = 1;
  while (m <= 12) {
    if (!isLeap && leap == m && offset >= monthDays(y, m)) {
      offset -= monthDays(y, m);
      int ld = leapDays(y);
      if (offset < ld) { isLeap = true; break; }
      offset -= ld;
      m++;
      continue;
    }
    int d = monthDays(y, m);
    if (offset < d) break;
    offset -= d;
    m++;
  }
  if (m > 12) m = 12;
  out.year = y;
  out.month = m;
  out.day = offset + 1;
  out.leap = isLeap;
  return true;
}

void lunarYearName(int lunarYear, char *out, size_t size) {
  // stem + branch + zodiac, each a 3-byte UTF-8 char, then "年".
  int si = (lunarYear - 4) % 10; if (si < 0) si += 10;
  int bi = (lunarYear - 4) % 12; if (bi < 0) bi += 12;
  snprintf(out, size, "%.3s%.3s%.3s年", &GAN[si * 3], &ZHI[bi * 3], &ZODIAC[bi * 3]);
}

void lunarMonthDayText(const LunarDate &d, char *out, size_t size) {
  // Each month name is two 3-byte chars (6 bytes): "正月", "冬月", "腊月"…
  char monthBuf[12];
  if (d.leap) snprintf(monthBuf, sizeof(monthBuf), "闰%.6s", &MONTH_NAME[(d.month - 1) * 6]);
  else snprintf(monthBuf, sizeof(monthBuf), "%.6s", &MONTH_NAME[(d.month - 1) * 6]);

  char dayBuf[8];
  if (d.day == 10) snprintf(dayBuf, sizeof(dayBuf), "初十");
  else if (d.day == 20) snprintf(dayBuf, sizeof(dayBuf), "二十");
  else if (d.day == 30) snprintf(dayBuf, sizeof(dayBuf), "三十");
  else {
    int pi = d.day / 10; if (pi < 0) pi = 0; if (pi > 3) pi = 3;
    int di = d.day % 10;
    snprintf(dayBuf, sizeof(dayBuf), "%.3s%.3s", &DAY_PREFIX[pi * 3], &DAY_DIGITS[di * 3]);
  }
  snprintf(out, size, "%s%s", monthBuf, dayBuf);
}

const char *lunarFestival(const LunarDate &d) {
  if (d.leap) return nullptr;
  switch (d.month) {
    case 1:
      if (d.day == 1) return "春节";
      if (d.day == 15) return "元宵节";
      break;
    case 2:
      if (d.day == 2) return "龙抬头";
      break;
    case 5:
      if (d.day == 5) return "端午节";
      break;
    case 7:
      if (d.day == 7) return "七夕节";
      break;
    case 8:
      if (d.day == 15) return "中秋节";
      break;
    case 9:
      if (d.day == 9) return "重阳节";
      break;
    case 12:
      if (d.day == 8) return "腊八节";
      if (d.day == monthDays(d.year, 12)) return "除夕";
      break;
  }
  return nullptr;
}
