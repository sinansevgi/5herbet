// hb_feed — see hb_feed.h. Pure: no allocation, no I/O.
//
// One scan (hb_xml.h) runs twice: first it only checks the document (and finds the
// root and the encoding), then it runs again handing items to the sink. A
// document that fails the first run delivers nothing (R1).
#include "hb_feed.h"

#include "hb_xml.h"

#include <cstdio>
#include <cstring>
#include <new>

namespace hb::feed {
namespace {

// ---------------------------------------------------------------- utilities

using namespace hb::xml;  // the scanner and its small helpers

struct Named {
    const char *name;
    uint16_t cp;
};
// The five XML names, then the HTML ones feeds use most (R3).
const Named kEntities[] = {
    {"amp", '&'},       {"lt", '<'},        {"gt", '>'},        {"quot", '"'},      {"apos", '\''},
    {"nbsp", 0x00A0},   {"ndash", 0x2013},  {"mdash", 0x2014},  {"hellip", 0x2026}, {"lsquo", 0x2018},
    {"rsquo", 0x2019},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"sbquo", 0x201A},  {"bdquo", 0x201E},
    {"laquo", 0x00AB},  {"raquo", 0x00BB},  {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"copy", 0x00A9},
    {"reg", 0x00AE},    {"trade", 0x2122},  {"middot", 0x00B7}, {"bull", 0x2022},   {"euro", 0x20AC},
    {"pound", 0x00A3},  {"yen", 0x00A5},    {"cent", 0x00A2},   {"deg", 0x00B0},    {"times", 0x00D7},
    {"divide", 0x00F7}, {"plusmn", 0x00B1}, {"frac12", 0x00BD}, {"frac14", 0x00BC}, {"frac34", 0x00BE},
    {"sect", 0x00A7},   {"para", 0x00B6},   {"shy", 0x00AD},    {"thinsp", 0x2009}, {"ensp", 0x2002},
    {"emsp", 0x2003},   {"zwj", 0x200D},    {"zwnj", 0x200C},   {"iexcl", 0x00A1},  {"iquest", 0x00BF},
    {"rarr", 0x2192},   {"larr", 0x2190},   {"uarr", 0x2191},   {"darr", 0x2193},   {"harr", 0x2194},
    {"auml", 0x00E4},   {"ouml", 0x00F6},   {"uuml", 0x00FC},   {"Auml", 0x00C4},   {"Ouml", 0x00D6},
    {"Uuml", 0x00DC},   {"szlig", 0x00DF},  {"eacute", 0x00E9}, {"egrave", 0x00E8}, {"ecirc", 0x00EA},
    {"aacute", 0x00E1}, {"agrave", 0x00E0}, {"acirc", 0x00E2},  {"iacute", 0x00ED}, {"oacute", 0x00F3},
    {"uacute", 0x00FA}, {"ntilde", 0x00F1}, {"ccedil", 0x00E7}, {"Ccedil", 0x00C7}, {"Eacute", 0x00C9},
};

// A bounded UTF-8 buffer: appends stop at the cap, never mid-character.
struct Buf {
    char *p = nullptr;
    size_t cap = 0;  // bytes for text, the terminator excluded
    size_t len = 0;
    bool full = false;

    void init(char *mem, size_t capacity)
    {
        p = mem;
        cap = capacity;
        clear();
    }
    void clear()
    {
        len = 0;
        full = false;
        if (p) p[0] = 0;
    }
    void put(const char *s, size_t n)
    {
        if (full || n == 0) return;
        if (len + n > cap) {
            size_t keep = cap - len;  // < n: s[keep] is the first byte left out
            while (keep > 0 && keep < n && ((unsigned char)s[keep] & 0xC0) == 0x80) --keep;
            n = keep;
            full = true;
        }
        memcpy(p + len, s, n);
        len += n;
        p[len] = 0;
    }
    void putCh(char c) { put(&c, 1); }
    void putLit(const char *s) { put(s, strlen(s)); }
};

// Writes text with whitespace collapsed and breaks merged; cuts at the cap.
struct TextWriter {
    char *out;
    size_t outLen;
    bool oneLine;
    size_t len = 0;
    size_t limit;       // bytes of text allowed, room kept for "…" and the terminator
    int pendingBreak = 0;  // 0, 1 (line) or 2 (paragraph)
    bool pendingSpace = false;
    bool truncated = false;
    int pre = 0;

    TextWriter(char *o, size_t n, bool line) : out(o), outLen(n), oneLine(line)
    {
        limit = n > 4 ? n - 4 : 0;
        if (n > 0) out[0] = 0;
    }

