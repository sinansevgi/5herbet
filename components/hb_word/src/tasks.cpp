// Task lines, date words and the journal (hb_tasks.h). Pure.

#include "hb_tasks.h"

#include <cstdio>
#include <cstring>

#include "hb_markdown.h"

namespace hb::word {

// ---- civil days (Howard Hinnant's algorithms) ---------------------------------------

static int64_t daysFromCivil(int y, int m, int d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static Day civilFromDays(int64_t z)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    const int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    return Day{(int)(yoe + era * 400 + (m <= 2)), m, d};
}

int weekday(Day d)
{
    const int64_t z = daysFromCivil(d.y, d.m, d.d);
    return (int)(z >= -4 ? (z + 4) % 7 : (z + 5) % 7 + 6);
}

Day addDays(Day d, int n) { return civilFromDays(daysFromCivil(d.y, d.m, d.d) + n); }

int daysInMonth(int y, int m)
{
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return kDays[m - 1];
}

static bool before(Day a, Day b)
{
    return daysFromCivil(a.y, a.m, a.d) < daysFromCivil(b.y, b.m, b.d);
}

// ---- date words ---------------------------------------------------------------------

namespace {

constexpr const char *kMonths[12] = {"january", "february", "march",     "april",   "may",      "june",
                                     "july",    "august",   "september", "october", "november", "december"};
constexpr const char *kDays[7] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};

struct Tok {
    size_t a, b;      // bytes in the text
    char low[24];     // lower-cased, trailing , . ; stripped (empty if too long)
    bool used = false;
};

bool isDig(char c) { return c >= '0' && c <= '9'; }

bool allDigits(const char *s, size_t minN, size_t maxN)
{
    const size_t n = strlen(s);
    if (n < minN || n > maxN) return false;
    for (size_t i = 0; i < n; ++i)
        if (!isDig(s[i])) return false;
    return true;
}

// "oct", "october", "sept" -> 1..12; 0 if not a month.
int monthWord(const char *w)
{
    const size_t n = strlen(w);
    if (n < 3) return 0;
    for (int i = 0; i < 12; ++i)
        if (strncmp(kMonths[i], w, n) == 0 && n <= strlen(kMonths[i])) return i + 1;
    return 0;
}

// "fri", "friday", "tues", "thurs" -> 0..6 (Sunday 0); -1 if not a day.
int dayWord(const char *w)
{
    const size_t n = strlen(w);
    if (n < 3) return -1;
    for (int i = 0; i < 7; ++i)
        if (strncmp(kDays[i], w, n) == 0 && n <= strlen(kDays[i])) return i;
    return -1;
}

// "15:00", "3pm", "3:30pm", "15" (only after "at"), "noon" -> minutes; -1.
int timeWord(const char *w, bool afterAt)
{
    if (strcmp(w, "noon") == 0) return 12 * 60;
    if (strcmp(w, "midnight") == 0) return 0;
    int h = 0, m = 0;
    size_t i = 0;
    const size_t n = strlen(w);
    if (i >= n || !isDig(w[i])) return -1;
    while (i < n && isDig(w[i]) && i < 2) h = h * 10 + (w[i++] - '0');
    bool colon = false;
    if (i < n && (w[i] == ':' || w[i] == '.')) {
        colon = true;
        ++i;
        if (i + 2 > n || !isDig(w[i]) || !isDig(w[i + 1])) return -1;
        m = (w[i] - '0') * 10 + (w[i + 1] - '0');
        i += 2;
    }
    int ampm = 0;
    if (i + 2 == n && (w[i + 1] == 'm') && (w[i] == 'a' || w[i] == 'p')) {
        ampm = w[i] == 'a' ? 1 : 2;
        i += 2;
    }
    if (i != n) return -1;
    if (!colon && ampm == 0 && !afterAt) return -1;
    if (ampm != 0) {
        if (h < 1 || h > 12) return -1;
        if (h == 12) h = 0;
        if (ampm == 2) h += 12;
    }
    if (h > 23 || m > 59) return -1;
    return h * 60 + m;
}

bool validDay(int y, int m, int d) { return m >= 1 && m <= 12 && d >= 1 && d <= daysInMonth(y, m); }

// The next date with this month/day on or after today.
Day nextMonthDay(int m, int d, Day today)
{
    Day c{today.y, m, d};
    if (!validDay(c.y, m, d) || before(c, today)) {
        for (int k = 1; k <= 8; ++k)
            if (validDay(today.y + k, m, d)) return Day{today.y + k, m, d};
    }
    return c;
}

}  // namespace

