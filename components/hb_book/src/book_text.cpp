#include "hb_book_text.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "hb_feed.h"
#include "hb_xml.h"

namespace hb::book {

using namespace hb::xml;

uint32_t charAt(const char *s, size_t n, size_t i, int *len)
{
    const unsigned char c = (unsigned char)s[i];
    *len = 1;
    if (c < 0x80) return c;
    const int l = c >= 0xF0 && c < 0xF8 ? 4 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
    if (l == 0 || i + (size_t)l > n) return 0xFFFD;
    uint32_t cp = c & (0x7Fu >> l);
    for (int k = 1; k < l; ++k) {
        const unsigned char d = (unsigned char)s[i + (size_t)k];
        if ((d & 0xC0) != 0x80) return 0xFFFD;
        cp = cp << 6 | (d & 0x3F);
    }
    *len = l;
    return cp;
}

namespace {

// A letter and the mark after it as one letter: text made on a Mac often has
// them apart, and no font here draws a mark on its own. 0: no such letter.
uint32_t compose(uint32_t base, uint32_t mark)
{
    static constexpr struct {
        char base;
        uint16_t mark, letter;
    } kLetters[] = {
    {'A', 0x300, 0xC0}, {'E', 0x300, 0xC8}, {'I', 0x300, 0xCC}, {'O', 0x300, 0xD2}, {'U', 0x300, 0xD9},
    {'a', 0x300, 0xE0}, {'e', 0x300, 0xE8}, {'i', 0x300, 0xEC}, {'o', 0x300, 0xF2}, {'u', 0x300, 0xF9},
    {'A', 0x301, 0xC1}, {'C', 0x301, 0x106}, {'E', 0x301, 0xC9}, {'I', 0x301, 0xCD}, {'L', 0x301, 0x139},
    {'N', 0x301, 0x143}, {'O', 0x301, 0xD3}, {'R', 0x301, 0x154}, {'S', 0x301, 0x15A}, {'U', 0x301, 0xDA},
    {'Y', 0x301, 0xDD}, {'Z', 0x301, 0x179}, {'a', 0x301, 0xE1}, {'c', 0x301, 0x107}, {'e', 0x301, 0xE9},
    {'i', 0x301, 0xED}, {'l', 0x301, 0x13A}, {'n', 0x301, 0x144}, {'o', 0x301, 0xF3}, {'r', 0x301, 0x155},
    {'s', 0x301, 0x15B}, {'u', 0x301, 0xFA}, {'y', 0x301, 0xFD}, {'z', 0x301, 0x17A}, {'A', 0x302, 0xC2},
    {'C', 0x302, 0x108}, {'E', 0x302, 0xCA}, {'G', 0x302, 0x11C}, {'H', 0x302, 0x124}, {'I', 0x302, 0xCE},
    {'J', 0x302, 0x134}, {'O', 0x302, 0xD4}, {'S', 0x302, 0x15C}, {'U', 0x302, 0xDB}, {'W', 0x302, 0x174},
    {'Y', 0x302, 0x176}, {'a', 0x302, 0xE2}, {'c', 0x302, 0x109}, {'e', 0x302, 0xEA}, {'g', 0x302, 0x11D},
    {'h', 0x302, 0x125}, {'i', 0x302, 0xEE}, {'j', 0x302, 0x135}, {'o', 0x302, 0xF4}, {'s', 0x302, 0x15D},
    {'u', 0x302, 0xFB}, {'w', 0x302, 0x175}, {'y', 0x302, 0x177}, {'A', 0x303, 0xC3}, {'I', 0x303, 0x128},
    {'N', 0x303, 0xD1}, {'O', 0x303, 0xD5}, {'U', 0x303, 0x168}, {'a', 0x303, 0xE3}, {'i', 0x303, 0x129},
    {'n', 0x303, 0xF1}, {'o', 0x303, 0xF5}, {'u', 0x303, 0x169}, {'A', 0x304, 0x100}, {'E', 0x304, 0x112},
    {'I', 0x304, 0x12A}, {'O', 0x304, 0x14C}, {'U', 0x304, 0x16A}, {'a', 0x304, 0x101}, {'e', 0x304, 0x113},
    {'i', 0x304, 0x12B}, {'o', 0x304, 0x14D}, {'u', 0x304, 0x16B}, {'A', 0x306, 0x102}, {'E', 0x306, 0x114},
    {'G', 0x306, 0x11E}, {'I', 0x306, 0x12C}, {'O', 0x306, 0x14E}, {'U', 0x306, 0x16C}, {'a', 0x306, 0x103},
    {'e', 0x306, 0x115}, {'g', 0x306, 0x11F}, {'i', 0x306, 0x12D}, {'o', 0x306, 0x14F}, {'u', 0x306, 0x16D},
    {'C', 0x307, 0x10A}, {'E', 0x307, 0x116}, {'G', 0x307, 0x120}, {'I', 0x307, 0x130}, {'Z', 0x307, 0x17B},
    {'c', 0x307, 0x10B}, {'e', 0x307, 0x117}, {'g', 0x307, 0x121}, {'z', 0x307, 0x17C}, {'A', 0x308, 0xC4},
    {'E', 0x308, 0xCB}, {'I', 0x308, 0xCF}, {'O', 0x308, 0xD6}, {'U', 0x308, 0xDC}, {'Y', 0x308, 0x178},
    {'a', 0x308, 0xE4}, {'e', 0x308, 0xEB}, {'i', 0x308, 0xEF}, {'o', 0x308, 0xF6}, {'u', 0x308, 0xFC},
    {'y', 0x308, 0xFF}, {'A', 0x30A, 0xC5}, {'U', 0x30A, 0x16E}, {'a', 0x30A, 0xE5}, {'u', 0x30A, 0x16F},
    {'O', 0x30B, 0x150}, {'U', 0x30B, 0x170}, {'o', 0x30B, 0x151}, {'u', 0x30B, 0x171}, {'C', 0x30C, 0x10C},
    {'D', 0x30C, 0x10E}, {'E', 0x30C, 0x11A}, {'L', 0x30C, 0x13D}, {'N', 0x30C, 0x147}, {'R', 0x30C, 0x158},
    {'S', 0x30C, 0x160}, {'T', 0x30C, 0x164}, {'Z', 0x30C, 0x17D}, {'c', 0x30C, 0x10D}, {'d', 0x30C, 0x10F},
    {'e', 0x30C, 0x11B}, {'l', 0x30C, 0x13E}, {'n', 0x30C, 0x148}, {'r', 0x30C, 0x159}, {'s', 0x30C, 0x161},
    {'t', 0x30C, 0x165}, {'z', 0x30C, 0x17E}, {'C', 0x327, 0xC7}, {'G', 0x327, 0x122}, {'K', 0x327, 0x136},
    {'L', 0x327, 0x13B}, {'N', 0x327, 0x145}, {'R', 0x327, 0x156}, {'S', 0x327, 0x15E}, {'T', 0x327, 0x162},
    {'c', 0x327, 0xE7}, {'g', 0x327, 0x123}, {'k', 0x327, 0x137}, {'l', 0x327, 0x13C}, {'n', 0x327, 0x146},
    {'r', 0x327, 0x157}, {'s', 0x327, 0x15F}, {'t', 0x327, 0x163}, {'A', 0x328, 0x104}, {'E', 0x328, 0x118},
    {'I', 0x328, 0x12E}, {'U', 0x328, 0x172}, {'a', 0x328, 0x105}, {'e', 0x328, 0x119}, {'i', 0x328, 0x12F},
    {'u', 0x328, 0x173},
    };
    for (const auto &l : kLetters)
        if ((uint32_t)l.base == base && l.mark == mark) return l.letter;
    return 0;
}

bool in(const Token &t, std::initializer_list<const char *> set)
{
    for (const char *x : set)
        if (eqLitCase(t.s, t.n, x)) return true;
    return false;
}

struct Builder {
    Chapter &c;
    bool open = false;      // a paragraph is being written
    bool blank = false;     // a blank is owed before the next word
    uint8_t blankMarks = 0; // the marks where it was
    bool nextTight = false;
    int bold = 0, italic = 0, quote = 0, pre = 0, centre = 0, svg = 0;
    ParaKind heading = ParaKind::Body;  // H1–H3 inside one
    struct List {
        bool numbered;
        int n;
    };
    List lists[8];
    int depth = 0;       // lists open (deeper than 8 counts, unnumbered)
    bool item = false;   // the next paragraph is a list item's first
    bool itemBody = false;
    int cell = 0;        // cells seen in this row; -1 outside a row
    int link = -1;

