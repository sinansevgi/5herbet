// hb_word task lines, date words, anchors and journal paths.

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_tasks.h"

using namespace hb::word;

namespace hb::word {
std::ostream &operator<<(std::ostream &os, const Day &d) { return os << d.y << "-" << d.m << "-" << d.d; }
}  // namespace hb::word

namespace {

const Day kSat{2026, 10, 17};  // a Saturday

std::string title(const TaskParse &p) { return std::string(p.title.data(), p.title.size()); }

}  // namespace

TEST(tasks_civil_days)
{
    CHECK_EQ(weekday(kSat), 6);
    CHECK_EQ(weekday(Day{1970, 1, 1}), 4);
    CHECK_EQ(addDays(Day{2026, 12, 31}, 1), (Day{2027, 1, 1}));
    CHECK_EQ(addDays(Day{2028, 2, 28}, 1), (Day{2028, 2, 29}));
    CHECK_EQ(addDays(Day{2026, 3, 1}, -1), (Day{2026, 2, 28}));
    CHECK_EQ(daysInMonth(2100, 2), 28);
    CHECK_EQ(daysInMonth(2000, 2), 29);
}

TEST(tasks_relative_days)
{
    TaskParse p = parseTask("call Ali tomorrow", kSat);
    CHECK_EQ(title(p), std::string("call Ali"));
    CHECK(p.hasDate);
    CHECK_EQ(p.date, (Day{2026, 10, 18}));
    CHECK_EQ(p.minutes, -1);

    p = parseTask("Pay rent today", kSat);
    CHECK_EQ(title(p), std::string("Pay rent"));
    CHECK_EQ(p.date, kSat);

    p = parseTask("dentist on Friday", kSat);
    CHECK_EQ(title(p), std::string("dentist"));
    CHECK_EQ(p.date, (Day{2026, 10, 23}));

    p = parseTask("review sat", kSat);  // the same weekday is next week, never today
    CHECK_EQ(p.date, (Day{2026, 10, 24}));

    p = parseTask("report by next mon", kSat);
    CHECK_EQ(title(p), std::string("report"));
    CHECK_EQ(p.date, (Day{2026, 10, 19}));
}

TEST(tasks_absolute_days)
{
    TaskParse p = parseTask("trip 2026-12-01", kSat);
    CHECK_EQ(title(p), std::string("trip"));
    CHECK_EQ(p.date, (Day{2026, 12, 1}));

    p = parseTask("birthday 21 oct", kSat);
    CHECK_EQ(title(p), std::string("birthday"));
    CHECK_EQ(p.date, (Day{2026, 10, 21}));

    p = parseTask("taxes March 3", kSat);  // passed this year: next year
    CHECK_EQ(title(p), std::string("taxes"));
    CHECK_EQ(p.date, (Day{2027, 3, 3}));

    p = parseTask("visa 5 jan 2028", kSat);
    CHECK_EQ(p.date, (Day{2028, 1, 5}));
    CHECK_EQ(title(p), std::string("visa"));

    p = parseTask("party 31/12", kSat);
    CHECK_EQ(p.date, (Day{2026, 12, 31}));
    CHECK_EQ(title(p), std::string("party"));

    p = parseTask("exam 2.11.2026", kSat);
    CHECK_EQ(p.date, (Day{2026, 11, 2}));

    p = parseTask("leap 29 feb", kSat);
    CHECK_EQ(p.date, (Day{2028, 2, 29}));

    p = parseTask("may the force", kSat);  // a month word without a day is just a word
    CHECK(!p.hasDate);
    CHECK_EQ(title(p), std::string("may the force"));
}

TEST(tasks_times)
{
    TaskParse p = parseTask("call Ali tomorrow at 3pm", kSat);
    CHECK_EQ(title(p), std::string("call Ali"));
    CHECK_EQ(p.date, (Day{2026, 10, 18}));
    CHECK_EQ(p.minutes, 15 * 60);

    p = parseTask("standup 09:30", kSat, 8 * 60);
    CHECK_EQ(p.date, kSat);
    CHECK_EQ(p.minutes, 9 * 60 + 30);

    p = parseTask("standup 09:30", kSat, 10 * 60);  // passed: tomorrow
    CHECK_EQ(p.date, (Day{2026, 10, 18}));

    p = parseTask("lunch at noon fri", kSat);
    CHECK_EQ(p.minutes, 12 * 60);
    CHECK_EQ(p.date, (Day{2026, 10, 23}));
    CHECK_EQ(title(p), std::string("lunch"));

    p = parseTask("meet at 15", kSat, -1);
    CHECK_EQ(p.minutes, 15 * 60);

    p = parseTask("buy 15 eggs", kSat);  // a bare number is not a time
    CHECK_EQ(p.minutes, -1);
    CHECK(!p.hasDate);

    p = parseTask("12am check", kSat);
    CHECK_EQ(p.minutes, 0);
}