TaskParse parseTask(std::string_view text, Day today, int nowMinutes)
{
    Tok toks[48];
    int nt = 0;
    size_t i = 0;
    while (i < text.size() && nt < 48) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        if (i >= text.size()) break;
        Tok &t = toks[nt++];
        t.a = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '\t') ++i;
        t.b = i;
        size_t n = t.b - t.a;
        size_t keep = n;
        while (keep > 0 && strchr(",;!?", text[t.a + keep - 1]) != nullptr) --keep;
        // A trailing '.' ends a sentence, unless the word is "21.10."
        if (keep > 0 && text[t.a + keep - 1] == '.' && !(keep >= 2 && isDig(text[t.a + keep - 2]) &&
                                                          memchr(text.data() + t.a, '.', keep - 1) != nullptr))
            --keep;
        if (keep >= sizeof(t.low)) {
            t.low[0] = 0;
        } else {
            for (size_t k = 0; k < keep; ++k) t.low[k] = (char)(text[t.a + k] | ((text[t.a + k] >= 'A' && text[t.a + k] <= 'Z') ? 0x20 : 0));
            t.low[keep] = 0;
        }
    }

    TaskParse out;
    auto useLead = [&](int k) {  // "on fri", "by tomorrow", "next mon", "at 3pm"
        if (k > 0 && !toks[k - 1].used) {
            const char *w = toks[k - 1].low;
            if (strcmp(w, "on") == 0 || strcmp(w, "by") == 0 || strcmp(w, "at") == 0 || strcmp(w, "next") == 0 ||
                strcmp(w, "due") == 0) {
                toks[k - 1].used = true;
                // "by next mon", "on next fri"
                const char *w2 = k > 1 && !toks[k - 2].used ? toks[k - 2].low : "";
                if (strcmp(w, "next") == 0 && (strcmp(w2, "on") == 0 || strcmp(w2, "by") == 0 || strcmp(w2, "due") == 0))
                    toks[k - 2].used = true;
            }
        }
    };
    auto setDate = [&](Day d) {
        out.hasDate = true;
        out.date = d;
    };

    for (int k = 0; k < nt; ++k) {
        Tok &t = toks[k];
        const char *w = t.low;
        if (w[0] == 0 || t.used) continue;
        if (!out.hasDate) {
            if (strcmp(w, "today") == 0 || strcmp(w, "tod") == 0) {
                setDate(today);
                t.used = true;
                useLead(k);
                continue;
            }
            if (strcmp(w, "tomorrow") == 0 || strcmp(w, "tmrw") == 0 || strcmp(w, "tmr") == 0) {
                setDate(addDays(today, 1));
                t.used = true;
                useLead(k);
                continue;
            }
            const int wd = dayWord(w);
            if (wd >= 0) {
                int ahead = (wd - weekday(today) + 7) % 7;
                if (ahead == 0) ahead = 7;
                setDate(addDays(today, ahead));
                t.used = true;
                useLead(k);
                continue;
            }
            // 2026-10-21
            int y, m, d;
            char tail;
            if (strlen(w) == 10 && sscanf(w, "%4d-%2d-%2d%c", &y, &m, &d, &tail) == 3 && validDay(y, m, d)) {
                setDate(Day{y, m, d});
                t.used = true;
                useLead(k);
                continue;
            }
            // 21/10, 21.10, 21/10/2027
            if (isDig(w[0]) && (strchr(w, '/') != nullptr || strchr(w, '.') != nullptr)) {
                const char sep = strchr(w, '/') != nullptr ? '/' : '.';
                int dd = 0, mm = 0, yy = 0;
                char fmt2[16], fmt3[16];
                snprintf(fmt2, sizeof(fmt2), "%%d%c%%d%%c", sep);
                snprintf(fmt3, sizeof(fmt3), "%%d%c%%d%c%%d%%c", sep, sep);
                char c1 = 0;
                const int n3 = sscanf(w, fmt3, &dd, &mm, &yy, &c1);
                if (n3 == 3 && yy >= 2000 && yy < 2200 && validDay(yy, mm, dd)) {
                    setDate(Day{yy, mm, dd});
                    t.used = true;
                    useLead(k);
                    continue;
                }
                dd = mm = 0;
                c1 = 0;
                const int n2 = sscanf(w, fmt2, &dd, &mm, &c1);
                if ((n2 == 2 || (n2 == 3 && c1 == sep)) && validDay(2000, mm, dd)) {
                    setDate(nextMonthDay(mm, dd, today));
                    t.used = true;
                    useLead(k);
                    continue;
                }
            }
            // 21 oct [2027] / oct 21 [2027]
            const int mon = monthWord(w);
            if (mon > 0) {
                int day = -1, at = -1;
                if (k > 0 && !toks[k - 1].used && allDigits(toks[k - 1].low, 1, 2)) {
                    day = atoi(toks[k - 1].low);
                    at = k - 1;
                } else if (k + 1 < nt && allDigits(toks[k + 1].low, 1, 2)) {
                    day = atoi(toks[k + 1].low);
                    at = k + 1;
                }
                if (day > 0 && validDay(2000, mon, day)) {
                    t.used = toks[at].used = true;
                    const int last = at > k ? at : k;
                    if (last + 1 < nt && allDigits(toks[last + 1].low, 4, 4)) {
                        const int yy = atoi(toks[last + 1].low);
                        if (validDay(yy, mon, day)) {
                            toks[last + 1].used = true;
                            setDate(Day{yy, mon, day});
                        } else {
                            setDate(nextMonthDay(mon, day, today));
                        }
                    } else {
                        setDate(nextMonthDay(mon, day, today));
                    }
                    useLead(at < k ? at : k);
                    continue;
                }
            }
        }
        if (out.minutes < 0) {
            const bool afterAt = k > 0 && !toks[k - 1].used && strcmp(toks[k - 1].low, "at") == 0;
            const int mins = timeWord(w, afterAt);
            if (mins >= 0) {
                out.minutes = mins;
                t.used = true;
                if (afterAt) toks[k - 1].used = true;
                continue;
            }
        }
    }
    if (out.minutes >= 0 && !out.hasDate) {
        setDate(nowMinutes >= 0 && out.minutes <= nowMinutes ? addDays(today, 1) : today);
    }

    for (int k = 0; k < nt; ++k) {
        if (toks[k].used) continue;
        if (!out.title.empty()) out.title += ' ';
        out.title.append(text.data() + toks[k].a, toks[k].b - toks[k].a);
    }
    // A sentence's last punctuation stays with the last kept word only.
    while (!out.title.empty() && strchr(",;", out.title.back()) != nullptr) out.title.pop_back();
    return out;
}