    explicit Builder(Chapter &ch) : c(ch) { cell = -1; }

    uint8_t marks() const { return (uint8_t)((bold > 0 ? kBoldMark : 0) | (italic > 0 ? kItalicMark : 0)); }

    void close()
    {
        if (!open) return;
        open = false;
        blank = false;
        Para &p = c.paras.back();
        while (c.text.size() > p.start && c.text.back() == ' ') c.text.pop_back();
        if (c.text.size() == p.start && p.kind != ParaKind::Picture && p.kind != ParaKind::Rule) {
            c.paras.pop_back();  // nothing in it
            nextTight = false;
            return;
        }
        p.end = (uint32_t)c.text.size();
        while (!c.spans.empty() && c.spans.back().end > p.end) {
            if (c.spans.back().start >= p.end) c.spans.pop_back();
            else c.spans.back().end = p.end;
        }
        c.text.push_back('\n');
    }

    void begin()
    {
        if (open) return;
        Para p;
        p.start = p.end = (uint32_t)c.text.size();
        p.kind = heading != ParaKind::Body ? heading
                 : pre > 0                 ? ParaKind::Pre
                 : item                    ? ParaKind::Item
                 : quote > 0               ? ParaKind::Quote
                                           : ParaKind::Body;
        const int ind = quote + (depth > 0 ? depth : 0);
        p.indent = (uint8_t)(ind > 6 ? 6 : ind);
        p.centred = centre > 0;
        p.tight = nextTight && !c.paras.empty();
        nextTight = false;
        c.paras.push_back(p);
        open = true;
        blank = false;
        if (item) {
            item = false;
            char mark[16] = "\xE2\x80\xA2 ";  // •
            const int d = depth - 1;
            if (d >= 0 && d < 8 && lists[d].numbered) snprintf(mark, sizeof mark, "%d. ", ++lists[d].n);
            c.text.append(mark);
        }
    }