    void raw(const char *s, size_t n)
    {
        if (truncated) return;
        if (len + n > limit) {
            size_t keep = limit - len;
            while (keep > 0 && keep < n && ((unsigned char)s[keep] & 0xC0) == 0x80) --keep;
            n = keep;
            truncated = true;
        }
        memcpy(out + len, s, n);
        len += n;
    }
    void flushPending()
    {
        if (len == 0) {
            pendingBreak = 0;
            pendingSpace = false;
            return;
        }
        if (pendingBreak && !oneLine)
            raw("\n\n", (size_t)pendingBreak);
        else if (pendingBreak || pendingSpace)
            raw(" ", 1);
        pendingBreak = 0;
        pendingSpace = false;
    }
    void brk(int level)
    {
        if (level > pendingBreak) pendingBreak = level;
        pendingSpace = false;
    }
    void space()
    {
        if (!pendingBreak) pendingSpace = true;
    }
    // Text with whitespace collapsed (kept as written inside <pre>).
    void text(const char *s, size_t n)
    {
        size_t i = 0;
        while (i < n && !truncated) {
            const unsigned char c = (unsigned char)s[i];
            const bool nbsp = c == 0xC2 && i + 1 < n && (unsigned char)s[i + 1] == 0xA0;
            if (pre > 0 && (c == '\n' || c == '\r')) {
                if (c == '\r' && i + 1 < n && s[i + 1] == '\n') ++i;
                brk(1);
                ++i;
            } else if (pre == 0 && (isSpace((char)c) || nbsp)) {
                space();
                i += nbsp ? 2 : 1;
            } else if (pre > 0 && c == ' ') {
                flushPending();
                raw(" ", 1);
                ++i;
            } else {
                size_t j = i + 1;
                while (j < n && !isSpace(s[j]) && !((unsigned char)s[j] == 0xC2 && j + 1 < n && (unsigned char)s[j + 1] == 0xA0))
                    ++j;
                flushPending();
                raw(s + i, j - i);
                i = j;
            }
        }
    }
    size_t finish(bool cut)
    {
        if (outLen == 0) return 0;
        if (truncated || cut) {
            if (!oneLine) {
                for (size_t i = len; i >= 2 && i > len / 2; --i)
                    if (out[i - 1] == '\n' && out[i - 2] == '\n') {
                        len = i - 2;
                        break;
                    }
            }
            while (len > 0 && isSpace(out[len - 1])) --len;
            if (len + 3 < outLen) {
                memcpy(out + len, "\xE2\x80\xA6", 3);  // …
                len += 3;
            }
        }
        while (len > 0 && isSpace(out[len - 1])) --len;
        out[len] = 0;
        return len;
    }
};

// ------------------------------------------------------------- HTML → text

bool tagIn(const char *n, size_t len, const char *const *set)
{
    for (; *set; ++set)
        if (eqLitCase(n, len, *set)) return true;
    return false;
}

const char *const kBlock[] = {"p",       "div",     "h1",     "h2",         "h3",   "h4",     "h5",      "h6",
                              "ul",      "ol",      "table",  "blockquote", "pre",  "section", "article", "header",
                              "footer",  "figure",  "figcaption", "dl",     "dd",   "dt",     "main",    "nav",
                              "aside",   "address", "details", "summary",   "hr",   "center", "form",    "fieldset",
                              nullptr};
const char *const kDropped[] = {"script", "style", "svg", "iframe", "object", "template", "head", "noembed", nullptr};

size_t htmlToTextEx(const char *html, size_t n, char *out, size_t outLen, bool oneLine, bool cut)
{
    TextWriter w(out, outLen, oneLine);
    const char *p = html, *end = html + n;
    while (p < end && !w.truncated) {
        if (*p == '<' && p + 1 < end && (isAlpha(p[1]) || p[1] == '/' || p[1] == '!' || p[1] == '?')) {
            if (startsWith(p, end, "<!--")) {
                const char *e = find(p + 4, end, "-->");
                p = e ? e + 3 : end;
                continue;
            }
            const bool closing = p[1] == '/';
            const char *nm = p + (closing ? 2 : 1);
            const char *ne = nm;
            while (ne < end && (isAlpha(*ne) || isDigit(*ne))) ++ne;
            // to the '>' (quotes respected)
            const char *q = ne;
            char quote = 0;
            while (q < end && (quote || *q != '>')) {
                if (quote) {
                    if (*q == quote) quote = 0;
                } else if (*q == '"' || *q == '\'') {
                    quote = *q;
                }
                ++q;
            }
            const size_t nl = (size_t)(ne - nm);
            p = q < end ? q + 1 : end;
            if (nl == 0) continue;  // "<!DOCTYPE", "<?…", "</>"
            if (!closing && tagIn(nm, nl, kDropped)) {
                // skip to the matching end tag
                const char *s = p;
                const char *stop = end;
                while (s + 2 + nl < end) {
                    if (s[0] == '<' && s[1] == '/') {
                        bool same = true;
                        for (size_t i = 0; i < nl; ++i)
                            if (lower(s[2 + i]) != lower(nm[i])) same = false;
                        if (same) {
                            stop = s;
                            break;
                        }
                    }
                    ++s;
                }
                const char *gt = stop < end ? (const char *)memchr(stop, '>', (size_t)(end - stop)) : nullptr;
                p = gt ? gt + 1 : end;
                continue;
            }
            if (eqLitCase(nm, nl, "br")) {
                w.brk(1);
            } else if (eqLitCase(nm, nl, "li")) {
                if (!closing) {
                    w.brk(1);
                    w.flushPending();
                    w.raw("\xE2\x80\xA2 ", 4);  // "• "
                }
            } else if (eqLitCase(nm, nl, "tr")) {
                if (closing) w.brk(1);
            } else if (eqLitCase(nm, nl, "td") || eqLitCase(nm, nl, "th")) {
                if (!closing) w.space();
            } else if (tagIn(nm, nl, kBlock)) {
                if (eqLitCase(nm, nl, "pre")) {
                    if (!closing)
                        ++w.pre;
                    else if (w.pre > 0)
                        --w.pre;
                }
                w.brk(2);
            }
            // every other tag (a, b, i, span, img, …) is dropped, its text kept
            continue;
        }
        if (*p == '&') {
            char u[4];
            size_t ub = 0;
            const size_t used = decodeEntity(p, (size_t)(end - p), u, &ub);
            if (used > 0) {
                w.text(u, ub);
                p += used;
                continue;
            }
        }
        const char *t = p + 1;
        while (t < end && *t != '<' && *t != '&') ++t;
        w.text(p, (size_t)(t - p));
        p = t;
    }
    return w.finish(cut);
}

// ------------------------------------------------------------------- dates

int64_t daysFromCivil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

bool validDate(int y, int mo, int d, int h, int mi, int s)
{
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y < 1900 || y > 9999 || mo < 1 || mo > 12 || d < 1) return false;
    if (d > kDays[mo - 1] + (mo == 2 && leap(y) ? 1 : 0)) return false;
    return h >= 0 && h <= 23 && mi >= 0 && mi <= 59 && s >= 0 && s <= 60;
}