// ---- task lines ---------------------------------------------------------------------

bool taskLine(std::string_view line, bool *checked, size_t *textStart)
{
    MdState st;
    const LineInfo info = classify(line, st);
    if (info.block != Block::Check && info.block != Block::Checked) return false;
    if (checked != nullptr) *checked = info.block == Block::Checked;
    if (textStart != nullptr) *textStart = info.prefix;
    return true;
}

bool findAnchor(std::string_view line, std::string_view *id, size_t *begin)
{
    static constexpr std::string_view kOpen = "<!-- todo:";
    const size_t a = line.rfind(kOpen);
    if (a == std::string_view::npos) return false;
    const size_t close = line.find("-->", a);
    if (close == std::string_view::npos) return false;
    std::string_view v = line.substr(a + kOpen.size(), close - a - kOpen.size());
    while (!v.empty() && v.back() == ' ') v.remove_suffix(1);
    if (v.empty()) return false;
    if (id != nullptr) *id = v;
    if (begin != nullptr) {
        size_t b = a;
        while (b > 0 && line[b - 1] == ' ') --b;
        *begin = b;
    }
    return true;
}

static std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

std::string_view taskText(std::string_view line)
{
    size_t start = 0;
    if (!taskLine(line, nullptr, &start)) {
        MdState st;
        const LineInfo info = classify(line, st);
        if (info.listItem() || info.block == Block::Quote || info.heading()) start = info.prefix;
    }
    size_t end = line.size();
    size_t ab;
    if (findAnchor(line, nullptr, &ab) && ab >= start) end = ab;
    return trim(line.substr(start, end - start));
}

