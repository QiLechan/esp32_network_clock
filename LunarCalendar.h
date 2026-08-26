#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h> 

struct LunarDate {
  int16_t year;   // 农历年（如 2026）
  uint8_t month;  // 1..12
  uint8_t day;     // 1..30
  bool leap;       // 是否落在闰月
};

// Convert a Gregorian date to lunar. Returns false when the date falls outside
// the supported table range (1900-01-31 .. 2049). On failure `out` is zeroed so
// callers can fall back to a plain solar-only label.
bool solarToLunar(int year, int month, int day, LunarDate &out);

// "丙午马年" — Gan-Zhi stem/branch plus zodiac animal.
void lunarYearName(int lunarYear, char *out, size_t size);

// "七月十四" / "正月初一" / "闰六月初一" — month + day text.
void lunarMonthDayText(const LunarDate &d, char *out, size_t size);

// Festival name for the given lunar date (春节 / 中秋节 / 除夕 …), or nullptr.
const char *lunarFestival(const LunarDate &d);