    void raw(const char *s, size_t n) { raw(s, n, marks()); }
    void raw(const char *s, size_t n, uint8_t m)
    {
        if (c.text.size() + n > Chapter::kMaxText || c.paras.size() >= Chapter::kMaxParas ||
            c.spans.size() >= Chapter::kMaxSpans) {
            c.cut = true;
            return;
        }
        const uint32_t a = (uint32_t)c.text.size();
        c.text.append(s, n);
        if (!m) return;
        if (!c.spans.empty() && c.spans.back().end == a && c.spans.back().marks == m) c.spans.back().end = a + (uint32_t)n;
        else c.spans.push_back({a, a + (uint32_t)n, m});
    }

    void owe()
    {
        if (!open || blank || c.text.back() == ' ') return;
        blank = true;
        blankMarks = 0;
    }

    void put(uint32_t cp)
    {
        if (cp == 0xAD || cp == 0xFEFF || (cp >= 0x200B && cp <= 0x200F) || cp == 0x2060) return;  // unseen
        if (cp < 0x20 && cp != '\t' && cp != '\n' && cp != '\r') return;
        if (pre > 0 && (cp == '\n' || cp == '\r')) {
            if (cp == '\r') return;
            if (!open) begin();
            const bool empty = c.text.size() == c.paras.back().start;
            if (empty) c.text.push_back('\xC2'), c.text.push_back('\xA0');  // keeps an empty line
            close();
            nextTight = true;
            return;
        }
        if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x3000) {
            if (pre > 0) {
                begin();
                raw(cp == '\t' ? "    " : " ", cp == '\t' ? 4 : 1);
            } else if (open && !blank) {
                blank = true;
                blankMarks = marks();
            }
            return;
        }
        if (cp >= 0x300 && cp <= 0x36F) {
            if (!open || blank || c.text.size() == c.paras.back().start) return;
            const uint32_t one = compose((uint8_t)c.text.back(), cp);
            if (!one) return;  // left out: a box would read worse
            c.text.pop_back();
            for (Span &s : c.spans)
                if (s.end > c.text.size()) s.end = (uint32_t)c.text.size();
            while (!c.spans.empty() && c.spans.back().start >= c.spans.back().end) c.spans.pop_back();
            cp = one;
        }
        // Circled digits, common in technical books and in none of our fonts.
        const int circled = cp >= 0x2460 && cp <= 0x2473   ? (int)cp - 0x2460 + 1
                            : cp >= 0x2776 && cp <= 0x2793 ? ((int)cp - 0x2776) % 10 + 1
                                                           : 0;
        if (circled) {
            char t[8];
            snprintf(t, sizeof t, "(%d)", circled);
            for (const char *p = t; *p; ++p) put((uint8_t)*p);
            return;
        }
        if (cp == 0x202F) cp = 0xA0;
        if (cp == 0x2011) cp = '-';
        begin();
        if (blank) {
            blank = false;
            if (c.text.size() > c.paras.back().start) raw(" ", 1, blankMarks & marks());
        }
        char u[4];
        raw(u, putUtf8(cp, u));
    }

