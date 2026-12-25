// Web desk's JSON (hb_web_api.h; docs/apps/web-apps.md §7, §10).

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_web_api.h"

using namespace hb::webapi;
using namespace hb::time;

namespace {

hb::json::Doc js(const std::string &s) { return hb::json::parse(s.c_str(), s.size()); }

EntryDraft entry()
{
    EntryDraft d;
    strcpy(d.title, "Dentist");
    d.date = {2026, 12, 24};
    d.start = 870;
    d.minutes = 45;
    return d;
}

std::string refused(const std::string &fields)
{
    EntryDraft d = entry();
    const char *why = entryFromJson(js(fields).get(), &d);
    return why ? why : "";
}

std::string refusedTodo(const std::string &fields)
{
    TodoDraft d;
    strcpy(d.title, "Milk");
    const char *why = todoFromJson(js(fields).get(), &d);
    return why ? why : "";
}

std::string q(const std::string &key, const std::string &v) { return "{\"" + key + "\":\"" + v + "\"}"; }

}  // namespace

TEST(web_api_entry_fields)
{
    CHECK_EQ(refused("{}"), std::string());
    CHECK_EQ(refused(q("title", std::string(127, 'a'))), std::string());
    CHECK(!refused(q("title", std::string(128, 'a'))).empty());
    CHECK(!refused(q("title", "  ")).empty());
    CHECK(!refused(q("title", "a\\nb")).empty());
    CHECK(!refused("{\"title\":5}").empty());
    CHECK_EQ(refused(q("note", std::string(510, 'a') + "\\n")), std::string());
    CHECK(!refused(q("note", std::string(512, 'a'))).empty());
    for (const char *bad : {"", "2026-02-30", "2026-1-1", "1969-12-31", "2200-01-01", "x"}) CHECK(!refused(q("date", bad)).empty());
    CHECK_EQ(refused(q("date", "2028-02-29")), std::string());
    for (const char *bad : {"", "24:00", "9:00", "12:60"}) CHECK(!refused(q("start", bad)).empty());
    CHECK_EQ(refused("{\"minutes\":10080}"), std::string());
    CHECK(!refused("{\"minutes\":10081}").empty());
    CHECK(!refused("{\"minutes\":-1}").empty());
    CHECK(!refused("{\"minutes\":1.5}").empty());
    CHECK(!refused("{\"minutes\":1e300}").empty());
    CHECK(!refused("{\"days\":0}").empty());
    CHECK(!refused("{\"days\":61}").empty());
    CHECK(!refused("{\"repeat\":9}").empty());
    CHECK(!refused("{\"repeat\":-1}").empty());
    CHECK(!refused("{\"repeat\":1,\"until\":\"2026-12-23\"}").empty());
    CHECK_EQ(refused("{\"repeat\":1,\"until\":\"2026-12-24\"}"), std::string());
    CHECK(!refused("{\"remind\":9}").empty());                    // SameDay on a timed entry
    CHECK_EQ(refused("{\"timed\":false,\"remind\":9}"), std::string());
    CHECK(!refused("{\"timed\":1}").empty());
    CHECK(!refused("[]").empty());
    EntryDraft d = entry();
    CHECK(entryFromJson(nullptr, &d) != nullptr);
}

TEST(web_api_custom_is_kept_never_made)
{
    CHECK(!refused("{\"repeat\":8}").empty());
    CHECK(!refused("{\"remind\":10}").empty());
    EntryDraft d = entry();
    d.repeat = RepeatPreset::Custom;
    d.remind = RemindPreset::Custom;
    CHECK(entryFromJson(js("{\"title\":\"New\",\"repeat\":8,\"remind\":10}").get(), &d) == nullptr);
    CHECK(d.repeat == RepeatPreset::Custom && d.remind == RemindPreset::Custom);
    CHECK(entryFromJson(js("{\"repeat\":0,\"remind\":0}").get(), &d) == nullptr);
    CHECK(d.repeat == RepeatPreset::None && d.remind == RemindPreset::None);
}

TEST(web_api_todo_fields)
{
    CHECK_EQ(refusedTodo("{\"due\":\"\"}"), std::string());
    CHECK(!refusedTodo("{\"repeat\":1}").empty());  // nothing to count from
    CHECK_EQ(refusedTodo("{\"repeat\":1,\"due\":\"2026-12-24\"}"), std::string());
    CHECK(!refusedTodo("{\"repeat\":2,\"due\":\"2026-12-24\"}").empty());  // Weekdays: not for to-dos
    CHECK(!refusedTodo("{\"priority\":0}").empty());
    CHECK(!refusedTodo("{\"priority\":4}").empty());
    CHECK(!refusedTodo("{\"timeKind\":3}").empty());
    CHECK(!refusedTodo(q("list", std::string(48, 'x'))).empty());
    TodoDraft d;
    strcpy(d.title, "Milk");
    d.due = {2026, 12, 24};
    d.timeKind = TodoTime::By;
    d.remind = RemindPreset::Min10;
    CHECK(todoFromJson(js("{\"due\":\"\"}").get(), &d) == nullptr);
    CHECK(d.timeKind == TodoTime::None && d.remind == RemindPreset::None);
}

