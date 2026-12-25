// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_habits.h"

#include <algorithm>

namespace hb::time {

using namespace hb::json;

const char *Habit::id() const { return str(node, "id", ""); }
const char *Habit::title() const { return str(node, "name", ""); }
const char *Note::id() const { return str(node, "id", ""); }
const char *Note::title() const { return str(node, "text", ""); }

void parseHabit(cJSON *node, Habit *h)
{
    *h = Habit{};
    h->node = node;
    bool ok = true;
    if (const cJSON *days = array(node, "days"); days != nullptr) {
        uint8_t mask = 0;
        const cJSON *v;
        cJSON_ArrayForEach(v, days)
        {
            const int wd = cJSON_IsString(v) ? parseWeekday(v->valuestring) : -1;
            if (wd < 0) ok = false;
            else mask |= (uint8_t)(1u << wd);
        }
        h->days = mask;
    }
    const cJSON *v;
    cJSON_ArrayForEach(v, array(node, "done"))
    {
        LocalDate d;
        if (cJSON_IsString(v) && parseDate(v->valuestring, &d)) h->done.push_back(d);
    }
    std::sort(h->done.begin(), h->done.end());
    h->done.erase(std::unique(h->done.begin(), h->done.end()), h->done.end());
    parseDate(str(node, "created", ""), &h->created);
    h->ok = ok && h->days != 0;
}

void parseNote(cJSON *node, Note *n)
{
    *n = Note{};
    n->node = node;
    n->pinned = !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(node, "pinned"));
    parseInstant(str(node, "created", ""), &n->created);
    n->ok = true;
}

bool habitDue(const Habit &h, const LocalDate &d) { return d.valid() && (h.days & (1u << weekday(d))) != 0; }

bool habitDone(const Habit &h, const LocalDate &d) { return std::binary_search(h.done.begin(), h.done.end(), d); }

void habitSet(Habits &book, Habit &h, const LocalDate &d, bool done, const LocalDate &today)
{
    Vec<LocalDate> dates = h.done;
    const auto at = std::lower_bound(dates.begin(), dates.end(), d);
    const bool has = at != dates.end() && *at == d;
    if (done && !has) dates.insert(at, d);
    if (!done && has) dates.erase(at);
    const LocalDate oldest = addDays(today, -kHabitKeepDays);
    cJSON *arr = cJSON_CreateArray();
    if (arr == nullptr) return;
    for (const LocalDate &x : dates) {
        if (x < oldest) continue;
        char buf[16];
        formatDateIso(buf, sizeof buf, x);
        cJSON_AddItemToArray(arr, cJSON_CreateString(buf));
    }
    if (cJSON_GetObjectItemCaseSensitive(h.node, "done") != nullptr)
        cJSON_ReplaceItemInObjectCaseSensitive(h.node, "done", arr);
    else
        cJSON_AddItemToObject(h.node, "done", arr);
    book.changed(h);
}

int habitStreak(const Habit &h, const LocalDate &today)
{
    if (!h.ok) return 0;
    LocalDate d = today;
    if (habitDue(h, d) && !habitDone(h, d)) d = addDays(d, -1);  // today is still open
    int n = 0;
    for (int i = 0; i < kHabitKeepDays; ++i, d = addDays(d, -1)) {
        if (!habitDue(h, d)) continue;
        if (!habitDone(h, d)) break;
        ++n;
    }
    return n;
}

}  // namespace hb::time