int64_t toUtc(int y, int mo, int d, int h, int mi, int s, int offsetMin)
{
    return daysFromCivil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + s - (int64_t)offsetMin * 60;
}

const char *skipSpace(const char *s)
{
    while (*s && isSpace(*s)) ++s;
    return s;
}

int digits(const char *&s, int maxN, int *v)
{
    int n = 0, x = 0;
    while (n < maxN && isDigit(*s)) {
        x = x * 10 + (*s - '0');
        ++s;
        ++n;
    }
    *v = x;
    return n;
}

}  // namespace

// ------------------------------------------------------------ public parts

size_t decodeEntity(const char *s, size_t len, char *out, size_t *outBytes)
{
    *outBytes = 0;
    if (len < 3 || s[0] != '&') return 0;
    if (s[1] == '#') {
        uint32_t cp = 0;
        size_t i = 2;
        const bool hex = i < len && (s[i] == 'x' || s[i] == 'X');
        if (hex) ++i;
        const size_t start = i;
        while (i < len && i - start < 8) {
            const char c = s[i];
            int v;
            if (isDigit(c))
                v = c - '0';
            else if (hex && lower(c) >= 'a' && lower(c) <= 'f')
                v = lower(c) - 'a' + 10;
            else
                break;
            cp = cp * (hex ? 16 : 10) + (uint32_t)v;
            ++i;
        }
        if (i == start || i >= len || s[i] != ';') return 0;
        *outBytes = putUtf8(cp, out);
        return i + 1;
    }
    size_t i = 1;
    while (i < len && i < 12 && (isAlpha(s[i]) || isDigit(s[i]))) ++i;
    if (i == 1 || i >= len || s[i] != ';') return 0;
    for (const Named &e : kEntities) {
        // the five XML names are matched case-insensitively, the rest exactly (R3)
        const bool five = e.cp == '&' || e.cp == '<' || e.cp == '>' || e.cp == '"' || e.cp == '\'';
        if (five ? eqLitCase(s + 1, i - 1, e.name) : eqLit(s + 1, i - 1, e.name)) {
            *outBytes = putUtf8(e.cp, out);
            return i + 1;
        }
    }
    return 0;
}

size_t htmlToText(const char *html, size_t len, char *out, size_t outLen, bool oneLine)
{
    return htmlToTextEx(html, len, out, outLen, oneLine, false);
}

