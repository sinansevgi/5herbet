#include "hb_book_pages.h"

namespace hb::book {

Face faceOf(ParaKind k, uint8_t marks)
{
    switch (k) {
        case ParaKind::H1: return Face::H1;
        case ParaKind::H2: return Face::H2;
        case ParaKind::H3: return Face::H3;
        case ParaKind::Pre: return Face::Mono;
        default: break;
    }
    if (marks & kBoldMark) return Face::Bold;  // both: bold (there is no bold italic)
    return marks & kItalicMark ? Face::Italic : Face::Regular;
}

void fitPicture(int w, int h, int maxW, int maxH, int *outW, int *outH)
{
    *outW = *outH = 0;
    if (w <= 0 || h <= 0 || maxW <= 0 || maxH <= 0) return;
    int64_t ow = w, oh = h;
    if (ow > maxW) {
        oh = oh * maxW / ow;
        ow = maxW;
    }
    if (oh > maxH) {
        ow = ow * maxH / oh;
        oh = maxH;
    }
    *outW = (int)(ow > 0 ? ow : 1);
    *outH = (int)(oh > 0 ? oh : 1);
}

namespace {

int indentOf(const Para &p, const Metrics &m)
{
    const int x = p.indent * m.indent;
    return x > m.width / 2 ? m.width / 2 : x;
}

// One line of paragraph `pi` from `at`. Returns where the next one starts.
uint32_t breakLine(const Chapter &c, const Metrics &m, size_t pi, uint32_t at, Line &ln)
{
    const Para &p = c.paras[pi];
    ln = Line{};
    ln.para = (uint32_t)pi;
    ln.start = at;
    ln.x = indentOf(p, m);
    const int room = m.width - ln.x;
    if (p.kind == ParaKind::Rule) {
        ln.end = p.end;
        ln.w = room;
        ln.h = m.lineHeight[(int)Face::Regular];
        return p.end;
    }
    if (p.kind == ParaKind::Picture) {
        int w = 0, h = 0;
        if (p.picture >= 0) {
            const Picture &pic = c.pictures[(size_t)p.picture];
            fitPicture(pic.w, pic.h, room, m.height, &w, &h);
        }
        ln.end = p.end;
        ln.w = w;
        ln.h = h > 0 ? h : m.lineHeight[(int)Face::Regular];  // its description instead
        if (w > 0) ln.x += (room - w) / 2;
        return p.end;
    }
    const char *s = c.text.data();
    uint32_t until = 0;
    uint8_t marks = 0;
    int w = 0, wAtBreak = 0;
    uint32_t breakAt = 0, breakEnd = 0;  // the next line's start; this one's end
    uint32_t i = at;
    int h = m.lineHeight[(int)faceOf(p.kind, 0)];
    int hAtBreak = h;
    while (i < p.end) {
        if (i >= until) marks = c.marksAt(i, &until);
        const Face f = faceOf(p.kind, marks);
        int l;
        const uint32_t cp = charAt(s, p.end, i, &l);
        const int adv = m.advance(m.ctx, f, cp);
        if (cp == ' ' && i > at) {  // may hang past the edge
            breakAt = i + 1;
            breakEnd = i;
            wAtBreak = w;
            hAtBreak = h;
        }
        if (w + adv > room && cp != ' ' && i > at) {
            if (breakAt > at) {
                ln.end = breakEnd;
                ln.w = wAtBreak;
                ln.h = hAtBreak;
                return breakAt;
            }
            ln.end = i;  // one word longer than the line
            ln.w = w;
            ln.h = h;
            return i;
        }
        w += adv;
        if (m.lineHeight[(int)f] > h) h = m.lineHeight[(int)f];
        i += (uint32_t)l;
        if ((cp == '-' || cp == 0x2013 || cp == 0x2014 || cp == '/') && i < p.end) {
            breakAt = breakEnd = i;
            wAtBreak = w;
            hAtBreak = h;
        }
    }
    ln.end = p.end;
    ln.w = w;
    ln.h = h;
    return p.end;
}

bool heading(ParaKind k) { return k == ParaKind::H1 || k == ParaKind::H2 || k == ParaKind::H3; }

int gapBefore(const Chapter &c, const Metrics &m, size_t pi)
{
    const Para &p = c.paras[pi];
    if (p.tight) return 0;
    return heading(p.kind) ? m.gap * 2 : m.gap;
}

// The page from `start`; `out` may be null (paginate only wants the end).
uint32_t page(const Chapter &c, const Metrics &m, uint32_t start, hb::json::Vec<Line> *out)
{
    const uint32_t textEnd = (uint32_t)c.text.size();
    if (out) out->clear();
    if (c.paras.empty()) return textEnd;
    size_t pi = c.paraAt(start);
    if (start >= c.paras[pi].end && pi + 1 < c.paras.size()) ++pi;
    uint32_t at = start > c.paras[pi].start ? start : c.paras[pi].start;
    int y = 0, lines = 0;
    // A heading does not stay alone at the bottom: where one began, and the
    // lines before it.
    uint32_t headAt = 0;
    int headLines = -1;
    for (; pi < c.paras.size(); ++pi) {
        const Para &p = c.paras[pi];
        if (lines > 0) y += gapBefore(c, m, pi);
        if (at < p.start) at = p.start;
        if (heading(p.kind)) {
            if (headLines < 0 && lines > 0) {
                headAt = p.start;
                headLines = lines;
            }
        }
        while (at < p.end) {
            Line ln;
            const uint32_t next = breakLine(c, m, pi, at, ln);
            if (y + ln.h > m.height && lines > 0) {
                if (headLines > 0) {
                    if (out) out->resize((size_t)headLines);
                    return headAt;
                }
                return at;
            }
            ln.y = y;
            if (p.centred && p.kind != ParaKind::Picture && p.kind != ParaKind::Rule)
                ln.x += (m.width - ln.x - ln.w) / 2;
            if (out) out->push_back(ln);
            y += ln.h;
            ++lines;
            at = next;
            if (!heading(p.kind)) headLines = -1;  // something follows it here
        }
    }
    return textEnd;
}

}  // namespace

bool paginate(const Chapter &c, const Metrics &m, PageStarts &out, bool (*stop)(void *), void *ctx)
{
    out.clear();
    out.push_back(0);
    const uint32_t end = (uint32_t)c.text.size();
    for (uint32_t at = 0;;) {
        if (stop && stop(ctx)) return false;
        const uint32_t next = page(c, m, at, nullptr);
        if (next >= end || next <= at) return true;
        out.push_back(next);
        at = next;
    }
}

uint32_t layoutPage(const Chapter &c, const Metrics &m, uint32_t start, hb::json::Vec<Line> &out)
{
    return page(c, m, start, &out);
}

size_t pageOf(const PageStarts &p, uint32_t offset)
{
    size_t lo = 0, hi = p.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (p[mid] <= offset) lo = mid + 1;
        else hi = mid;
    }
    return lo ? lo - 1 : 0;
}

}  // namespace hb::book
