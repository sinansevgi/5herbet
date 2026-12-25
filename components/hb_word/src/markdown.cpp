// Markdown classes for the document mode (hb_markdown.h). Pure.
//
// Not a full CommonMark parser: block styles are decided line by line (no
// setext headings, no lazy continuation), and emphasis uses CommonMark's
// flanking rules with a simple delimiter stack. Good enough to draw what the
// user types; the file itself is never rewritten by this code.

#include "hb_markdown.h"

#include <cstring>

namespace hb::word {

static bool isBlank(char c) { return c == ' ' || c == '\t'; }
static bool isDigit(char c) { return c >= '0' && c <= '9'; }
static bool isAlnum(unsigned char c)
{
    return c >= 0x80 || isDigit((char)c) || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z');
}
static bool isPunct(char c) { return c > ' ' && c < 0x7F && !isAlnum((unsigned char)c); }

static bool allBlank(std::string_view s)
{
    for (char c : s)
        if (!isBlank(c)) return false;
    return true;
}

// ---- blocks -------------------------------------------------------------------------

LineInfo classify(std::string_view line, MdState &st)
{
    LineInfo info;
    size_t i = 0;
    int ind = 0;
    while (i < line.size() && isBlank(line[i])) {
        ind += line[i] == '\t' ? 4 : 1;
        ++i;
    }
    info.indent = (uint8_t)(ind > 255 ? 255 : ind);
    const std::string_view rest = line.substr(i);

    if (st.fence != 0) {
        size_t n = 0;
        while (n < rest.size() && rest[n] == st.fence) ++n;
        if (ind < 4 && n >= st.fenceLen && allBlank(rest.substr(n))) {
            st = MdState{};
            info.block = Block::Fence;
        } else {
            info.block = Block::Code;
        }
        return info;
    }
    if (rest.empty() || allBlank(rest)) {
        info.block = Block::Blank;
        return info;
    }
    if (ind < 4 && (rest[0] == '`' || rest[0] == '~')) {
        size_t n = 0;
        while (n < rest.size() && rest[n] == rest[0]) ++n;
        if (n >= 3 && (rest[0] == '~' || rest.substr(n).find('`') == std::string_view::npos)) {
            st.fence = rest[0];
            st.fenceLen = (uint8_t)(n > 255 ? 255 : n);
            info.block = Block::Fence;
            return info;
        }
    }
    if (ind < 4 && rest[0] == '#') {
        size_t n = 0;
        while (n < rest.size() && rest[n] == '#') ++n;
        if (n <= 6 && (n == rest.size() || isBlank(rest[n]))) {
            size_t p = n;
            while (p < rest.size() && isBlank(rest[p])) ++p;
            info.block = (Block)((int)Block::H1 + (int)n - 1);
            info.prefix = (uint16_t)(i + p);
            return info;
        }
    }
    if (ind < 4 && (rest[0] == '-' || rest[0] == '*' || rest[0] == '_')) {
        int count = 0;
        bool other = false;
        for (char c : rest) {
            if (c == rest[0]) {
                ++count;
            } else if (!isBlank(c)) {
                other = true;
                break;
            }
        }
        if (!other && count >= 3) {
            info.block = Block::Rule;
            return info;
        }
    }
    if (rest[0] == '>') {
        size_t p = 1;
        if (p < rest.size() && rest[p] == ' ') ++p;
        info.block = Block::Quote;
        info.prefix = (uint16_t)(i + p);
        return info;
    }
    if ((rest[0] == '-' || rest[0] == '*' || rest[0] == '+') && (rest.size() == 1 || isBlank(rest[1]))) {
        size_t p = rest.size() == 1 ? 1 : 2;
        info.block = Block::Bullet;
        const std::string_view box = rest.substr(p);
        if (box.size() >= 3 && box[0] == '[' && box[2] == ']' && (box.size() == 3 || isBlank(box[3]))) {
            if (box[1] == ' ') {
                info.block = Block::Check;
                p += box.size() == 3 ? 3 : 4;
            } else if (box[1] == 'x' || box[1] == 'X') {
                info.block = Block::Checked;
                p += box.size() == 3 ? 3 : 4;
            }
        }
        info.prefix = (uint16_t)(i + p);
        return info;
    }
    if (isDigit(rest[0])) {
        size_t n = 0;
        int num = 0;
        while (n < rest.size() && n < 9 && isDigit(rest[n])) num = num * 10 + (rest[n++] - '0');
        if (n < rest.size() && (rest[n] == '.' || rest[n] == ')') && (n + 1 == rest.size() || isBlank(rest[n + 1]))) {
            info.block = Block::Numbered;
            info.number = num;
            info.prefix = (uint16_t)(i + n + (n + 1 == rest.size() ? 1 : 2));
            return info;
        }
    }
    if (rest[0] == '|') {
        info.block = Block::Table;
        return info;
    }
    info.block = Block::Body;
    return info;
}

// ---- inline spans -------------------------------------------------------------------

namespace {

constexpr uint8_t kProtected = kCode | kHidden;  // emphasis does not look inside

struct Delim {
    uint16_t pos;
    uint8_t len;
    char ch;
    bool canClose;
};

void mark(uint8_t *st, size_t a, size_t b, uint8_t bits)
{
    for (size_t k = a; k < b; ++k) st[k] |= bits;
}

// Code spans, comments, escapes, links and wiki links. `prot` marks bytes the
// emphasis pass must not read as delimiters (escaped characters, urls).
void firstPass(std::string_view s, size_t from, uint8_t *st, uint8_t *prot)
{
    size_t i = from;
    size_t skipAt = std::string_view::npos, skipTo = 0;  // a link's "](url)"
    while (i < s.size()) {
        if (i == skipAt) {
            i = skipTo;
            skipAt = std::string_view::npos;
            continue;
        }
        const char c = s[i];
        if (c == '\\' && i + 1 < s.size() && isPunct(s[i + 1])) {
            st[i] |= kMarkup;
            prot[i + 1] = 1;  // the escaped character is plain text
            i += 2;
            continue;
        }
        if (c == '`') {
            size_t n = 0;
            while (i + n < s.size() && s[i + n] == '`') ++n;
            // A closing run of exactly n backticks.
            size_t j = i + n;
            size_t close = std::string_view::npos;
            while (j < s.size()) {
                if (s[j] != '`') {
                    ++j;
                    continue;
                }
                size_t m = 0;
                while (j + m < s.size() && s[j + m] == '`') ++m;
                if (m == n) {
                    close = j;
                    break;
                }
                j += m;
            }
            if (close == std::string_view::npos) {
                i += n;
                continue;
            }
            mark(st, i, i + n, kCode | kMarkup);
            mark(st, i + n, close, kCode);
            mark(st, close, close + n, kCode | kMarkup);
            i = close + n;
            continue;
        }
        if (c == '<' && s.substr(i, 4) == "<!--") {
            const size_t end = s.find("-->", i + 4);
            if (end != std::string_view::npos) {
                // The blanks before a comment that ends the line go with it.
                size_t a = i;
                if (s.find_first_not_of(' ', end + 3) == std::string_view::npos)
                    while (a > from && s[a - 1] == ' ') --a;
                mark(st, a, end + 3, kHidden);
                i = end + 3;
                continue;
            }
        }
        if (c == '[' && i + 1 < s.size() && s[i + 1] == '[') {
            const size_t end = s.find("]]", i + 2);
            if (end != std::string_view::npos && end > i + 2) {
                mark(st, i, i + 2, kMarkup);
                mark(st, i + 2, end, kWiki);
                mark(st, end, end + 2, kMarkup);
                mark(prot, i + 2, end, 1);
                i = end + 2;
                continue;
            }
        }
        if (c == '[' && skipAt == std::string_view::npos) {
            const size_t close = s.find(']', i + 1);
            if (close != std::string_view::npos && close + 1 < s.size() && s[close + 1] == '(') {
                const size_t paren = s.find(')', close + 2);
                if (paren != std::string_view::npos) {
                    st[i] |= kMarkup;
                    mark(st, i + 1, close, kLink);
                    mark(st, close, paren + 1, kMarkup);
                    mark(prot, close, paren + 1, 1);
                    // The link text is scanned on (it may hold code); the url is not.
                    skipAt = close;
                    skipTo = paren + 1;
                    ++i;
                    continue;
                }
            }
        }
        ++i;
    }
}

void emphasis(std::string_view s, size_t from, uint8_t *st, const uint8_t *prot)
{
    Delim stack[32];
    int top = 0;
    size_t i = from;
    while (i < s.size()) {
        const char c = s[i];
        if ((st[i] & (kProtected | kMarkup)) || prot[i] || (c != '*' && c != '_' && c != '~')) {
            ++i;
            continue;
        }
        size_t n = 0;
        while (i + n < s.size() && s[i + n] == c && !(st[i + n] & (kProtected | kMarkup)) && !prot[i + n]) ++n;
        if (n == 0) {
            ++i;
            continue;
        }
        const unsigned char before = i > from ? (unsigned char)s[i - 1] : ' ';
        const unsigned char after = i + n < s.size() ? (unsigned char)s[i + n] : ' ';
        bool canOpen = !isBlank((char)after) && after != ' ';
        bool canClose = !isBlank((char)before) && before != ' ';
        if (c == '_') {
            canOpen = canOpen && !isAlnum(before);
            canClose = canClose && !isAlnum(after);
        }
        if (c == '~' && n != 2) {
            i += n;
            continue;
        }
        size_t pos = i;
        size_t len = n;
        if (canClose) {
            for (int k = top - 1; k >= 0 && len > 0; --k) {
                Delim &o = stack[k];
                if (o.ch != c) continue;
                const size_t use = c == '~' ? 2 : (o.len >= 2 && len >= 2 ? 2 : 1);
                const uint8_t bit = c == '~' ? kStrike : (use == 2 ? kBold : kItalic);
                const size_t openEnd = o.pos + o.len;
                mark(st, openEnd - use, openEnd, kMarkup | bit);
                mark(st, openEnd, pos, bit);
                mark(st, pos, pos + use, kMarkup | bit);
                o.len = (uint8_t)(o.len - use);
                pos += use;
                len -= use;
                top = o.len > 0 ? k + 1 : k;  // openers above the match are dropped
                if (o.len > 0) ++k;           // the same opener may close again (***x***)
            }
        }
        if (len > 0 && canOpen && top < 32) stack[top++] = Delim{(uint16_t)pos, (uint8_t)len, c, canClose};
        i += n;
    }
}

}  // namespace

void spans(std::string_view line, const LineInfo &info, Vec<Span> &out)
{
    out.clear();
    if (line.empty()) return;
    if (line.size() > 0xFFFF) {
        out.push_back(Span{0, 0xFFFF, 0});
        return;
    }
    const uint16_t n = (uint16_t)line.size();
    if (info.block == Block::Code) {
        out.push_back(Span{0, n, kCode});
        return;
    }
    if (info.block == Block::Fence || info.block == Block::Rule) {
        out.push_back(Span{0, n, kMarkup});
        return;
    }

    uint8_t small[2 * 256];
    Vec<uint8_t> big;
    uint8_t *st = small;
    if (n > 256) {
        big.assign(2 * (size_t)n, 0);
        st = big.data();
    } else {
        memset(small, 0, 2 * (size_t)n);
    }
    uint8_t *prot = st + n;
    const size_t from = info.prefix;
    mark(st, 0, from, kMarkup);
    if (info.block == Block::Table) {
        for (size_t k = 0; k < n; ++k)
            if (line[k] == '|') st[k] |= kMarkup;
    }
    if (info.heading()) {  // closing #s ("## Plan ##") are markup too
        size_t e = n;
        while (e > from && line[e - 1] == ' ') --e;
        size_t h = e;
        while (h > from && line[h - 1] == '#') --h;
        if (h < e && (h == from || line[h - 1] == ' ')) {
            while (h > from && line[h - 1] == ' ') --h;
            mark(st, h, n, kMarkup);
        }
    }
    firstPass(line, from, st, prot);
    emphasis(line, from, st, prot);

    uint16_t start = 0;
    for (uint16_t k = 1; k <= n; ++k) {
        if (k == n || st[k] != st[start]) {
            out.push_back(Span{start, k, st[start]});
            start = k;
        }
    }
}

// ---- outline, words, styles ---------------------------------------------------------

void outline(const Text &t, Vec<Heading> &out)
{
    out.clear();
    MdState st;
    for (int i = 0; i < t.lineCount(); ++i) {
        const LineInfo info = classify(t.line(i), st);
        if (info.heading()) out.push_back(Heading{i, (int)info.block - (int)Block::H1 + 1});
    }
}

bool outlineHasChildren(const Vec<Heading> &heads, int i)
{
    return i >= 0 && i + 1 < (int)heads.size() && heads[(size_t)i + 1].level > heads[(size_t)i].level;
}

int outlineParent(const Vec<Heading> &heads, int i)
{
    if (i < 0 || i >= (int)heads.size()) return -1;
    for (int k = i - 1; k >= 0; --k)
        if (heads[(size_t)k].level < heads[(size_t)i].level) return k;
    return -1;
}

void outlineRows(const Vec<Heading> &heads, const Vec<uint8_t> &folded, Vec<int> &out)
{
    out.clear();
    int hideDeeperThan = 0;  // 0: nothing hidden; else hide levels > this
    for (int i = 0; i < (int)heads.size(); ++i) {
        const int lv = heads[(size_t)i].level;
        if (hideDeeperThan != 0) {
            if (lv > hideDeeperThan) continue;
            hideDeeperThan = 0;
        }
        out.push_back(i);
        if (i < (int)folded.size() && folded[(size_t)i] && outlineHasChildren(heads, i)) hideDeeperThan = lv;
    }
}

std::string_view headingText(std::string_view line)
{
    size_t i = 0;
    while (i < line.size() && isBlank(line[i])) ++i;
    while (i < line.size() && line[i] == '#') ++i;
    while (i < line.size() && isBlank(line[i])) ++i;
    size_t e = line.size();
    while (e > i && isBlank(line[e - 1])) --e;
    size_t h = e;
    while (h > i && line[h - 1] == '#') --h;
    if (h < e && (h == i || isBlank(line[h - 1]))) {
        e = h;
        while (e > i && isBlank(line[e - 1])) --e;
    }
    return line.substr(i, e - i);
}

size_t wordCount(const Text &t)
{
    size_t words = 0;
    MdState st;
    for (int li = 0; li < t.lineCount(); ++li) {
        const std::string_view line = t.line(li);
        const LineInfo info = classify(line, st);
        if (info.block == Block::Fence || info.block == Block::Rule) continue;
        size_t i = info.prefix;
        bool inWord = false, counted = false;
        while (i < line.size()) {
            if (line.substr(i, 4) == "<!--") {
                const size_t end = line.find("-->", i + 4);
                if (end != std::string_view::npos) {
                    i = end + 3;
                    inWord = false;
                    continue;
                }
            }
            const unsigned char c = (unsigned char)line[i];
            if (isBlank((char)c)) {
                inWord = false;
            } else {
                if (!inWord) counted = false;
                inWord = true;
                if (!counted && isAlnum(c)) {
                    ++words;
                    counted = true;
                }
            }
            ++i;
        }
    }
    return words;
}

Str restyle(std::string_view line, Block to)
{
    MdState st;
    const LineInfo info = classify(line, st);
    std::string_view content = line;
    if (info.block != Block::Fence && info.block != Block::Code && info.block != Block::Rule &&
        info.block != Block::Table && info.block != Block::Blank)
        content = line.substr(info.prefix);
    else if (info.block == Block::Blank)
        content = std::string_view();
    if (info.block == Block::Body) {  // drop the indent a plain paragraph may carry
        size_t k = 0;
        while (k < content.size() && isBlank(content[k])) ++k;
        content = content.substr(k);
    }

    Str out;
    const bool keepIndent = info.listItem() && (to == Block::Bullet || to == Block::Numbered ||
                                                to == Block::Check || to == Block::Checked);
    if (keepIndent) {
        size_t k = 0;
        while (k < line.size() && isBlank(line[k])) ++k;
        out.append(line.data(), k);
    }
    switch (to) {
        case Block::H1: out += "# "; break;
        case Block::H2: out += "## "; break;
        case Block::H3: out += "### "; break;
        case Block::H4: out += "#### "; break;
        case Block::H5: out += "##### "; break;
        case Block::H6: out += "###### "; break;
        case Block::Bullet: out += "- "; break;
        case Block::Numbered: out += "1. "; break;
        case Block::Check: out += "- [ ] "; break;
        case Block::Checked: out += "- [x] "; break;
        case Block::Quote: out += "> "; break;
        default: break;
    }
    out.append(content.data(), content.size());
    return out;
}

Str continuation(std::string_view line)
{
    MdState st;
    const LineInfo info = classify(line, st);
    if (!info.listItem() && info.block != Block::Quote) return Str();
    if (allBlank(line.substr(info.prefix))) return Str();
    size_t k = 0;
    while (k < line.size() && isBlank(line[k])) ++k;
    Str out(line.data(), k);
    switch (info.block) {
        case Block::Bullet:
        case Block::Check:
        case Block::Checked:
            out += line[k];
            out += info.block == Block::Bullet ? " " : " [ ] ";
            break;
        case Block::Numbered: {
            char buf[16];
            size_t d = k;
            while (d < line.size() && isDigit(line[d])) ++d;
            snprintf(buf, sizeof(buf), "%d%c ", info.number + 1, line[d]);
            out += buf;
            break;
        }
        case Block::Quote: out += "> "; break;
        default: break;
    }
    return out;
}

}  // namespace hb::word