bool parseRfc822(const char *str, int64_t *utc)
{
    static const char *const kMon[12] = {"jan", "feb", "mar", "apr", "may", "jun",
                                         "jul", "aug", "sep", "oct", "nov", "dec"};
    const char *s = skipSpace(str);
    // optional day name and comma
    if (isAlpha(*s)) {
        while (isAlpha(*s)) ++s;
        if (*s == ',') ++s;
        s = skipSpace(s);
    }
    int d, y, h, mi, sec = 0;
    if (digits(s, 2, &d) == 0) return false;
    s = skipSpace(s);
    if (*s == '-') ++s;
    char m3[3];
    for (int i = 0; i < 3; ++i) {
        if (!isAlpha(s[i])) return false;
        m3[i] = lower(s[i]);
    }
    int mo = 0;
    for (int i = 0; i < 12; ++i)
        if (memcmp(m3, kMon[i], 3) == 0) mo = i + 1;
    if (mo == 0) return false;
    while (isAlpha(*s)) ++s;
    s = skipSpace(s);
    if (*s == '-') ++s;
    const int yd = digits(s, 4, &y);
    if (yd == 2)
        y += y < 50 ? 2000 : 1900;
    else if (yd != 4)
        return false;
    s = skipSpace(s);
    if (digits(s, 2, &h) == 0 || *s != ':') return false;
    ++s;
    if (digits(s, 2, &mi) != 2) return false;
    if (*s == ':') {
        ++s;
        if (digits(s, 2, &sec) != 2) return false;
    }
    s = skipSpace(s);
    int off = 0;
    if (*s == '+' || *s == '-') {
        const int sign = *s == '-' ? -1 : 1;
        ++s;
        int hh, mm;
        const char *t = s;
        if (digits(t, 2, &hh) != 2) return false;
        if (*t == ':') ++t;
        if (digits(t, 2, &mm) != 2) return false;
        off = sign * (hh * 60 + mm);
    } else if (isAlpha(*s)) {
        struct Z {
            const char *n;
            int h;
        };
        static const Z kZones[] = {{"gmt", 0},  {"ut", 0},   {"utc", 0},  {"z", 0},   {"est", -5}, {"edt", -4},
                                   {"cst", -6}, {"cdt", -5}, {"mst", -7}, {"mdt", -6}, {"pst", -8}, {"pdt", -7}};
        const char *e = s;
        while (isAlpha(*e)) ++e;
        bool known = false;
        for (const Z &z : kZones)
            if (eqLitCase(s, (size_t)(e - s), z.n)) {
                off = z.h * 60;
                known = true;
            }
        (void)known;  // an unknown zone name is read as UTC
    }
    if (!validDate(y, mo, d, h, mi, sec)) return false;
    *utc = toUtc(y, mo, d, h, mi, sec > 59 ? 59 : sec, off);
    return true;
}

bool parseRfc3339(const char *str, int64_t *utc)
{
    const char *s = skipSpace(str);
    int y, mo, d, h = 0, mi = 0, sec = 0;
    if (digits(s, 4, &y) != 4 || *s++ != '-') return false;
    if (digits(s, 2, &mo) != 2 || *s++ != '-') return false;
    if (digits(s, 2, &d) != 2) return false;
    int off = 0;
    if (*s == 'T' || *s == 't' || *s == ' ') {
        ++s;
        if (digits(s, 2, &h) != 2 || *s++ != ':') return false;
        if (digits(s, 2, &mi) != 2) return false;
        if (*s == ':') {
            ++s;
            if (digits(s, 2, &sec) != 2) return false;
        }
        if (*s == '.' || *s == ',') {
            ++s;
            while (isDigit(*s)) ++s;
        }
        if (*s == 'Z' || *s == 'z') {
            ++s;
        } else if (*s == '+' || *s == '-') {
            const int sign = *s == '-' ? -1 : 1;
            ++s;
            int hh, mm;
            if (digits(s, 2, &hh) != 2) return false;
            if (*s == ':') ++s;
            if (digits(s, 2, &mm) != 2) return false;
            off = sign * (hh * 60 + mm);
        }
    }
    s = skipSpace(s);
    if (*s != 0) return false;
    if (!validDate(y, mo, d, h, mi, sec)) return false;
    *utc = toUtc(y, mo, d, h, mi, sec > 59 ? 59 : sec, off);
    return true;
}

bool parseDate(const char *s, int64_t *utc)
{
    const char *t = skipSpace(s);
    if (isDigit(t[0]) && isDigit(t[1]) && isDigit(t[2]) && isDigit(t[3]) && t[4] == '-') return parseRfc3339(t, utc);
    return parseRfc822(t, utc);
}

const char *resultText(Result r)
{
    switch (r) {
    case Result::Ok:
        return "Read";
    case Result::NotXml:
        return "This is not a feed (not text)";
    case Result::NotFeed:
        return "This address is not a feed";
    case Result::Broken:
        return "The feed is broken - nothing was changed";
    case Result::TooDeep:
        return "The feed is nested too deeply to read";
    case Result::BadArgs:
        return "The feed could not be read";
    }
    return "?";
}

// ------------------------------------------------------------------ parser

namespace {

enum class Mode : uint8_t { Plain, Html, Xhtml };

struct Parser {
    const char *doc, *end;
    const Sink *sink;
    bool emit = false;
    bool latin1 = false;
    Kind kind = Kind::Rss;
    bool kindKnown = false;

