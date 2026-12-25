#pragma once

// Date and time formats from International (DECISIONS 2026-10-17). Pure.

#include <cstddef>
#include <cstdint>

namespace hb::time {

enum class DateOrder : uint8_t { DMY, MDY, YMD };  // 17.10.2026 · 10/17/2026 · 2026-10-17
enum class WeekStart : uint8_t { Monday, Sunday, Saturday };

// "14:05" (24 h) or "2:05 pm" (12 h). hour 0–23, minute 0–59.
void formatTime(char *buf, size_t len, int hour, int minute, bool h24);
// year e.g. 2026, month 1–12, day 1–31.
void formatDate(char *buf, size_t len, int year, int month, int day, DateOrder order);
// Column 0–6 of a week row for a tm_wday (0 = Sunday).
int weekColumn(int wday, WeekStart start);

}  // namespace hb::time
