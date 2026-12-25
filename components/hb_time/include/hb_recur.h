#pragma once

// Recurrence (LESSONS H46; spec docs/apps/time-engine.md). Pure: no ESP-IDF.
//
// A rule yields civil dates from its anchor (the first occurrence's date);
// times of day and zones are the caller's. Every date is computed from the
// anchor, never from the previous one, so month-end clamping cannot drift.
// Expanded on demand, never materialised.

#include <cstdint>

#include "hb_calendar.h"

namespace hb::time {

struct Repeat {
    enum class Freq : uint8_t { None, Daily, Weekly, Monthly, Yearly };
    Freq freq = Freq::None;
    int32_t interval = 1;  // ≥ 1
    uint8_t days = 0;      // weekly: bit per tm_wday (1 << 0 = Sunday); 0 = the anchor's weekday
    int8_t nth = 0;        // monthly: 1–5 or -1 (last) together with `weekday`; 0 = by month-day
    int8_t weekday = -1;   // 0–6, with `nth`
    LocalDate until;       // inclusive; invalid = none
    int32_t count = 0;     // occurrences including the first; 0 = none
    bool fromCompletion = false;  // to-dos: next due counts from the completion date

    bool repeats() const { return freq != Freq::None; }
};

// Walks a rule's occurrences in order, starting at the first one on or after
// `from`. Jumps straight to `from` when no `count` needs the occurrences
// before it.
class Occurrences {
public:
    Occurrences(const Repeat &rule, const LocalDate &anchor, const LocalDate &from);
    // The next occurrence; false when the rule has ended (until, count, or no
    // further date within year 9999).
    bool next(LocalDate *date);

private:
    bool candidate(int64_t period, int slot, LocalDate *out) const;
    Repeat rule_;
    LocalDate anchor_;
    int64_t from_;      // days
    int64_t weekMon_;   // days: the Monday of the anchor's week
    int64_t period_ = 0;
    int slot_ = 0;
    int32_t emitted_ = 0;
    bool done_ = false;
};

// The first occurrence strictly after `after`, or an invalid date.
LocalDate nextOccurrence(const Repeat &rule, const LocalDate &anchor, const LocalDate &after);

// A repeating to-do ticked off on `completed`: its next due date (LESSONS
// H46). From completion: the rule restarted at the completion date, one
// period on. From the due date: the first occurrence of the anchored rule
// after the old due date. Invalid when the rule has ended.
LocalDate nextDueAfterCompletion(const Repeat &rule, const LocalDate &anchor, const LocalDate &due,
                                 const LocalDate &completed);

}  // namespace hb::time