    struct Frame {
        const char *name;  // local name, in the document
        size_t len;
    };
    Frame stack[kMaxDepth];
    int depth = 0;

    // --- emit-pass state
    Buf chanTitle, chanLink;
    Mode chanTitleMode = Mode::Html;
    bool channelSent = false;

    int itemDepth = -1;  // depth of the open item / entry, -1 when none
    Buf title, link, id, author, date, enclUrl, enclType, raw, attrTmp, outTitle, outText;
    Mode titleMode = Mode::Html, rawMode = Mode::Html;
    enum class RawSrc : uint8_t { None, Summary, Content } rawSrc = RawSrc::None;
    int64_t enclLen = 0;
    bool published = false;

    Buf *field = nullptr;  // the buffer the open field collects into
    Mode fieldMode = Mode::Plain;
    int fieldDepth = -1;
    Buf discard;

    void layout(char *s)
    {
        size_t off = 0;
        auto take = [&](Buf &b, size_t cap) {
            b.init(s + off, cap);
            off += cap + 1;
        };
        take(chanTitle, 4 * kMaxTitle);
        take(chanLink, kMaxUrl);
        take(title, 4 * kMaxTitle);
        take(link, kMaxUrl);
        take(id, kMaxUrl);
        take(author, kMaxAuthor);
        take(date, 63);
        take(enclUrl, kMaxUrl);
        take(enclType, 127);
        take(attrTmp, 2 * kMaxUrl);
        take(outTitle, kMaxTitle);
        take(outText, kMaxText + 3);
        take(raw, kMaxRaw);
        discard.init(nullptr, 0);
        discard.full = true;
    }
    static size_t layoutBytes()
    {
        return (4 * kMaxTitle + 1) * 2 + (kMaxUrl + 1) * 4 + (kMaxAuthor + 1) + 64 + 128 + (2 * kMaxUrl + 1) +
               (kMaxTitle + 1) + (kMaxText + 4) + (kMaxRaw + 1);
    }

    // Document bytes → UTF-8 (from ISO-8859-1 / windows-1252 when declared).
    void putDoc(Buf &b, const char *s, size_t n)
    {
        if (!latin1) {
            b.put(s, n);
            return;
        }
        for (size_t i = 0; i < n; ++i) {
            const unsigned char c = (unsigned char)s[i];
            if (c < 0x80) {
                b.putCh((char)c);
            } else {
                char u[4];
                b.put(u, putUtf8(latin1Point(c), u));
            }
        }
    }
    // Text with entities decoded; escape: re-escape '<' and '&' (XHTML text
    // that will be read as HTML again).
    void putText(Buf &b, const char *s, size_t n, bool decode, bool escape)
    {
        const char *p = s, *e = s + n;
        while (p < e) {
            const char *t = p;
            while (t < e && *t != '&' && !(escape && *t == '<')) ++t;
            putDoc(b, p, (size_t)(t - p));
            p = t;
            if (p >= e) break;
            if (*p == '<') {
                b.putLit("&lt;");
                ++p;
                continue;
            }
            char u[4];
            size_t ub = 0;
            const size_t used = decode ? decodeEntity(p, (size_t)(e - p), u, &ub) : 0;
            if (used > 0) {
                if (escape && (u[0] == '<' || u[0] == '&') && ub == 1)
                    b.putLit(u[0] == '<' ? "&lt;" : "&amp;");
                else
                    b.put(u, ub);
                p += used;
            } else {
                if (escape)
                    b.putLit("&amp;");
                else
                    b.putCh('&');
                ++p;
            }
        }
    }

    const Attr *attr(const Attr *a, int n, const char *name) const
    {
        for (int i = 0; i < n; ++i) {
            size_t ll;
            const char *ln = localName(a[i].name, a[i].nlen, &ll);
            if (eqLit(ln, ll, name)) return &a[i];
        }
        return nullptr;
    }
    void attrInto(Buf &b, const Attr *a)
    {
        b.clear();
        if (a) putText(b, a->val, a->vlen, true, false);
    }
    bool attrIs(const Attr *a, int n, const char *name, const char *value)
    {
        const Attr *x = attr(a, n, name);
        return x && eqLitCase(x->val, x->vlen, value);
    }
    // Atom's type attribute → how its text is read; false: not text (skip).
    bool atomMode(const Attr *a, int n, Mode *m)
    {
        const Attr *t = attr(a, n, "type");
        if (attr(a, n, "src")) return false;
        if (!t || eqLitCase(t->val, t->vlen, "text") || eqLitCase(t->val, t->vlen, "text/plain")) {
            *m = Mode::Plain;
            return true;
        }
        if (eqLitCase(t->val, t->vlen, "html") || eqLitCase(t->val, t->vlen, "text/html")) {
            *m = Mode::Html;
            return true;
        }
        if (eqLitCase(t->val, t->vlen, "xhtml") || eqLitCase(t->val, t->vlen, "application/xhtml+xml")) {
            *m = Mode::Xhtml;
            return true;
        }
        return false;
    }