TEST(tasks_lines_and_anchors)
{
    bool checked = true;
    size_t start = 0;
    CHECK(taskLine("- [ ] call Ali", &checked, &start));
    CHECK(!checked);
    CHECK_EQ(start, (size_t)6);
    CHECK(taskLine("  * [x] done", &checked, nullptr));
    CHECK(checked);
    CHECK(!taskLine("- call Ali", nullptr, nullptr));

    std::string_view id;
    size_t begin = 0;
    CHECK(findAnchor("- [ ] call Ali <!-- todo:t42 -->", &id, &begin));
    CHECK(id == "t42");
    CHECK_EQ(begin, (size_t)14);
    CHECK(!findAnchor("- [ ] call Ali <!-- note -->", &id, &begin));

    CHECK(taskText("- [ ] call Ali <!-- todo:t42 -->") == "call Ali");
    CHECK(taskText("- call Ali") == "call Ali");
    CHECK(taskText("call Ali") == "call Ali");

    CHECK(withAnchor("call Ali", "t1") == "- [ ] call Ali <!-- todo:t1 -->");
    CHECK(withAnchor("  - call Ali ", "t1") == "  - [ ] call Ali <!-- todo:t1 -->");
    CHECK(withAnchor("1. call Ali", "t1") == "- [ ] call Ali <!-- todo:t1 -->");
    CHECK(withAnchor("- [x] old <!-- todo:a -->", "b") == "- [x] old <!-- todo:b -->");

    CHECK(withChecked("- [ ] a <!-- todo:x -->", true) == "- [x] a <!-- todo:x -->");
    CHECK(withChecked("  - [X] a", false) == "  - [ ] a");
    CHECK(withChecked("not a task [ ]", true) == "not a task [ ]");
}

TEST(tasks_journal)
{
    CHECK(journalPath(kSat) == "2026-10-17.md");
    CHECK(journalTitle(kSat) == "# Saturday 17 October 2026");
    CHECK(captureHeading(9, 5) == "## 09:05");
    Day d;
    CHECK(journalDay("2026-10-17.md", &d));
    CHECK_EQ(d, kSat);
    CHECK(!journalDay("2026-13-01.md", &d));
    CHECK(!journalDay("notes.md", &d));
    CHECK(!journalDay("2026-10-17.txt", &d));
}

TEST(tasks_journal_entries)
{
    Vec<JournalEntry> out;
    journalEntries("# Sunday 18 October 2026\n\n## 09:05\nFirst thought.\nMore.\n\n## 14:30\n- [ ] call Ali\n## 18:00\n", out);
    CHECK_EQ(out.size(), (size_t)3);
    CHECK_EQ(std::string(out[0].time), std::string("09:05"));
    CHECK_EQ(std::string(out[0].text), std::string("First thought."));
    CHECK_EQ(std::string(out[1].text), std::string("call Ali"));  // markup prefix stripped
    CHECK_EQ(std::string(out[2].time), std::string("18:00"));
    CHECK_EQ(std::string(out[2].text), std::string(""));  // still empty

    journalEntries("# Title\nWritten elsewhere, no headings\r\n## 7:15\nlater", out);
    CHECK_EQ(out.size(), (size_t)2);
    CHECK_EQ(std::string(out[0].time), std::string(""));
    CHECK_EQ(std::string(out[0].text), std::string("Written elsewhere, no headings"));
    CHECK_EQ(std::string(out[1].time), std::string("07:15"));

    std::string longLine = "## 10:00\n" + std::string(90, 'a') + "\xC3\xA7\xC3\xA7\xC3\xA7";
    journalEntries(longLine, out);
    CHECK_EQ(out.size(), (size_t)1);
    CHECK(hb::word::validUtf8(out[0].text));  // cut on a character boundary
    CHECK_EQ(strlen(out[0].text), (size_t)94);

    journalEntries("", out);
    CHECK(out.empty());
}
