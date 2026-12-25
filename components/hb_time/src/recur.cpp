// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_recur.h"

namespace hb::time {

static constexpr int64_t kMaxSteps = 200000;  // a guard, far beyond any real walk
static const int8_t kWeekOrder[7] = {1, 2, 3, 4, 5, 6, 0};  // Monday first

Occurrences::Occurrences(const Repeat &rule, const LocalDate &anchor, const LocalDate &from)
    : rule_(rule), anchor_(anchor), from_(from.days())
{
    if (rule_.interval < 1) rule_.interval = 1;
    const int64_t a = anchor.days();
    weekMon_ = a - (weekday(a) + 6) % 7;
    if (rule_.freq == Repeat::Freq::Weekly && rule_.days == 0) rule_.days = (uint8_t)(1u << weekday(a));
    done_ = !anchor.valid();
    if (done_ || rule_.count > 0 || from_ <= a) return;
    // Jump to the period holding `from` (or the one before it).
    const int64_t gap = from_ - a;
    switch (rule_.freq) {
    case Repeat::Freq::Daily: period_ = gap / rule_.interval; break;
    case Repeat::Freq::Weekly: period_ = (from_ - weekMon_) / (7 * (int64_t)rule_.interval); break;
    case Repeat::Freq::Monthly:
    case Repeat::Freq::Yearly: {
        const LocalDate f = LocalDate::fromDays(from_);
        const int64_t months = ((int64_t)f.year - anchor.year) * 12 + (f.month - anchor.month);
        const int64_t step = rule_.freq == Repeat::Freq::Yearly ? 12 * (int64_t)rule_.interval : rule_.interval;
        period_ = months / step;
        if (period_ > 0) --period_;  // clamping can pull a date back a few days
        break;
    }
    case Repeat::Freq::None: break;
    }
}

// The date of `slot` within `period`; false when that slot has no date (a
// weekday not in the mask, a missing 5th weekday).
bool Occurrences::candidate(int64_t period, int slot, LocalDate *out) const
{
    switch (rule_.freq) {
    case Repeat::Freq::None: *out = anchor_; return period == 0;
    case Repeat::Freq::Daily: *out = addDays(anchor_, period * rule_.interval); return true;
    case Repeat::Freq::Weekly: {
        const int wd = kWeekOrder[slot];
        if (!(rule_.days & (1u << wd))) return false;
        *out = LocalDate::fromDays(weekMon_ + period * 7 * rule_.interval + slot);
        return out->days() >= anchor_.days();
    }
    case Repeat::Freq::Monthly:
        if (rule_.nth != 0) {
            const LocalDate m = addMonthsClamped(LocalDate{anchor_.year, anchor_.month, 1}, period * rule_.interval);
            *out = nthWeekday(m.year, m.month, rule_.nth, rule_.weekday);
            return out->valid() && out->days() >= anchor_.days();
        }
        *out = addMonthsClamped(anchor_, period * rule_.interval);
        return true;
    case Repeat::Freq::Yearly: *out = addMonthsClamped(anchor_, period * 12 * rule_.interval); return true;
    }
    return false;
}

bool Occurrences::next(LocalDate *date)
{
    const int slots = rule_.freq == Repeat::Freq::Weekly ? 7 : 1;
    for (int64_t steps = 0; !done_ && steps < kMaxSteps; ++steps) {
        LocalDate d;
        const bool ok = candidate(period_, slot_, &d);
        if (++slot_ == slots) {
            slot_ = 0;
            ++period_;
        }
        if (rule_.freq == Repeat::Freq::None && period_ > 1) done_ = true;
        if (!ok) continue;
        if (!d.valid() || (rule_.until.valid() && d > rule_.until)) {
            done_ = true;
            break;
        }
        ++emitted_;
        if (rule_.count > 0 && emitted_ >= rule_.count) done_ = true;
        if (d.days() < from_) continue;
        *date = d;
        return true;
    }
    done_ = true;
    return false;
}

LocalDate nextOccurrence(const Repeat &rule, const LocalDate &anchor, const LocalDate &after)
{
    Occurrences it(rule, anchor, addDays(after, 1));
    LocalDate d;
    return it.next(&d) ? d : LocalDate{};
}

LocalDate nextDueAfterCompletion(const Repeat &rule, const LocalDate &anchor, const LocalDate &due,
                                 const LocalDate &completed)
{
    if (!rule.repeats()) return {};
    if (!rule.fromCompletion) return nextOccurrence(rule, anchor, due);
    // Restarted at the completion date; its first period is skipped. Weekly
    // keeps its weekdays (or the old due's weekday), monthly-nth its nth.
    Repeat r = rule;
    r.count = 0;
    if (r.freq == Repeat::Freq::Weekly && r.days == 0 && due.valid()) r.days = (uint8_t)(1u << weekday(due));
    LocalDate from;
    switch (r.freq) {
    case Repeat::Freq::Daily: from = addDays(completed, r.interval); break;
    case Repeat::Freq::Weekly: {
        const int64_t mon = completed.days() - (weekday(completed) + 6) % 7;
        from = LocalDate::fromDays(mon + 7 * (int64_t)r.interval);
        break;
    }
    case Repeat::Freq::Monthly:
        if (r.nth != 0) {
            const LocalDate m = addMonthsClamped(LocalDate{completed.year, completed.month, 1}, r.interval);
            from = m;
            break;
        }
        from = addMonthsClamped(completed, r.interval);
        break;
    case Repeat::Freq::Yearly: from = addMonthsClamped(completed, 12 * (int64_t)r.interval); break;
    case Repeat::Freq::None: return {};
    }
    if (r.until.valid() && from > r.until) return {};
    if (r.freq == Repeat::Freq::Daily || (r.freq == Repeat::Freq::Monthly && r.nth == 0) ||
        r.freq == Repeat::Freq::Yearly)
        return from;
    // Weekly / nth weekday: the first matching day from there on.
    Occurrences it(r, from, from);
    LocalDate d;
    return it.next(&d) ? d : LocalDate{};
}

}  // namespace hb::time