    void openField(Buf &b, Mode m, bool reset = true)
    {
        if (reset) b.clear();
        field = &b;
        fieldMode = m;
        fieldDepth = depth;
    }

    void sendChannel()
    {
        if (channelSent || !emit) return;
        channelSent = true;
        if (!sink->channel) return;
        TextWriter w(outTitle.p, outTitle.cap + 1, true);
        size_t n;
        if (chanTitleMode == Mode::Plain) {
            w.text(chanTitle.p, chanTitle.len);
            n = w.finish(false);
        } else {
            n = htmlToTextEx(chanTitle.p, chanTitle.len, outTitle.p, outTitle.cap + 1, true, false);
        }
        (void)n;
        Channel c{kind, outTitle.p, chanLink.p};
        sink->channel(sink->ctx, c);
    }

    void beginItem()
    {
        sendChannel();
        itemDepth = depth;
        title.clear();
        link.clear();
        id.clear();
        author.clear();
        date.clear();
        enclUrl.clear();
        enclType.clear();
        raw.clear();
        rawSrc = RawSrc::None;
        titleMode = Mode::Html;
        rawMode = Mode::Html;
        enclLen = 0;
        published = false;
    }

    void endItem()
    {
        itemDepth = -1;
        if (!sink->item) return;
        // title
        if (titleMode == Mode::Plain) {
            TextWriter w(outTitle.p, outTitle.cap + 1, true);
            w.text(title.p, title.len);
            w.finish(title.full);
        } else {
            htmlToTextEx(title.p, title.len, outTitle.p, outTitle.cap + 1, true, title.full);
        }
        // text
        if (rawMode == Mode::Plain) {
            TextWriter w(outText.p, outText.cap + 1, false);
            w.text(raw.p, raw.len);
            w.finish(raw.full);
        } else {
            htmlToTextEx(raw.p, raw.len, outText.p, outText.cap + 1, false, raw.full);
        }
        // trim the small fields
        auto trim = [](Buf &b) {
            size_t s = 0;
            while (s < b.len && isSpace(b.p[s])) ++s;
            size_t e = b.len;
            while (e > s && isSpace(b.p[e - 1])) --e;
            memmove(b.p, b.p + s, e - s);
            b.len = e - s;
            b.p[b.len] = 0;
        };
        trim(link);
        trim(id);
        trim(author);
        trim(date);
        trim(enclUrl);
        trim(enclType);
        Item it{};
        it.hasDate = date.len > 0 && parseDate(date.p, &it.dateUtc);
        if (!it.hasDate) it.dateUtc = 0;
        if (id.len == 0) {
            if (link.len > 0) {
                id.put(link.p, link.len);
            } else {
                uint64_t h = 1469598103934665603ull;
                auto mix = [&h](const char *s) {
                    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 1099511628211ull;
                };
                mix(outTitle.p);
                mix("|");
                mix(date.p);
                char hex[20];
                snprintf(hex, sizeof hex, "h%016llx", (unsigned long long)h);
                id.putLit(hex);
            }
        }
        it.id = id.p;
        it.title = outTitle.p;
        it.link = link.p;
        it.author = author.p;
        it.text = outText.p;
        it.enclosureUrl = enclUrl.p;
        it.enclosureType = enclType.p;
        it.enclosureLength = enclLen;
        sink->item(sink->ctx, it);
    }