    void text(const char *s, size_t n, bool entities)
    {
        for (size_t i = 0; i < n && !c.cut;) {
            if (entities && s[i] == '&') {
                char u[4];
                size_t ub = 0;
                const size_t used = hb::feed::decodeEntity(s + i, n - i, u, &ub);
                if (used) {
                    int l;
                    put(charAt(u, ub, 0, &l));
                    i += used;
                    continue;
                }
            }
            int l;
            const uint32_t cp = charAt(s, n, i, &l);
            put(cp);
            i += (size_t)l;
        }
    }

    Str attrText(const Attr *a)
    {
        Str s;
        if (!a) return s;
        for (size_t i = 0; i < a->vlen && s.size() < 1024;) {
            char u[4];
            size_t ub = 0;
            const size_t used = a->val[i] == '&' ? hb::feed::decodeEntity(a->val + i, a->vlen - i, u, &ub) : 0;
            if (used) {
                s.append(u, ub);
                i += used;
            } else {
                s.push_back(isSpace(a->val[i]) ? ' ' : a->val[i]);
                ++i;
            }
        }
        return s;
    }

    void picture(const Attr *src, const Attr *alt)
    {
        if (!src || c.pictures.size() >= Chapter::kMaxPictures) return;
        close();
        begin();
        Para &p = c.paras.back();
        p.kind = ParaKind::Picture;
        p.picture = (int32_t)c.pictures.size();
        c.text.push_back(' ');  // so that it has a place of its own
        Picture pic;
        pic.href = attrText(src);
        pic.alt = attrText(alt);
        c.pictures.push_back(std::move(pic));
        open = false;
        blank = false;
        p.end = (uint32_t)c.text.size();
        c.text.push_back('\n');
    }

    void anchor(const Token &t)
    {
        const Attr *id = attr(t, "id");
        if (!id && eqLitCase(t.s, t.n, "a")) id = attr(t, "name");
        if (!id || !id->vlen || c.anchors.size() >= Chapter::kMaxAnchors) return;
        c.anchors.push_back({attrText(id), (uint32_t)c.text.size()});
    }