Str withAnchor(std::string_view line, std::string_view id)
{
    size_t ab;
    std::string_view body = line;
    if (findAnchor(line, nullptr, &ab)) body = line.substr(0, ab);
    while (!body.empty() && body.back() == ' ') body.remove_suffix(1);

    Str out;
    MdState st;
    const LineInfo info = classify(body, st);
    if (info.block == Block::Check || info.block == Block::Checked) {
        out.assign(body.data(), body.size());
    } else if (info.block == Block::Bullet || info.block == Block::Numbered) {
        size_t k = 0;
        while (k < body.size() && (body[k] == ' ' || body[k] == '\t')) ++k;
        out.assign(body.data(), k);
        out += "- [ ] ";
        const std::string_view rest = body.substr(info.prefix);
        out.append(rest.data(), rest.size());
    } else {
        out = restyle(body, Block::Check);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out += " <!-- todo:";
    out.append(id.data(), id.size());
    out += " -->";
    return out;
}

Str withChecked(std::string_view line, bool checked)
{
    Str out(line.data(), line.size());
    MdState st;
    const LineInfo info = classify(line, st);
    if (info.block != Block::Check && info.block != Block::Checked) return out;
    // The box is the 3 bytes before the blank that ends the prefix: "[ ]".
    const size_t box = line.find('[');
    if (box != std::string_view::npos && box + 2 < line.size()) out[box + 1] = checked ? 'x' : ' ';
    return out;
}

// ---- journal ------------------------------------------------------------------------

Str journalPath(Day d)
{
    char buf[40];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d.md", d.y, d.m, d.d);
    return Str(buf);
}

Str journalTitle(Day d)
{
    static const char *const kDayName[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *const kMonName[12] = {"January", "February", "March",     "April",   "May",      "June",
                                             "July",    "August",   "September", "October", "November", "December"};
    char buf[64];
    snprintf(buf, sizeof(buf), "# %s %d %s %d", kDayName[weekday(d)], d.d, kMonName[(d.m - 1) % 12], d.y);
    return Str(buf);
}

Str captureHeading(int hour, int minute)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "## %02d:%02d", hour % 24, minute % 60);
    return Str(buf);
}

bool journalDay(std::string_view name, Day *out)
{
    if (name.size() != 13 || name.substr(10) != ".md") return false;
    int y, m, d;
    char buf[14];
    memcpy(buf, name.data(), 13);
    buf[13] = 0;
    char tail;
    if (sscanf(buf, "%4d-%2d-%2d.m%c", &y, &m, &d, &tail) != 4 || tail != 'd') return false;
    if (buf[4] != '-' || buf[7] != '-' || !validDay(y, m, d)) return false;
    if (out != nullptr) *out = Day{y, m, d};
    return true;
}

static void copyCut(char *dst, size_t size, std::string_view src)
{
    size_t n = src.size() < size - 1 ? src.size() : size - 1;
    while (n > 0 && n < src.size() && ((unsigned char)src[n] & 0xC0) == 0x80) --n;  // not inside a character
    memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

// "## 14:05" (or "## 9:05") -> "14:05"; false for any other line.
static bool entryHeading(std::string_view line, char out[6])
{
    if (line.size() < 7 || line.substr(0, 3) != "## ") return false;
    std::string_view t = trim(line.substr(3));
    if (t.size() == 4) {
        if (!isDig(t[0]) || t[1] != ':' || !isDig(t[2]) || !isDig(t[3])) return false;
        snprintf(out, 6, "0%c:%c%c", t[0], t[2], t[3]);
        return true;
    }
    if (t.size() != 5 || !isDig(t[0]) || !isDig(t[1]) || t[2] != ':' || !isDig(t[3]) || !isDig(t[4])) return false;
    memcpy(out, t.data(), 5);
    out[5] = '\0';
    return true;
}

void journalEntries(std::string_view doc, Vec<JournalEntry> &out)
{
    out.clear();
    bool open = false;      // an entry waiting for its first line
    bool preamble = false;  // text before the first heading has been taken
    size_t start = 0;
    MdState st;
    while (start <= doc.size()) {
        size_t end = doc.find('\n', start);
        if (end == std::string_view::npos) end = doc.size();
        std::string_view line = doc.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        start = end + 1;
        JournalEntry e{};
        if (entryHeading(line, e.time)) {
            out.push_back(e);
            open = true;
            continue;
        }
        const LineInfo info = classify(line, st);
        if (info.block == Block::Blank || info.block == Block::H1 || info.block == Block::Fence ||
            info.block == Block::Rule)
            continue;
        if (open) {
            copyCut(out.back().text, sizeof out.back().text, trim(line.substr(info.prefix)));
            open = false;
        } else if (out.empty() && !preamble) {
            copyCut(e.text, sizeof e.text, trim(line.substr(info.prefix)));
            out.push_back(e);
            preamble = true;
        }
        if (end == doc.size()) break;
    }
}

}  // namespace hb::word