    // ---- element events (emit pass only)
    void onStart(const char *ln, size_t ll, const Attr *a, int na)
    {
        if (field) {  // markup inside a field
            if (fieldMode != Mode::Plain) {
                field->putCh('<');
                field->put(ln, ll);
                field->putCh('>');
            }
            return;
        }
        const char *parent = depth >= 2 ? stack[depth - 2].name : "";
        const size_t pl = depth >= 2 ? stack[depth - 2].len : 0;

        if (kind == Kind::Opml) {
            if (eqLit(ln, ll, "title") && eqLit(parent, pl, "head")) {
                chanTitleMode = Mode::Plain;
                openField(chanTitle, Mode::Plain);
            } else if (eqLit(ln, ll, "outline")) {
                const Attr *x = attr(a, na, "xmlUrl");
                if (x && x->vlen > 0) {
                    sendChannel();
                    if (sink->outline) {
                        attrInto(enclUrl, x);
                        const Attr *t = attr(a, na, "title");
                        if (!t || t->vlen == 0) t = attr(a, na, "text");
                        attrInto(title, t);
                        TextWriter w(outTitle.p, outTitle.cap + 1, true);
                        w.text(title.p, title.len);
                        w.finish(false);
                        Outline o{outTitle.p, enclUrl.p};
                        sink->outline(sink->ctx, o);
                    }
                }
            }
            return;
        }

        const bool isItem = eqLit(ln, ll, kind == Kind::Atom ? "entry" : "item");
        if (itemDepth < 0) {
            if (isItem) {
                beginItem();
                return;
            }
            const bool chanLevel = kind == Kind::Atom ? eqLit(parent, pl, "feed") : eqLit(parent, pl, "channel");
            if (!chanLevel) return;
            if (eqLit(ln, ll, "title")) {
                Mode m = Mode::Html;
                if (kind == Kind::Atom && !atomMode(a, na, &m)) return;
                chanTitleMode = m;
                openField(chanTitle, m);
            } else if (eqLit(ln, ll, "link")) {
                if (kind == Kind::Atom) {
                    const Attr *rel = attr(a, na, "rel");
                    if ((!rel || eqLitCase(rel->val, rel->vlen, "alternate")) && chanLink.len == 0)
                        attrInto(chanLink, attr(a, na, "href"));
                } else if (!attr(a, na, "href") && chanLink.len == 0) {
                    openField(chanLink, Mode::Plain);  // RSS <link>text</link>; atom:link in RSS has href
                }
            }
            return;
        }

        // inside an item / entry
        if (kind == Kind::Atom) {
            if (eqLit(ln, ll, "title") && depth == itemDepth + 1) {
                Mode m;
                if (atomMode(a, na, &m)) {
                    titleMode = m;
                    openField(title, m);
                }
            } else if (eqLit(ln, ll, "link") && depth == itemDepth + 1) {
                const Attr *rel = attr(a, na, "rel");
                if (!rel || eqLitCase(rel->val, rel->vlen, "alternate")) {
                    if (link.len == 0) attrInto(link, attr(a, na, "href"));
                } else if (eqLitCase(rel->val, rel->vlen, "enclosure") && enclUrl.len == 0) {
                    attrEnclosure(a, na, "href");
                }
            } else if (eqLit(ln, ll, "id") && depth == itemDepth + 1) {
                openField(id, Mode::Plain);
            } else if (eqLit(ln, ll, "published") && depth == itemDepth + 1) {
                published = true;
                openField(date, Mode::Plain);
            } else if (eqLit(ln, ll, "updated") && depth == itemDepth + 1) {
                if (!published) openField(date, Mode::Plain);
            } else if (eqLit(ln, ll, "name") && eqLit(parent, pl, "author")) {
                if (author.len == 0) openField(author, Mode::Plain);
            } else if ((eqLit(ln, ll, "summary") || eqLit(ln, ll, "content")) && depth == itemDepth + 1) {
                const bool content = eqLit(ln, ll, "content");
                if (!content && rawSrc == RawSrc::Content) return;
                Mode m;
                if (!atomMode(a, na, &m)) return;
                rawSrc = content ? RawSrc::Content : RawSrc::Summary;
                rawMode = m;
                openField(raw, m);
            }
            return;
        }
        // RSS 2.0 / RSS 1.0
        if (depth != itemDepth + 1) return;
        if (eqLit(ln, ll, "title")) {
            titleMode = Mode::Html;
            openField(title, Mode::Html);
        } else if (eqLit(ln, ll, "link")) {
            if (!attr(a, na, "href")) openField(link, Mode::Plain);
        } else if (eqLit(ln, ll, "guid")) {
            openField(id, Mode::Plain);
        } else if (eqLit(ln, ll, "pubDate") || eqLit(ln, ll, "date")) {
            if (date.len == 0) openField(date, Mode::Plain);
        } else if (eqLit(ln, ll, "author") || eqLit(ln, ll, "creator")) {
            if (author.len == 0) openField(author, Mode::Plain);
        } else if (eqLit(ln, ll, "description")) {
            if (rawSrc == RawSrc::Content) return;
            rawSrc = RawSrc::Summary;
            rawMode = Mode::Html;
            openField(raw, Mode::Html);
        } else if (eqLit(ln, ll, "encoded")) {
            rawSrc = RawSrc::Content;
            rawMode = Mode::Html;
            openField(raw, Mode::Html);
        } else if (eqLit(ln, ll, "enclosure")) {
            if (enclUrl.len == 0) attrEnclosure(a, na, "url");
        }
    }

    void attrEnclosure(const Attr *a, int na, const char *urlName)
    {
        attrInto(enclUrl, attr(a, na, urlName));
        attrInto(enclType, attr(a, na, "type"));
        enclLen = 0;
        const Attr *l = attr(a, na, "length");
        if (l)
            for (size_t i = 0; i < l->vlen && isDigit(l->val[i]) && enclLen < (int64_t)1e15; ++i)
                enclLen = enclLen * 10 + (l->val[i] - '0');
    }

    void onEnd(const char *ln, size_t ll)
    {
        if (field) {
            if (depth == fieldDepth) {
                field = nullptr;
                fieldDepth = -1;
            } else if (fieldMode != Mode::Plain) {
                field->putLit("</");
                field->put(ln, ll);
                field->putCh('>');
            }
            return;
        }
        if (itemDepth >= 0 && depth == itemDepth) endItem();
    }