    void start(const Token &t)
    {
        const bool block = in(t, {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li", "table", "tr",
                                  "blockquote", "pre", "section", "article", "header", "footer", "figure", "figcaption",
                                  "dl", "dt", "dd", "main", "nav", "aside", "address", "center", "hr", "body",
                                  "caption", "tbody", "thead"});
        if (cell > 0 && in(t, {"p", "div"})) owe();  // paragraphs in one cell stay on its line
        else if (block) close();
        anchor(t);  // after the paragraph before it is closed: it marks what follows
        if (eqLitCase(t.s, t.n, "br")) {
            const bool was = open;
            close();
            nextTight = was;
            return;
        }
        if (eqLitCase(t.s, t.n, "hr")) {
            begin();
            c.paras.back().kind = ParaKind::Rule;
            c.text.push_back(' ');
            open = false;
            c.paras.back().end = (uint32_t)c.text.size();
            c.text.push_back('\n');
            return;
        }
        if (eqLitCase(t.s, t.n, "img")) return picture(attr(t, "src"), attr(t, "alt"));
        if (svg > 0 && eqLitCase(t.s, t.n, "image")) return picture(attr(t, "href"), nullptr);
        if (eqLitCase(t.s, t.n, "td") || eqLitCase(t.s, t.n, "th")) {
            if (cell > 0 && open) {
                blank = false;
                raw(" \xC2\xB7 ", 4);
            }
            if (cell >= 0) ++cell;
            if (t.s[1] == 'h' && !t.selfClose) ++bold;
            return;
        }
        if (t.selfClose) return;
        if (in(t, {"b", "strong"})) ++bold;
        else if (in(t, {"i", "em", "cite", "dfn", "var"})) ++italic;
        else if (eqLitCase(t.s, t.n, "h1")) heading = ParaKind::H1;
        else if (eqLitCase(t.s, t.n, "h2")) heading = ParaKind::H2;
        else if (in(t, {"h3", "h4", "h5", "h6"})) heading = ParaKind::H3;
        else if (eqLitCase(t.s, t.n, "blockquote")) ++quote;
        else if (eqLitCase(t.s, t.n, "center")) ++centre;
        else if (eqLitCase(t.s, t.n, "pre")) ++pre;
        else if (eqLitCase(t.s, t.n, "svg")) ++svg;
        else if (in(t, {"ul", "ol"})) {
            if (depth < 8) lists[depth] = {eqLitCase(t.s, t.n, "ol"), 0};
            ++depth;
        } else if (eqLitCase(t.s, t.n, "li")) {
            nextTight = itemBody;
            itemBody = true;
            item = true;
        } else if (eqLitCase(t.s, t.n, "tr")) {
            nextTight = cell == -2;
            cell = 0;
        } else if (eqLitCase(t.s, t.n, "a")) {
            const Attr *h = attr(t, "href");
            if (h && h->vlen && c.links.size() < Chapter::kMaxLinks) {
                link = (int)c.links.size();
                c.links.push_back({(uint32_t)c.text.size(), (uint32_t)c.text.size(), attrText(h)});
            }
        }
    }