TEST(web_api_habit_and_note_fields)
{
    HabitDraft h;
    CHECK(habitFromJson(js("{}").get(), &h) != nullptr);
    CHECK(habitFromJson(js("{\"name\":\"Walk\",\"days\":0}").get(), &h) != nullptr);
    CHECK(habitFromJson(js("{\"name\":\"Walk\",\"days\":128}").get(), &h) != nullptr);
    CHECK(habitFromJson(js("{\"name\":\"Walk\",\"days\":62}").get(), &h) == nullptr);
    CHECK_EQ((int)h.days, 62);
    NoteDraft n;
    CHECK(noteFromJson(js("{\"text\":\"\"}").get(), &n) != nullptr);
    CHECK(noteFromJson(js(q("text", std::string(256, 'n'))).get(), &n) != nullptr);
    CHECK(noteFromJson(js("{\"text\":\"a\\nb\",\"pinned\":false}").get(), &n) == nullptr);
    CHECK(!n.pinned);
}

TEST(web_api_roundtrip)
{
    EntryDraft a = entry();
    strcpy(a.title, "\"Çay\" <script>alert(1)</script> \\ 🙂");
    strcpy(a.note, "one\ntwo\tthree");
    a.repeat = RepeatPreset::Weekly;
    a.until = {2027, 1, 31};
    a.remind = RemindPreset::Hour1;
    a.zone = 7;
    const hb::json::Doc j(toJson(a));
    const hb::json::Text t = hb::json::print(j.get());
    EntryDraft b = entry();
    b.zone = 7;  // the page never sees the zone: the record's own stays
    CHECK(entryFromJson(js(t.get()).get(), &b) == nullptr);
    CHECK(sameDraft(a, b));

    TodoDraft c, d;
    strcpy(c.title, "Milk");
    strcpy(c.list, "Shop");
    c.due = {2026, 12, 25};
    c.priority = 1;
    c.repeat = RepeatPreset::Daily;
    c.fromCompletion = false;
    c.timeKind = TodoTime::At;
    c.time = 605;
    c.remind = RemindPreset::Min5;
    const hb::json::Doc k(toJson(c));
    CHECK(todoFromJson(k.get(), &d) == nullptr);
    CHECK(sameDraft(c, d));
}

TEST(web_api_clean_text)
{
    CHECK(cleanText("çay 🙂", 64, false));
    CHECK(!cleanText("a\tb", 64, false));
    CHECK(cleanText("a\tb\n", 64, true));
    CHECK(!cleanText("a\r\n", 64, true));
    CHECK(!cleanText("\x7f", 64, true));
    CHECK(!cleanText("\xC3", 64, true));          // cut
    CHECK(!cleanText("\xC0\xAF", 64, true));      // overlong
    CHECK(!cleanText("\xED\xA0\x80", 64, true));  // surrogate
    CHECK(!cleanText("\xF4\x90\x80\x80", 64, true));
    CHECK(cleanText("abc", 4, false));
    CHECK(!cleanText("abcd", 4, false));
}

TEST(web_api_day_range)
{
    LocalDate a, b;
    CHECK(dayRange("2026-12-01", "2027-01-11", &a, &b));  // 42 days
    CHECK(!dayRange("2026-12-01", "2027-01-12", &a, &b));
    CHECK(!dayRange("2026-12-02", "2026-12-01", &a, &b));
    CHECK(!dayRange("", "2026-12-01", &a, &b));
}

TEST(web_api_sheet)
{
    hb::sheet::Sheet s;
    CHECK(cellsFromJson(js("[[0,0,\"2\"],[1,0,\"3\"],[2,0,\"=SUM(A1:A2)\"],[0,1,\"a,\\\"b\"]]").get(), &s, false) == nullptr);
    CHECK_EQ(s.value(2, 0).num, 5.0);
    const hb::json::Doc j(sheetToJson(s, false));
    CHECK_EQ((int)hb::json::num(j.get(), "rows", 0), 3);
    const cJSON *cells = hb::json::array(j.get(), "cells");
    CHECK_EQ(cJSON_GetArraySize(cells), 4);
    const cJSON *last = cJSON_GetArrayItem(cells, 3);
    CHECK_EQ(std::string(cJSON_GetArrayItem(last, 2)->valuestring), std::string("=SUM(A1:A2)"));
    CHECK_EQ(std::string(cJSON_GetArrayItem(last, 3)->valuestring), std::string("5"));
    // One bad cell: none is set.
    CHECK(cellsFromJson(js("[[0,0,\"9\"],[999,0,\"1\"]]").get(), &s, false) != nullptr);
    CHECK(cellsFromJson(js("[[0,0,\"9\"],[0,26,\"1\"]]").get(), &s, false) != nullptr);
    CHECK(cellsFromJson(js("[[0,0,\"9\"],[0,1]]").get(), &s, false) != nullptr);
    CHECK(cellsFromJson(js("[7]").get(), &s, false) != nullptr);
    CHECK(cellsFromJson(js("{}").get(), &s, false) != nullptr);
    CHECK_EQ(s.value(0, 0).num, 2.0);
    CHECK(cellsFromJson(js("[[0,0,\"\"]]").get(), &s, false) == nullptr);
    CHECK_EQ(s.value(2, 0).num, 3.0);
}

TEST(web_api_sheet_decimal_comma)
{
    hb::sheet::Sheet s;
    CHECK(cellsFromJson(js("[[0,0,\"2,5\"],[1,0,\"=ROUND(A1;0)+0,5\"]]").get(), &s, true) == nullptr);
    CHECK_EQ(s.value(0, 0).num, 2.5);
    CHECK_EQ(std::string(s.input(1, 0)), std::string("=ROUND(A1,0)+0.5"));
    const hb::json::Doc j(sheetToJson(s, true));
    const cJSON *first = cJSON_GetArrayItem(hb::json::array(j.get(), "cells"), 0);
    CHECK_EQ(std::string(cJSON_GetArrayItem(first, 2)->valuestring), std::string("2,5"));
    CHECK_EQ(std::string(cJSON_GetArrayItem(first, 3)->valuestring), std::string("2,5"));
}