    void onText(const char *s, size_t n, bool cdata)
    {
        if (!field) return;
        if (cdata)
            putText(*field, s, n, false, fieldMode == Mode::Xhtml);
        else
            putText(*field, s, n, true, fieldMode == Mode::Xhtml);
    }

    // ---- one run over the document: nesting checked, events when emitting
    Token tok;

    Result run()
    {
        Scanner sc;
        sc.p = doc;
        sc.end = end;
        depth = 0;
        bool rootSeen = false;
        for (;;) {
            const bool first = sc.p == doc;
            switch (sc.next(tok)) {
                case Tok::Eof: return rootSeen && depth == 0 ? Result::Ok : Result::Broken;
                case Tok::Bad: return Result::Broken;
                case Tok::Text:
                    if (depth == 0) {
                        for (size_t i = 0; i < tok.n; ++i)
                            if (!isSpace(tok.s[i])) return Result::Broken;
                    } else if (emit) {
                        onText(tok.s, tok.n, false);
                    }
                    break;
                case Tok::CData:
                    if (depth == 0) return Result::Broken;
                    if (emit) onText(tok.s, tok.n, true);
                    break;
                case Tok::Decl:
                    if (!emit && first && startsWith(tok.s, tok.s + tok.n, "xml")) latin1 = declaresLatin1(tok.s, tok.n);
                    break;
                case Tok::Doctype:
                    if (rootSeen) return Result::Broken;
                    break;
                case Tok::End: {
                    if (depth == 0) return Result::Broken;
                    const Frame &top = stack[depth - 1];
                    if (top.len != tok.n || memcmp(top.name, tok.s, tok.n) != 0) return Result::Broken;
                    if (emit) onEnd(tok.s, tok.n);
                    --depth;
                    break;
                }
                case Tok::Start:
                    if (depth == 0) {
                        if (rootSeen) return Result::Broken;
                        rootSeen = true;
                        if (!emit) {
                            if (eqLit(tok.s, tok.n, "rss") || eqLit(tok.s, tok.n, "RDF")) {
                                kind = Kind::Rss;
                                kindKnown = true;
                            } else if (eqLit(tok.s, tok.n, "feed")) {
                                kind = Kind::Atom;
                                kindKnown = true;
                            } else if (eqLit(tok.s, tok.n, "opml")) {
                                kind = Kind::Opml;
                                kindKnown = true;
                            }
                        }
                    }
                    if (depth >= kMaxDepth) return Result::TooDeep;
                    stack[depth++] = Frame{tok.s, tok.n};
                    if (emit) onStart(tok.s, tok.n, tok.attrs, tok.na);
                    if (tok.selfClose) {
                        if (emit) onEnd(tok.s, tok.n);
                        --depth;
                    }
                    break;
            }
        }
    }
};

}  // namespace

Result parse(const char *doc, size_t len, char *scratch, size_t scratchLen, const Sink &sink)
{
    if (!doc || !scratch || scratchLen < kScratchBytes) return Result::BadArgs;
    static_assert(kScratchBytes >= 300 * 1024, "scratch");
    if (Parser::layoutBytes() > kScratchBytes) return Result::BadArgs;
    // a byte-order mark: UTF-8 skipped, UTF-16 refused
    if (len >= 2 && (((unsigned char)doc[0] == 0xFE && (unsigned char)doc[1] == 0xFF) ||
                     ((unsigned char)doc[0] == 0xFF && (unsigned char)doc[1] == 0xFE)))
        return Result::NotXml;
    if (len >= 3 && (unsigned char)doc[0] == 0xEF && (unsigned char)doc[1] == 0xBB && (unsigned char)doc[2] == 0xBF) {
        doc += 3;
        len -= 3;
    }
    if (memchr(doc, 0, len)) return Result::NotXml;
    size_t i = 0;
    while (i < len && isSpace(doc[i])) ++i;
    if (i == len || doc[i] != '<') return Result::NotXml;

    // Parser is large (the stack of frames); it lives in the caller's scratch
    // tail, not on the task stack.
    static_assert(sizeof(Parser) < 4096, "parser state");
    if (Parser::layoutBytes() + sizeof(Parser) + alignof(Parser) > scratchLen) return Result::BadArgs;
    char *tail = scratch + Parser::layoutBytes();
    tail += (alignof(Parser) - ((uintptr_t)tail % alignof(Parser))) % alignof(Parser);
    Parser *ps = new (tail) Parser{};
    Parser &pr = *ps;
    pr.doc = doc;
    pr.end = doc + len;
    pr.sink = &sink;

    pr.emit = false;
    Result r = pr.run();
    if (r != Result::Ok) return r;
    if (!pr.kindKnown) return Result::NotFeed;

    pr.layout(scratch);
    pr.emit = true;
    r = pr.run();
    if (r == Result::Ok) pr.sendChannel();
    return r;
}

}  // namespace hb::feed