    void end(const Token &t)
    {
        auto down = [](int &v) {
            if (v > 0) --v;
        };
        if (in(t, {"b", "strong"})) down(bold);
        else if (in(t, {"i", "em", "cite", "dfn", "var"})) down(italic);
        else if (in(t, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
            close();
            heading = ParaKind::Body;
        } else if (eqLitCase(t.s, t.n, "blockquote")) {
            close();
            down(quote);
        } else if (eqLitCase(t.s, t.n, "center")) {
            close();
            down(centre);
        } else if (eqLitCase(t.s, t.n, "pre")) {
            close();
            down(pre);
            nextTight = false;
        } else if (eqLitCase(t.s, t.n, "svg")) {
            down(svg);
        } else if (in(t, {"ul", "ol"})) {
            close();
            down(depth);
            item = false;
            itemBody = depth > 0;
            nextTight = false;
        } else if (eqLitCase(t.s, t.n, "li")) {
            close();
            item = false;
        } else if (eqLitCase(t.s, t.n, "td") || eqLitCase(t.s, t.n, "th")) {
            if (t.s[1] == 'h') down(bold);
        } else if (eqLitCase(t.s, t.n, "tr")) {
            close();
            cell = -2;  // the next row follows closely
        } else if (eqLitCase(t.s, t.n, "table")) {
            close();
            cell = -1;
        } else if (eqLitCase(t.s, t.n, "a")) {
            if (link >= 0) {
                Link &l = c.links[(size_t)link];
                l.end = (uint32_t)c.text.size();
                // Without a blank or a break before its first letter.
                while (l.start < l.end && (c.text[l.start] == ' ' || c.text[l.start] == '\n')) ++l.start;
                if (l.start == l.end) c.links.pop_back();
                link = -1;
            }
        } else if (cell > 0 && in(t, {"p", "div"})) {
            owe();
        } else if (in(t, {"p", "div", "section", "article", "header", "footer", "figure", "figcaption", "dl", "dt",
                          "dd", "main", "nav", "aside", "address", "caption", "body"})) {
            close();
        }
    }
};

// Parts whose text is not the book's.
bool dropped(const Token &t) { return in(t, {"head", "script", "style", "template", "title", "desc", "metadata"}); }

}  // namespace

Error Chapter::parse(const uint8_t *data, size_t n)
{
    text.clear();
    paras.clear();
    spans.clear();
    anchors.clear();
    links.clear();
    pictures.clear();
    cut = false;
    if (n >= 2 && ((data[0] == 0xFE && data[1] == 0xFF) || (data[0] == 0xFF && data[1] == 0xFE)))
        return Error::Unsupported;
    Scanner sc;
    sc.p = (const char *)data;
    sc.end = sc.p + n;
    sc.lenient = true;
    if (n >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) sc.p += 3;
    text.reserve((n < kMaxText ? n : kMaxText) + 64);

    Builder b(*this);
    Str converted;
    bool latin1 = false;
    Token t;
    while (!cut && sc.next(t) != Tok::Eof) {
        switch (t.kind) {
            case Tok::Decl:
                if (startsWith(t.s, t.s + t.n, "xml")) latin1 = declaresLatin1(t.s, t.n);
                break;
            case Tok::Start:
                if (dropped(t) && !t.selfClose) {  // to its end tag, whatever is inside
                    const char *name = t.s;
                    const size_t len = t.n;
                    const char *back = sc.p;
                    Token u;
                    bool found = false;
                    while (!found && sc.next(u) != Tok::Eof)
                        found = u.kind == Tok::End && u.n == len && memcmp(u.s, name, len) == 0;
                    if (!found) sc.p = back;  // never closed: read on after the tag
                    break;
                }
                b.start(t);
                break;
            case Tok::End: b.end(t); break;
            case Tok::Text:
            case Tok::CData:
                if (b.svg > 0) break;
                if (latin1) {
                    converted.clear();
                    for (size_t i = 0; i < t.n; ++i) {
                        char u[4];
                        converted.append(u, putUtf8(latin1Point((unsigned char)t.s[i]), u));
                    }
                    b.text(converted.data(), converted.size(), t.kind == Tok::Text);
                } else {
                    b.text(t.s, t.n, t.kind == Tok::Text);
                }
                break;
            default: break;
        }
    }
    b.close();
    // Marks inside what was trimmed away.
    const uint32_t end = (uint32_t)text.size();
    for (Anchor &a : anchors)
        if (a.at > end) a.at = end;
    return Error::None;
}

size_t Chapter::paraAt(uint32_t offset) const
{
    size_t lo = 0, hi = paras.size();
    while (lo < hi) {  // the last one starting at or before it
        const size_t mid = (lo + hi) / 2;
        if (paras[mid].start <= offset) lo = mid + 1;
        else hi = mid;
    }
    return lo ? lo - 1 : 0;
}

uint8_t Chapter::marksAt(uint32_t offset, uint32_t *until) const
{
    size_t lo = 0, hi = spans.size();
    while (lo < hi) {  // the first one ending after it
        const size_t mid = (lo + hi) / 2;
        if (spans[mid].end <= offset) lo = mid + 1;
        else hi = mid;
    }
    if (lo == spans.size()) {
        *until = UINT32_MAX;
        return 0;
    }
    if (offset < spans[lo].start) {
        *until = spans[lo].start;
        return 0;
    }
    *until = spans[lo].end;
    return spans[lo].marks;
}

uint32_t Chapter::anchorAt(std::string_view id) const
{
    for (const Anchor &a : anchors)
        if (std::string_view(a.id.data(), a.id.size()) == id) return a.at;
    return 0;
}

// ---- finding ---------------------------------------------------------------

static uint32_t fold(uint32_t c)
{
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c == 0x130 || c == 0x131) return 'i';  // İ ı
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c + 1 : c;
    if (c == 0x2018 || c == 0x2019) return '\'';
    if (c == 0x201C || c == 0x201D) return '"';
    if (c == 0xA0 || c == '\n') return ' ';
    if ((c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    return c;
}

size_t findText(const Str &text, std::string_view needle, size_t from, size_t *len)
{
    hb::json::Vec<uint32_t> want;
    for (size_t i = 0; i < needle.size();) {
        int l;
        want.push_back(fold(charAt(needle.data(), needle.size(), i, &l)));
        i += (size_t)l;
    }
    if (want.empty()) return Str::npos;
    const char *s = text.data();
    const size_t n = text.size();
    for (size_t i = from; i < n;) {
        int l;
        if (fold(charAt(s, n, i, &l)) != want[0]) {
            i += (size_t)l;
            continue;
        }
        size_t at = i + (size_t)l, k = 1;
        while (k < want.size() && at < n) {
            int m;
            if (fold(charAt(s, n, at, &m)) != want[k]) break;
            at += (size_t)m;
            ++k;
        }
        if (k == want.size()) {
            *len = at - i;
            return i;
        }
        i += (size_t)l;
    }
    return Str::npos;
}

}  // namespace hb::book
