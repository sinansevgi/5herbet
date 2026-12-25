// Word's editor widget (editor.h). The text and every decision about it are
// hb_word's (pure, host-tested); this file lays out and draws the lines on
// screen and turns keys and touches into hb::word::Text calls.

#include "editor.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_log.h"
#include "esp_timer.h"
#include "hb_clipboard.h"
#include "hb_keymap.h"
#include "hb_shell.h"
#include "hb_table.h"
#include "hb_tasks.h"
#include "hb_theme.h"

namespace hb::app::word::editor {

using namespace hb::word;
using hb::palette::Role;
using hb::theme::Font;
namespace km = hb::keymap;

namespace {

// ---- faces and geometry ----------------------------------------------------------------

enum Face : uint8_t { kBody, kBold, kItalic, kMono, kH1, kH2, kH3, kFaces };

constexpr int kDocPadX = 48;
constexpr int kPadTop = 12;
constexpr int kRowGap = 4;
constexpr int kTabCols = 4;

const lv_font_t *s_face[kFaces];

// ---- laid-out lines ----------------------------------------------------------------------

enum GFlag : uint8_t {
    kDraw = 1,    // drawn (hidden markup is laid out at zero width)
    kTab = 2,     // a tab: advance only
    kSpace = 4,   // a blank: may hang past the right edge
    kMarkDot = 8, // formatting marks: draw '·' instead
};

struct G {
    uint32_t byte;
    int32_t x;
    int32_t w;
    uint16_t row;
    uint8_t len;
    uint8_t face;
    uint8_t role;   // palette::Role
    uint8_t decor;  // lv_text_decor_t
    uint8_t flags;
};

struct Row {
    int32_t y, h, asc;
    uint32_t g0, g1;  // glyphs [g0, g1)
};

enum class Mark : uint8_t { None, Bullet, Box, BoxChecked, Quote, Rule, CodeBg, TableRule };

struct Lay {
    int line = -1;
    int32_t y = 0;  // top in the view (the first line may start above 0)
    int32_t h = 0;
    bool raw = false;  // markup shown
    Mark mark = Mark::None;
    int32_t markX = 0;
    Vec<G> g;
    Vec<Row> rows;
    uint32_t sig = 0;
    uint32_t geo = 0;  // table lines: the columns' widths (another row can move them)
};

lv_obj_t *s_obj = nullptr;
Text *s_text = nullptr;
Mode s_mode = Mode::Document;
Lang s_lang = Lang::Markdown;
int s_zoom = 0;
bool s_marks = false;
bool s_ro = false;
bool s_follow = true;  // keep the cursor in view (off after a touch scroll)
int s_top = 0, s_topRow = 0;
int32_t s_scrollX = 0;   // code mode
int32_t s_goalX = -1;    // Up/Down keep this x
int32_t s_gutter = 0;    // code mode: line-number column
Vec<uint8_t> *s_states;  // state before each line (Markdown fence / syntax)
int s_statesValid = 1;   // entries [0, valid) are right
Vec<Lay> *s_lays;        // the lines on screen
Vec<Lay> *s_old;
Lay *s_tmp, *s_tmp2;     // lines laid out off screen
Vec<Span> *s_spans;
Vec<Run> *s_runs;
Notify s_onEdit = nullptr, s_onCursor = nullptr;
TickFn s_onTick = nullptr;
bool s_usesTabs = false;

int32_t viewW() { return lv_obj_get_content_width(s_obj); }
int32_t viewH() { return lv_obj_get_content_height(s_obj); }

int32_t asc(const lv_font_t *f) { return f->line_height - f->base_line; }

uint32_t decodeUtf8(const char *s, size_t n, uint8_t *len)
{
    const unsigned char c = (unsigned char)s[0];
    int l = utf8Len(c);
    if ((size_t)l > n) l = 1;
    *len = (uint8_t)l;
    if (l == 1) return c < 0x80 ? c : 0xFFFD;
    uint32_t cp = c & (0x7F >> l);
    for (int k = 1; k < l; ++k) cp = (cp << 6) | ((unsigned char)s[k] & 0x3F);
    return cp;
}

void dropTableGeo();

void chooseFaces()
{
    dropTableGeo();
    if (s_mode == Mode::Code) {
        const lv_font_t *m = hb::theme::mono(s_zoom == 0 ? 18 : s_zoom == 1 ? 22 : 28);
        for (auto &f : s_face) f = m;
        return;
    }
    const bool big = s_zoom > 0;
    s_face[kBody] = hb::theme::font(big ? Font::Large : Font::Body);
    s_face[kBold] = hb::theme::bold(big ? 28 : 22);
    s_face[kItalic] = hb::theme::italic(big ? 28 : 22);
    s_face[kMono] = hb::theme::mono(big ? 22 : 18);
    s_face[kH1] = hb::theme::font(big ? Font::Hero : Font::Heading);
    s_face[kH2] = big ? hb::theme::font(Font::Heading) : hb::theme::bold(28);
    s_face[kH3] = hb::theme::bold(big ? 28 : 22);
}

int32_t glyphW(const lv_font_t *f, uint32_t cp, uint32_t next)
{
    return (int32_t)lv_font_get_glyph_width(f, cp, next);
}

// ---- line states (Markdown fences, block comments) ------------------------------------

uint8_t packMd(const MdState &m)
{
    return m.fence == 0 ? 0 : (uint8_t)((m.fence == '~' ? 0x80 : 0) | (m.fenceLen & 0x7F));
}

MdState unpackMd(uint8_t v)
{
    MdState m;
    if (v != 0) {
        m.fence = (v & 0x80) ? '~' : '`';
        m.fenceLen = v & 0x7F;
    }
    return m;
}

uint8_t advance(int line, uint8_t st)
{
    const Str &s = s_text->line(line);
    if (s_mode == Mode::Document) {
        MdState m = unpackMd(st);
        classify(s, m);
        return packMd(m);
    }
    SynState ss{st};
    tokenize(s_lang, s, ss, *s_runs);
    return ss.v;
}

uint8_t stateBefore(int line)
{
    Vec<uint8_t> &st = *s_states;
    if ((int)st.size() < s_text->lineCount() + 1) st.resize((size_t)s_text->lineCount() + 1, 0);
    if (s_statesValid < 1) s_statesValid = 1;
    st[0] = 0;
    for (int k = s_statesValid; k <= line; ++k) st[(size_t)k] = advance(k - 1, st[(size_t)k - 1]);
    if (line + 1 > s_statesValid) s_statesValid = line + 1;
    return st[(size_t)line];
}

void invalidateStates(int from) { s_statesValid = std::min(s_statesValid, from + 1); }

// ---- layout ---------------------------------------------------------------------------

Role tokRole(Tok t)
{
    switch (t) {
        case Tok::Keyword:
        case Tok::Type:
        case Tok::Preproc:
        case Tok::Key:
        case Tok::Column: return Role::Code1;
        case Tok::String:
        case Tok::Number:
        case Tok::Section: return Role::Code2;
        case Tok::Comment: return Role::InkMuted;
        default: return Role::Ink;
    }
}

void pushGlyphs(Lay &L, const Str &s, uint32_t a, uint32_t b, uint8_t face, Role role, uint8_t decor, bool draw)
{
    const lv_font_t *f = s_face[face];
    for (uint32_t i = a; i < b && i < s.size();) {
        uint8_t len;
        const uint32_t cp = decodeUtf8(s.data() + i, s.size() - i, &len);
        G g{i, 0, 0, 0, len, face, (uint8_t)role, decor, 0};
        if (draw) {
            g.flags = kDraw;
            if (cp == '\t') {
                g.flags = kTab | kSpace;
            } else {
                uint8_t nl = 0;
                const uint32_t next = i + len < s.size() ? decodeUtf8(s.data() + i + len, s.size() - i - len, &nl) : 0;
                g.w = glyphW(f, cp, next);
                if (cp == ' ') {
                    g.flags |= kSpace;
                    if (s_marks) g.flags |= kMarkDot;
                }
            }
        }
        L.g.push_back(g);
        i += len;
    }
}

// Places the glyphs on rows: x from `x0` (first row) / `hang` (the rest),
// breaking after blanks when `wrap`, else one row.
void wrapRows(Lay &L, int32_t x0, int32_t hang, int32_t right, bool wrap, uint8_t blockFace)
{
    const int32_t tabW = kTabCols * glyphW(s_face[s_mode == Mode::Code ? kMono : kBody], ' ', 0);
    size_t rowStart = 0;
    int32_t x = x0;
    size_t lastBreak = 0;  // index of the glyph after the last blank on this row
    uint16_t row = 0;
    for (size_t i = 0; i < L.g.size(); ++i) {
        G &g = L.g[i];
        if (g.flags & kTab) g.w = tabW - (x - (row == 0 ? x0 : hang)) % tabW;
        const bool blank = (g.flags & kSpace) != 0;
        if (wrap && !blank && (g.flags & kDraw) && x + g.w > right && i > rowStart) {
            const size_t at = lastBreak > rowStart ? lastBreak : i;
            ++row;
            rowStart = at;
            lastBreak = at;
            x = hang;
            i = at - 1;  // lay the moved glyphs again
            continue;
        }
        g.row = row;
        g.x = x;
        x += g.w;
        if (blank) lastBreak = i + 1;
    }
    // Rows: metrics from the faces drawn on them (the block's face at least).
    const lv_font_t *bf = s_face[blockFace];
    L.rows.clear();
    for (uint16_t r = 0; r <= row; ++r) L.rows.push_back(Row{0, 0, asc(bf), 0, 0});
    int32_t desc[256];
    const size_t nrows = std::min<size_t>(L.rows.size(), 256);
    for (size_t r = 0; r < nrows; ++r) desc[r] = bf->base_line;
    size_t gi = 0;
    for (size_t r = 0; r < L.rows.size(); ++r) {
        Row &R = L.rows[r];
        R.g0 = (uint32_t)gi;
        while (gi < L.g.size() && L.g[gi].row == r) {
            const G &g = L.g[gi];
            if ((g.flags & kDraw) && r < 256) {
                const lv_font_t *f = s_face[g.face];
                R.asc = std::max(R.asc, asc(f));
                desc[r] = std::max(desc[r], (int32_t)f->base_line);
            }
            ++gi;
        }
        R.g1 = (uint32_t)gi;
    }
    int32_t y = 0;
    for (size_t r = 0; r < L.rows.size(); ++r) {
        Row &R = L.rows[r];
        R.y = y;
        R.h = R.asc + (r < 256 ? desc[r] : bf->base_line) + kRowGap;
        y += R.h;
    }
    L.h = y;
}

// ---- tables (docs/apps/word.md "Tables") -----------------------------------------------
// Each column is as wide as its widest cell over the whole run of table lines;
// cells' outer blanks are hidden and the pipes drawn faint at the column edges.
// The widths are kept per text version, so a key measures a table once.

uint32_t fnv(uint32_t h, const void *p, size_t n);

namespace tb = hb::word::table;
constexpr int32_t kCellPad = 12;
constexpr int kMaxCols = 24;

struct TableGeo {
    int first = -1, last = -1;
    uint32_t version = 0;
    int cols = 0;
    int32_t w[kMaxCols];
    uint32_t hash = 0;
};
TableGeo s_geo[2];
int s_geoNext = 0;
Vec<tb::Cell> *s_cells;
Lay *s_measure;

void dropTableGeo()
{
    for (TableGeo &g : s_geo) g.first = -1;
}

bool isTableLine(int i)
{
    const Str &s = s_text->line(i);
    if (!tb::isRow(std::string_view(s.data(), s.size()))) return false;
    MdState md = unpackMd(stateBefore(i));
    return classify(s, md).block == Block::Table;
}

bool isHeaderLine(int i, int last)
{
    if (i + 1 > last) return false;
    const Str &n = s_text->line(i + 1);
    return tb::isSeparator(std::string_view(n.data(), n.size()));
}

// The glyphs of a table row in order, with their faces and roles; the cells'
// outer blanks (and anything before the first pipe) are not drawn.
void tableGlyphs(Lay &L, const Str &s, const LineInfo &info, bool header)
{
    spans(s, info, *s_spans);
    L.g.clear();
    for (const Span &r : *s_spans) {
        const uint8_t sty = r.style;
        uint8_t face = header ? kBold : kBody;
        if (sty & kCode) face = kMono;
        else if (sty & kBold) face = kBold;
        else if (sty & kItalic) face = kItalic;
        Role role = Role::Ink;
        if (sty & (kMarkup | kHidden)) role = Role::InkFaint;
        else if (sty & (kLink | kWiki)) role = Role::Code1;
        else if (sty & kCode) role = Role::Code2;
        uint8_t decor = LV_TEXT_DECOR_NONE;
        if (sty & kStrike) decor |= LV_TEXT_DECOR_STRIKETHROUGH;
        if ((sty & (kLink | kWiki)) && !(sty & kMarkup)) decor |= LV_TEXT_DECOR_UNDERLINE;
        pushGlyphs(L, s, r.start, r.end, face, role, decor, true);
    }
    const std::string_view v(s.data(), s.size());
    tb::cells(v, *s_cells);
    if (s_cells->empty()) return;
    const uint32_t firstPipe = (*s_cells)[0].start - 1;
    for (G &g : L.g) {
        bool hide = g.byte < firstPipe;
        const int k = tb::cellAt(*s_cells, g.byte);
        if (k >= 0 && g.byte < (*s_cells)[(size_t)k].end) {
            uint32_t a, b;
            tb::trimmed(v, (*s_cells)[(size_t)k], &a, &b);
            hide = g.byte < a || g.byte >= b;
        }
        if (hide) {
            g.flags = 0;
            g.w = 0;
        }
    }
}

const TableGeo &tableGeo(int line)
{
    const uint32_t ver = s_text->version();
    for (const TableGeo &g : s_geo)
        if (g.first >= 0 && g.version == ver && g.first <= line && line <= g.last) return g;
    TableGeo &g = s_geo[s_geoNext];
    s_geoNext = (s_geoNext + 1) % 2;
    g.first = g.last = line;
    while (g.first > 0 && line - g.first < 400 && isTableLine(g.first - 1)) --g.first;
    while (g.last + 1 < s_text->lineCount() && g.last - line < 400 && isTableLine(g.last + 1)) ++g.last;
    g.version = ver;
    g.cols = 0;
    const int32_t minW = 2 * glyphW(s_face[kBody], ' ', 0);
    for (int k = 0; k < kMaxCols; ++k) g.w[k] = minW;
    for (int i = g.first; i <= g.last; ++i) {
        const Str &s = s_text->line(i);
        const std::string_view v(s.data(), s.size());
        if (tb::isSeparator(v)) continue;
        MdState md = unpackMd(stateBefore(i));
        tableGlyphs(*s_measure, s, classify(s, md), isHeaderLine(i, g.last));
        const int n = std::min<int>((int)s_cells->size(), kMaxCols);
        g.cols = std::max(g.cols, n);
        for (int k = 0; k < n; ++k) {
            int32_t w = 0;
            for (const G &gl : s_measure->g)
                if ((gl.flags & kDraw) && gl.byte >= (*s_cells)[(size_t)k].start && gl.byte < (*s_cells)[(size_t)k].end)
                    w += gl.w;
            g.w[k] = std::max(g.w[k], w);
        }
    }
    g.hash = fnv(2166136261u, g.w, sizeof g.w);
    return g;
}

// A table row on one unwrapped line at its columns; the separator is a rule.
void layoutTable(Lay &L, const Str &s, const LineInfo &info)
{
    const TableGeo &geo = tableGeo(L.line);
    L.geo = geo.hash;
    const std::string_view v(s.data(), s.size());
    const int32_t pipeW = glyphW(s_face[kBody], '|', 0);
    int32_t colX[kMaxCols + 1];
    colX[0] = 0;
    for (int k = 0; k < kMaxCols; ++k) colX[k + 1] = colX[k] + pipeW + 2 * kCellPad + geo.w[k];
    if (tb::isSeparator(v)) {
        L.g.clear();
        pushGlyphs(L, s, 0, (uint32_t)s.size(), kBody, Role::InkFaint, 0, false);
        wrapRows(L, 0, 0, INT32_MAX, false, kBody);
        L.mark = Mark::TableRule;
        L.markX = colX[std::max(geo.cols, 1)] + pipeW;
        return;
    }
    const bool header = isHeaderLine(L.line, geo.last);
    tableGlyphs(L, s, info, header);
    wrapRows(L, 0, 0, INT32_MAX, false, header ? kBold : kBody);
    if (s_cells->empty()) return;
    const Vec<tb::Cell> &cs = *s_cells;
    const uint32_t firstPipe = cs[0].start - 1;
    int k = -1;          // the cell the last glyph was in
    int32_t at = 0;      // x for the next glyph in it
    for (G &g : L.g) {
        if (g.byte < firstPipe) {
            g.x = 0;
            continue;
        }
        if (g.byte == firstPipe) {
            g.x = colX[0];
            continue;
        }
        const int c = tb::cellAt(cs, g.byte);
        if (c < 0) {  // after the closing pipe
            g.x = colX[std::min(geo.cols, kMaxCols)] + pipeW;
            continue;
        }
        const int col = std::min(c, kMaxCols - 1);
        if (g.byte == cs[(size_t)c].end) {  // the pipe closing cell c
            g.x = colX[std::min(c + 1, kMaxCols)];
            continue;
        }
        if (c != k) {
            k = c;
            at = colX[col] + pipeW + kCellPad;
        }
        g.x = at;
        at += g.w;
    }
}

void layoutDoc(Lay &L, const Str &s, uint8_t st0)
{
    MdState md = unpackMd(st0);
    const LineInfo info = classify(s, md);
    L.geo = 0;
    if (info.block == Block::Table && !s_marks) {
        L.mark = Mark::None;
        layoutTable(L, s, info);
        return;
    }
    spans(s, info, *s_spans);
    const bool raw = L.raw;
    uint8_t blockFace = kBody;
    Role base = Role::Ink;
    switch (info.block) {
        case Block::H1: blockFace = kH1; break;
        case Block::H2: blockFace = kH2; break;
        case Block::H3: blockFace = kH3; break;
        case Block::H4:
        case Block::H5:
        case Block::H6:
            blockFace = kH3;
            base = Role::InkMuted;
            break;
        case Block::Fence:
            blockFace = kMono;
            base = Role::InkMuted;
            break;
        case Block::Code: blockFace = kMono; break;
        case Block::Quote: base = Role::InkMuted; break;
        case Block::Checked: base = raw ? Role::Ink : Role::InkMuted; break;
        default: break;
    }
    const lv_font_t *bodyF = s_face[kBody];
    const int32_t spaceW = glyphW(bodyF, ' ', 0);
    const int32_t indentX = std::min<int32_t>(info.indent, 40) * spaceW;
    int32_t x0 = 0, hang = 0;
    L.mark = Mark::None;
    const bool list = info.block == Block::Bullet || info.block == Block::Check || info.block == Block::Checked;
    if (info.block == Block::Code || info.block == Block::Fence) {
        L.mark = Mark::CodeBg;
        x0 = hang = 16;
    } else if (info.block == Block::Quote) {
        L.mark = Mark::Quote;
        L.markX = 4;
        x0 = hang = 28;
    } else if (list && !raw) {
        L.mark = info.block == Block::Bullet ? Mark::Bullet : info.block == Block::Check ? Mark::Box : Mark::BoxChecked;
        L.markX = indentX;
        x0 = hang = indentX + bodyF->line_height + 8;
    } else if (info.block == Block::Rule && !raw) {
        L.mark = Mark::Rule;
    } else if (info.listItem()) {  // raw list items and numbered ones: hang after the marker
        int32_t w = 0;
        for (size_t k = 0; k < info.prefix && k < s.size(); ++k) w += glyphW(bodyF, (unsigned char)s[k], 0);
        hang = w;
    }

    L.g.clear();
    if (L.mark != Mark::Rule) {
        for (const Span &r : *s_spans) {
            const uint8_t sty = r.style;
            bool hidden = false;
            if (!raw && (sty & kHidden)) hidden = true;
            if (!raw && (sty & kMarkup)) {
                const bool keep = info.block == Block::Table || info.block == Block::Fence ||
                                  (info.block == Block::Numbered && r.start < info.prefix);
                hidden = !keep;
            }
            uint8_t face = blockFace;
            if (!info.heading() && info.block != Block::Code && info.block != Block::Fence) {
                if (sty & kCode) face = kMono;
                else if (sty & kBold) face = kBold;
                else if (sty & kItalic) face = kItalic;
            }
            Role role = base;
            if (sty & (kMarkup | kHidden)) role = info.block == Block::Table ? Role::InkFaint : Role::InkMuted;
            else if (sty & (kLink | kWiki)) role = Role::Code1;
            else if ((sty & kCode) && info.block != Block::Code) role = Role::Code2;
            uint8_t decor = LV_TEXT_DECOR_NONE;
            if ((sty & kStrike) || (info.block == Block::Checked && !raw && !(sty & kMarkup))) decor |= LV_TEXT_DECOR_STRIKETHROUGH;
            if ((sty & (kLink | kWiki)) && !(sty & kMarkup)) decor |= LV_TEXT_DECOR_UNDERLINE;
            pushGlyphs(L, s, r.start, r.end, face, role, decor, !hidden);
        }
        if (s.size() > 0xFFFF) pushGlyphs(L, s, 0xFFFF, (uint32_t)s.size(), blockFace, base, 0, true);
    }
    wrapRows(L, x0, hang, viewW() - 2 * kDocPadX, true, blockFace);
    if (info.heading() && L.rows.size() > 0) {  // air above headings
        const int32_t air = s_face[kBody]->line_height / 2;
        for (Row &R : L.rows) R.y += air;
        L.h += air;
    }
}

void layoutCode(Lay &L, const Str &s, uint8_t st0)
{
    SynState ss{st0};
    tokenize(s_lang, s, ss, *s_runs);
    L.geo = 0;
    L.g.clear();
    L.mark = Mark::None;
    for (const Run &r : *s_runs) pushGlyphs(L, s, r.start, r.end, kMono, tokRole(r.tok), 0, true);
    if (s.size() > 0xFFFF) pushGlyphs(L, s, 0xFFFF, (uint32_t)s.size(), kMono, Role::Ink, 0, true);
    wrapRows(L, 0, 0, INT32_MAX, false, kMono);
}

void layout(int line, Lay &L, bool raw)
{
    L.line = line;
    L.raw = raw;
    const Str &s = s_text->line(line);
    const uint8_t st0 = stateBefore(line);
    if (s_mode == Mode::Document) layoutDoc(L, s, st0);
    else layoutCode(L, s, st0);
}

bool rawFor(int line) { return s_mode == Mode::Code || s_marks || line == s_text->cursor().line; }

// ---- positions ---------------------------------------------------------------------------

// The cursor's row and x in a laid-out line.
void locate(const Lay &L, int col, int *row, int32_t *x)
{
    for (const G &g : L.g) {
        if ((int)g.byte >= col) {
            *row = g.row;
            *x = g.x;
            return;
        }
    }
    *row = (int)L.rows.size() - 1;
    *x = 0;
    if (!L.g.empty()) {
        const G &g = L.g.back();
        *row = g.row;
        *x = g.x + g.w;
    } else if (s_mode == Mode::Document) {
        *x = 0;
    }
}

// The byte nearest to x on a row.
int hit(const Lay &L, int row, int32_t x)
{
    if (row < 0) row = 0;
    if (row >= (int)L.rows.size()) row = (int)L.rows.size() - 1;
    const Row &R = L.rows[(size_t)row];
    const bool lastRow = row + 1 == (int)L.rows.size();
    for (uint32_t i = R.g0; i < R.g1; ++i) {
        const G &g = L.g[i];
        if (!(g.flags & kDraw) && !(g.flags & kTab)) continue;
        if (x < g.x + g.w / 2) return (int)g.byte;
    }
    if (lastRow) return (int)s_text->line(L.line).size();
    // The end of a wrapped row: before its trailing blank.
    for (uint32_t i = R.g1; i > R.g0; --i) {
        const G &g = L.g[i - 1];
        if (g.flags & kDraw) return (int)((g.flags & kSpace) ? g.byte : g.byte + g.len);
    }
    return R.g0 < L.g.size() ? (int)L.g[R.g0].byte : 0;
}

int32_t textLeft()
{
    return s_mode == Mode::Document ? kDocPadX : s_gutter + 8 - s_scrollX;
}

// ---- view ------------------------------------------------------------------------------

uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}

uint32_t signature(const Lay &L)
{
    uint32_t h = 2166136261u;
    const Str &s = s_text->line(L.line);
    h = fnv(h, s.data(), s.size());
    const int32_t vals[] = {L.line, L.y, L.h, (int32_t)L.raw, s_scrollX, s_gutter, (int32_t)s_marks, (int32_t)L.geo};
    h = fnv(h, vals, sizeof vals);
    const Pos c = s_text->cursor(), a = s_text->selStart(), b = s_text->selEnd();
    const int32_t cur[] = {c.line == L.line ? c.col : -1,
                           (a.line <= L.line && b.line >= L.line && s_text->hasSelection())
                               ? (a.line == L.line ? a.col : -1)
                               : -2,
                           (a.line <= L.line && b.line >= L.line && s_text->hasSelection())
                               ? (b.line == L.line ? b.col : -1)
                               : -2,
                           c.line == L.line ? 1 : 0};
    h = fnv(h, cur, sizeof cur);
    if (s_mode == Mode::Code) {
        const int32_t current = c.line == L.line;
        h = fnv(h, &current, sizeof current);
    }
    return h;
}

void updateGutter()
{
    if (s_mode != Mode::Code) {
        s_gutter = 0;
        return;
    }
    int digits = 1;
    for (int n = s_text->lineCount(); n >= 10; n /= 10) ++digits;
    digits = std::max(digits, 3);
    s_gutter = digits * glyphW(s_face[kMono], '0', 0) + 16;
}

// The cursor in view: moves s_top / s_topRow (and s_scrollX in code mode).
void follow()
{
    const Pos c = s_text->cursor();
    Lay &T = *s_tmp;
    Lay &U = *s_tmp2;
    layout(c.line, T, rawFor(c.line));
    int row;
    int32_t x;
    locate(T, c.col, &row, &x);
    row = std::clamp(row, 0, (int)T.rows.size() - 1);
    const Row &R = T.rows[(size_t)row];
    const int32_t H = viewH() - kPadTop;
    if (c.line < s_top || (c.line == s_top && row < s_topRow)) {
        s_top = c.line;
        s_topRow = row;
    } else {
        // From the top of the view to the bottom of the cursor's row.
        bool fits = c.line - s_top <= 200;  // farther than that cannot be on screen
        int32_t acc = 0;
        for (int k = s_top; fits && k < c.line; ++k) {
            layout(k, U, rawFor(k));
            const int32_t skip = k == s_top ? U.rows[(size_t)std::min(s_topRow, (int)U.rows.size() - 1)].y : 0;
            acc += U.h - skip;
            if (acc > H) fits = false;
        }
        if (fits) {
            const int32_t skip = c.line == s_top ? T.rows[(size_t)std::min(s_topRow, (int)T.rows.size() - 1)].y : 0;
            fits = acc + R.y + R.h - skip <= H;
        }
        if (!fits) {  // the cursor's row goes to the bottom: walk up from it
            int32_t need = R.y + R.h;
            int top = c.line, topRow = 0;
            if (need > H) {
                topRow = row;
            } else {
                for (int k = c.line - 1; k >= 0; --k) {
                    layout(k, U, rawFor(k));
                    if (need + U.h <= H) {
                        need += U.h;
                        top = k;
                        topRow = 0;
                        continue;
                    }
                    for (size_t r = 0; r < U.rows.size(); ++r) {
                        if (need + U.h - U.rows[r].y <= H) {
                            top = k;
                            topRow = (int)r;
                            break;
                        }
                    }
                    break;
                }
            }
            s_top = top;
            s_topRow = topRow;
        }
    }
    if (s_mode == Mode::Code) {
        const int32_t w = viewW() - s_gutter - 16;
        if (x < s_scrollX) s_scrollX = std::max<int32_t>(0, x - w / 4);
        else if (x > s_scrollX + w - 16) s_scrollX = x - w + w / 4;
    } else {
        s_scrollX = 0;
    }
}

void relayout()
{
    const Dirty d = s_text->takeDirty();
    if (d.any()) invalidateStates(d.from);
    s_top = std::clamp(s_top, 0, s_text->lineCount() - 1);
    const int32_t oldGutter = s_gutter;
    updateGutter();
    if (s_follow) follow();

    std::swap(s_lays, s_old);
    Vec<Lay> &lays = *s_lays;
    const int32_t H = viewH();
    size_t n = 0;
    int32_t y = kPadTop;
    for (int line = s_top; line < s_text->lineCount() && y < H; ++line) {
        if (n >= lays.size()) lays.emplace_back();
        Lay &L = lays[n++];
        layout(line, L, rawFor(line));
        if (line == s_top) {
            if (s_topRow >= (int)L.rows.size()) s_topRow = (int)L.rows.size() - 1;
            if (s_topRow < 0) s_topRow = 0;
            y -= L.rows[(size_t)s_topRow].y;
        }
        L.y = y;
        y += L.h;
        L.sig = signature(L);
    }
    // Keep the spare Lays (their buffers), but mark them unused.
    for (size_t k = n; k < lays.size(); ++k) lays[k].line = -1;

    // Invalidate what changed: slot by slot.
    const Vec<Lay> &old = *s_old;
    if (oldGutter != s_gutter) {
        lv_obj_invalidate(s_obj);
        return;
    }
    lv_area_t box;
    lv_obj_get_content_coords(s_obj, &box);
    const size_t slots = std::max(old.size(), lays.size());
    for (size_t k = 0; k < slots; ++k) {
        const bool hasOld = k < old.size() && old[k].line >= 0;
        const bool hasNew = k < lays.size() && lays[k].line >= 0;
        if (hasOld && hasNew && old[k].sig == lays[k].sig) continue;
        for (int pass = 0; pass < 2; ++pass) {
            const Lay *L = pass == 0 ? (hasOld ? &old[k] : nullptr) : (hasNew ? &lays[k] : nullptr);
            if (L == nullptr) continue;
            lv_area_t a = {box.x1 - 1000, box.y1 + L->y - 2, box.x2 + 1000, box.y1 + L->y + L->h + 2};
            if (k + 1 >= slots || !(k + 1 < lays.size() && lays[k + 1].line >= 0)) a.y2 = box.y2;  // the empty tail
            lv_obj_invalidate_area(s_obj, &a);
        }
    }
}

void edited()
{
    s_follow = true;
    s_goalX = -1;
    // Budget 10 ms per key on the UI task (docs/apps/word.md); say so when over half.
    const int64_t t0 = esp_timer_get_time();
    relayout();
    const int64_t dt = esp_timer_get_time() - t0;
    if (dt > 5000) ESP_LOGW("word", "relayout after an edit: %d us (%d lines)", (int)dt, s_text->lineCount());
    if (s_onEdit) s_onEdit();
    if (s_onCursor) s_onCursor();
}

void moved()
{
    s_follow = true;
    const int64_t t0 = esp_timer_get_time();
    relayout();
    const int64_t dt = esp_timer_get_time() - t0;
    if (dt > 5000) ESP_LOGW("word", "relayout after a move: %d us (line %d of %d)", (int)dt, s_text->cursor().line, s_text->lineCount());
    if (s_onCursor) s_onCursor();
}

// ---- drawing -----------------------------------------------------------------------------

void fillRect(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, Role role)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = hb::theme::color(role);
    d.bg_opa = LV_OPA_COVER;
    const lv_area_t a = {x1, y1, x2, y2};
    lv_draw_rect(layer, &d, &a);
}

void drawText(lv_layer_t *layer, const char *txt, uint32_t len, const lv_font_t *f, Role role, uint8_t decor,
              int32_t x, int32_t y, int32_t w)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = txt;
    d.text_length = len;
    d.text_local = 1;
    d.font = f;
    d.color = hb::theme::color(role);
    d.decor = (lv_text_decor_t)decor;
    d.flag = LV_TEXT_FLAG_EXPAND;
    const lv_area_t a = {x, y, x + w + 8, y + f->line_height};
    lv_draw_label(layer, &d, &a);
}

void drawLine(lv_layer_t *layer, const Lay &L, const lv_area_t &box, const lv_area_t &clip)
{
    const int32_t top = box.y1 + L.y;
    if (top > clip.y2 || top + L.h < clip.y1) return;
    const Str &s = s_text->line(L.line);
    const int32_t left = box.x1 + textLeft();
    const Pos c = s_text->cursor();
    const bool sel = s_text->hasSelection() && s_text->selStart().line <= L.line && s_text->selEnd().line >= L.line;
    const int selA = !sel ? 0 : s_text->selStart().line == L.line ? s_text->selStart().col : 0;
    const int selB = !sel ? 0 : s_text->selEnd().line == L.line ? s_text->selEnd().col : INT32_MAX;
    const lv_font_t *body = s_face[kBody];

    // Backgrounds: the current line in code mode, code blocks.
    if (s_mode == Mode::Code && c.line == L.line && !s_text->hasSelection())
        fillRect(layer, box.x1 + s_gutter, top, box.x2, top + L.h - 1, Role::BgRecessed);
    if (L.mark == Mark::CodeBg) fillRect(layer, box.x1 + kDocPadX, top, box.x2 - kDocPadX, top + L.h - 1, Role::BgRecessed);

    // Block marks.
    if (!L.rows.empty()) {
        const Row &R0 = L.rows[0];
        const int32_t mid = top + R0.y + R0.asc - body->line_height / 3;
        switch (L.mark) {
            case Mark::Bullet: {
                const int32_t r = std::max<int32_t>(3, body->line_height / 8);
                const int32_t cx = left + L.markX + body->line_height / 2;
                lv_draw_rect_dsc_t d;
                lv_draw_rect_dsc_init(&d);
                d.bg_color = hb::theme::color(Role::Ink);
                d.radius = LV_RADIUS_CIRCLE;
                const lv_area_t a = {cx - r, mid - r, cx + r, mid + r};
                lv_draw_rect(layer, &d, &a);
                break;
            }
            case Mark::Box:
            case Mark::BoxChecked: {
                const int32_t sz = body->line_height * 2 / 3;
                const int32_t x = left + L.markX + (body->line_height - sz) / 2;
                const int32_t y = top + R0.y + R0.asc - sz + 2;
                lv_draw_rect_dsc_t d;
                lv_draw_rect_dsc_init(&d);
                d.bg_opa = LV_OPA_TRANSP;
                d.border_color = hb::theme::color(Role::Ink);
                d.border_width = 2;
                d.border_opa = LV_OPA_COVER;
                const lv_area_t a = {x, y, x + sz - 1, y + sz - 1};
                lv_draw_rect(layer, &d, &a);
                if (L.mark == Mark::BoxChecked) fillRect(layer, x + 5, y + 5, x + sz - 6, y + sz - 6, Role::Ink);
                break;
            }
            case Mark::Quote: fillRect(layer, left + L.markX, top, left + L.markX + 3, top + L.h - kRowGap, Role::Rule); break;
            case Mark::Rule: {
                const int32_t y = top + L.h / 2;
                fillRect(layer, left, y - 1, box.x2 - kDocPadX, y, Role::Rule);
                break;
            }
            case Mark::TableRule: {
                const int32_t y = top + L.h / 2;
                fillRect(layer, left, y - 1, std::min<int32_t>(left + L.markX, box.x2), y, Role::Rule);
                break;
            }
            default: break;
        }
    }

    // Line number.
    if (s_mode == Mode::Code) {
        char num[12];
        snprintf(num, sizeof num, "%d", L.line + 1);
        const lv_font_t *f = s_face[kMono];
        const int32_t w = (int32_t)strlen(num) * glyphW(f, '0', 0);
        drawText(layer, num, (uint32_t)strlen(num), f, c.line == L.line ? Role::InkMuted : Role::InkFaint, 0,
                 box.x1 + s_gutter - 12 - w, top + (L.rows.empty() ? 0 : L.rows[0].y), w);
    }

    // Text: runs of glyphs with the same face, colour, decoration and selection.
    // In code mode text scrolled left must not cover the gutter: draw tasks
    // take the layer's clip as it is when they are added.
    const lv_area_t savedClip = layer->_clip_area;
    if (s_mode == Mode::Code) layer->_clip_area.x1 = std::max(clip.x1, box.x1 + s_gutter);
    for (const Row &R : L.rows) {
        const int32_t rowTop = top + R.y;
        if (rowTop > clip.y2 || rowTop + R.h < clip.y1) continue;
        // Selection behind the row.
        if (sel) {
            int32_t sx1 = INT32_MAX, sx2 = INT32_MIN;
            for (uint32_t i = R.g0; i < R.g1; ++i) {
                const G &g = L.g[i];
                if ((int)g.byte >= selA && (int)g.byte < selB && (g.flags & (kDraw | kTab))) {
                    sx1 = std::min(sx1, g.x);
                    sx2 = std::max(sx2, g.x + g.w);
                }
            }
            const bool lastRow = &R == &L.rows.back();
            if (lastRow && selB == INT32_MAX) {  // the line end is selected
                const int32_t endX = R.g1 > R.g0 ? L.g[R.g1 - 1].x + L.g[R.g1 - 1].w : 0;
                sx1 = std::min(sx1, endX);
                sx2 = std::max(sx2, endX + glyphW(s_face[kBody], ' ', 0));
            }
            if (sx1 < sx2) fillRect(layer, left + sx1, rowTop, left + sx2 - 1, rowTop + R.h - kRowGap, Role::SelectionBg);
        }
        uint32_t i = R.g0;
        while (i < R.g1) {
            const G &g = L.g[i];
            if (!(g.flags & kDraw) || (g.flags & kTab)) {
                if ((g.flags & kTab) && s_marks)
                    drawText(layer, "\xE2\x86\x92", 3, s_mode == Mode::Code ? s_face[kMono] : hb::theme::bold(22),
                             Role::InkFaint, 0, left + g.x, rowTop + R.asc - asc(s_face[kMono]), g.w);
                ++i;
                continue;
            }
            const bool gs = sel && (int)g.byte >= selA && (int)g.byte < selB;
            if (g.flags & kMarkDot) {
                const lv_font_t *mf = s_mode == Mode::Code ? s_face[kMono] : hb::theme::bold(22);
                drawText(layer, "\xC2\xB7", 2, mf, gs ? Role::SelectionInk : Role::InkFaint, 0, left + g.x,
                         rowTop + R.asc - asc(mf), g.w);
                ++i;
                continue;
            }
            uint32_t j = i + 1;
            while (j < R.g1) {
                const G &h = L.g[j];
                const bool hs = sel && (int)h.byte >= selA && (int)h.byte < selB;
                if (!(h.flags & kDraw) || (h.flags & (kTab | kMarkDot)) || h.face != g.face || h.role != g.role ||
                    h.decor != g.decor || hs != gs || h.byte != L.g[j - 1].byte + L.g[j - 1].len)
                    break;
                ++j;
            }
            const G &last = L.g[j - 1];
            const lv_font_t *f = s_face[g.face];
            const int32_t x = left + g.x;
            if (x < clip.x2 && left + last.x + last.w > clip.x1)
                drawText(layer, s.data() + g.byte, last.byte + last.len - g.byte, f,
                         gs ? Role::SelectionInk : (Role)g.role, g.decor, x, rowTop + R.asc - asc(f),
                         last.x + last.w - g.x);
            i = j;
        }
    }

    layer->_clip_area = savedClip;

    // Formatting marks: ¶ at the line end.
    if (s_marks && !L.rows.empty()) {
        const Row &R = L.rows.back();
        const int32_t endX = R.g1 > R.g0 ? L.g[R.g1 - 1].x + L.g[R.g1 - 1].w : 0;
        const lv_font_t *mf = s_mode == Mode::Code ? s_face[kMono] : hb::theme::bold(22);
        drawText(layer, "\xC2\xB6", 2, mf, Role::InkFaint, 0, left + endX + 2, top + R.y + R.asc - asc(mf), 20);
    }

    // The cursor: a 2 px bar (no blinking: calm, and no redraws while idle).
    if (c.line == L.line && !s_ro) {
        int row;
        int32_t x;
        locate(L, c.col, &row, &x);
        if (row >= 0 && row < (int)L.rows.size()) {
            const Row &R = L.rows[(size_t)row];
            fillRect(layer, left + x - 1, top + R.y, left + x, top + R.y + R.h - kRowGap, Role::Ink);
        }
    }
}

void drawCb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_content_coords(s_obj, &box);
    const lv_area_t clip = layer->_clip_area;
    if (s_mode == Mode::Code) fillRect(layer, box.x1, box.y1, box.x1 + s_gutter - 4, box.y2, Role::BgRecessed);
    for (const Lay &L : *s_lays) {
        if (L.line < 0) break;
        drawLine(layer, L, box, clip);
    }
}

// ---- vertical moves ------------------------------------------------------------------------

void moveVertical(int dir, bool extend)
{
    const Pos c = s_text->cursor();
    Lay &T = *s_tmp;
    layout(c.line, T, rawFor(c.line));
    int row;
    int32_t x;
    locate(T, c.col, &row, &x);
    const int32_t goal = s_goalX >= 0 ? s_goalX : x;
    int line = c.line, target = row + dir;
    if (target < 0) {
        if (line == 0) {
            s_text->moveTo(Pos{0, 0}, extend);
            s_goalX = -1;
            return;
        }
        --line;
        layout(line, T, true);  // raw: the cursor will be on it
        target = (int)T.rows.size() - 1;
    } else if (target >= (int)T.rows.size()) {
        if (line + 1 >= s_text->lineCount()) {
            s_text->moveTo(Pos{line, (int)s_text->line(line).size()}, extend);
            s_goalX = -1;
            return;
        }
        ++line;
        layout(line, T, true);
        target = 0;
    } else if (!T.raw) {
        layout(line, T, true);
    }
    s_text->moveTo(Pos{line, hit(T, target, goal)}, extend);
    s_goalX = goal;
}

int pageRows() { return std::max(1, (int)(viewH() / (s_face[kBody]->line_height + kRowGap)) - 2); }

// ---- editing keys -----------------------------------------------------------------------

bool refuseReadOnly()
{
    if (!s_ro) return false;
    hb::shell::toast("Read only");
    return true;
}

// ---- tables: the structure is kept (docs/apps/word.md "Tables") -----------------------
// Styled view only; Raw view (code mode) edits the table as plain text.

bool tablesKept() { return s_mode == Mode::Document && !s_marks; }
bool inTableLine(int line) { return tablesKept() && isTableLine(line); }

std::string_view lineView(int i)
{
    const Str &s = s_text->line(i);
    return std::string_view(s.data(), s.size());
}

// The run of table lines around `line`.
void tableRun(int line, int *first, int *last)
{
    *first = *last = line;
    while (*first > 0 && isTableLine(*first - 1)) --*first;
    while (*last + 1 < s_text->lineCount() && isTableLine(*last + 1)) ++*last;
}

// May [a, b) become `ins`? Says why not unless `silent`.
bool tableAllows(Pos a, Pos b, std::string_view ins, bool silent = false)
{
    if (!tablesKept() || tb::editAllowed(*s_text, a, b, ins)) return true;
    if (silent) return false;
    if (b < a) std::swap(a, b);
    const char *why = "Edit inside one cell, or select whole rows";
    if (ins.find('|') != std::string_view::npos) why = "A | would split the cell - Tab goes to the next cell";
    else if (ins.find('\n') != std::string_view::npos) why = "No line breaks in a cell - Enter adds a row";
    else if (a.line == b.line && tb::isSeparator(lineView(a.line))) why = "The rule under the header takes no text";
    hb::shell::toast(why);
    return false;
}

// Typing at a cursor outside the cells (before the first pipe, after the
// closing one) goes into the nearest cell.
void cursorIntoCell()
{
    if (s_text->hasSelection()) return;
    const Pos c = s_text->cursor();
    if (!inTableLine(c.line)) return;
    const uint32_t to = tb::intoCell(lineView(c.line), (uint32_t)c.col);
    if ((int)to != c.col) s_text->moveTo(Pos{c.line, (int)to}, false);
}

Pos charBefore(Pos c)
{
    if (c.col == 0) return c.line > 0 ? Pos{c.line - 1, (int)s_text->line(c.line - 1).size()} : c;
    const Str &s = s_text->line(c.line);
    int k = c.col - 1;
    while (k > 0 && ((unsigned char)s[(size_t)k] & 0xC0) == 0x80) --k;
    return Pos{c.line, k};
}

Pos charAfter(Pos c)
{
    const Str &s = s_text->line(c.line);
    if (c.col >= (int)s.size()) return c.line + 1 < s_text->lineCount() ? Pos{c.line + 1, 0} : c;
    int k = c.col + 1;
    while (k < (int)s.size() && ((unsigned char)s[(size_t)k] & 0xC0) == 0x80) ++k;
    return Pos{c.line, k};
}

// Cursor into cell k of a line (its entry point); with `select`, the cell's
// text selected so typing replaces it (Tab, as in a spreadsheet).
void toCell(int line, int k, bool select = false)
{
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(line), cs);
    if (cs.empty()) return;
    k = std::clamp(k, 0, (int)cs.size() - 1);
    uint32_t a, b;
    tb::trimmed(lineView(line), cs[(size_t)k], &a, &b);
    if (select && a < b) {
        s_text->moveTo(Pos{line, (int)a}, false);
        s_text->moveTo(Pos{line, (int)b}, true);
        return;
    }
    s_text->moveTo(Pos{line, (int)tb::entry(lineView(line), cs[(size_t)k])}, false);
}

// An empty row below `line` (after the rule when `line` is the header), the
// cursor in its first cell.
void addRowBelow(int line)
{
    if (line + 1 < s_text->lineCount() && tb::isSeparator(lineView(line + 1))) ++line;
    int n = tb::cellCount(lineView(line));
    if (n <= 0) n = 1;
    const Str row = tb::emptyRow(n);
    const int len = (int)s_text->line(line).size();
    Str ins("\n");
    ins += row;
    s_text->replace(Pos{line, len}, Pos{line, len}, std::string_view(ins.data(), ins.size()));
    toCell(line + 1, 0);
}

// Every cell of the row blank.
bool emptyRow(int line)
{
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(line), cs);
    for (const tb::Cell &c : cs) {
        uint32_t a, b;
        tb::trimmed(lineView(line), c, &a, &b);
        if (a < b) return false;
    }
    return true;
}

// Tab in a table: the next cell, the next row's first, or a new row.
void nextCell()
{
    const Pos c = s_text->cursor();
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(c.line), cs);
    const int k = tb::cellAt(cs, (uint32_t)c.col);
    if (k + 1 < (int)cs.size() && !tb::isSeparator(lineView(c.line))) {
        toCell(c.line, k + 1, true);
        return;
    }
    int first, last;
    tableRun(c.line, &first, &last);
    for (int i = c.line + 1; i <= last; ++i)
        if (!tb::isSeparator(lineView(i))) {
            toCell(i, 0, true);
            return;
        }
    if (refuseReadOnly()) return;
    addRowBelow(c.line);
}

// Shift+Tab (USB keyboards): the previous cell.
void prevCell()
{
    const Pos c = s_text->cursor();
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(c.line), cs);
    const int k = tb::cellAt(cs, (uint32_t)c.col);
    if (k > 0 && !tb::isSeparator(lineView(c.line))) {
        toCell(c.line, k - 1, true);
        return;
    }
    int first, last;
    tableRun(c.line, &first, &last);
    for (int i = c.line - 1; i >= first; --i)
        if (!tb::isSeparator(lineView(i))) {
            toCell(i, tb::cellCount(lineView(i)) - 1, true);
            return;
        }
}

const char *indentUnit() { return s_mode == Mode::Code ? (s_usesTabs ? "\t" : "    ") : "  "; }

// Blanks only before the cursor (an indent being typed).
bool onlyIndentBefore(const Pos &c)
{
    const Str &line = s_text->line(c.line);
    for (int i = 0; i < c.col && i < (int)line.size(); ++i)
        if (line[(size_t)i] != ' ' && line[(size_t)i] != '\t') return false;
    return true;
}

// Code mode: Backspace in an indent of spaces removes one unit (to the
// previous multiple of 4).
bool backIndent()
{
    if (s_mode != Mode::Code || s_usesTabs || s_text->hasSelection()) return false;
    const Pos c = s_text->cursor();
    if (c.col == 0 || !onlyIndentBefore(c)) return false;
    const int to = ((c.col - 1) / kTabCols) * kTabCols;
    s_text->replace(Pos{c.line, to}, c, "");
    s_text->moveTo(Pos{c.line, to}, false);
    return true;
}

// Code mode: a closing bracket typed into an indent steps back one unit.
void closeBracket()
{
    const Pos c = s_text->cursor();
    if (s_mode != Mode::Code || s_text->hasSelection() || c.col == 0 || !onlyIndentBefore(c)) return;
    const int unit = s_usesTabs ? 1 : kTabCols;
    const int to = std::max(0, c.col - unit);
    s_text->replace(Pos{c.line, to}, c, "");
    s_text->moveTo(Pos{c.line, to}, false);
}

void enter()
{
    if (refuseReadOnly()) return;
    if (s_mode == Mode::Code) {
        // Keep the indent; one more after an opening bracket or a Python ':'.
        const Pos c = s_text->cursor();
        const Str &line = s_text->line(c.line);
        int k = std::min(c.col, (int)line.size());
        while (k > 0 && (line[(size_t)k - 1] == ' ' || line[(size_t)k - 1] == '\t')) --k;
        const char last = k > 0 ? line[(size_t)k - 1] : '\0';
        const bool more = last == '{' || last == '[' || last == '(' || (last == ':' && s_lang == Lang::Python);
        s_text->beginGroup();
        s_text->newline(true);
        if (more) s_text->type(indentUnit());
        s_text->endGroup();
        return;
    }
    const Pos c = s_text->cursor();
    if (s_text->hasSelection()) {
        if (!tableAllows(s_text->selStart(), s_text->selEnd(), "\n")) return;
    } else if (inTableLine(c.line)) {  // Enter in a row adds a row below
        int first, last;
        tableRun(c.line, &first, &last);
        if (c.line == last && c.line > first && !tb::isSeparator(lineView(c.line)) && emptyRow(c.line)) {
            s_text->setLine(c.line, "");  // an empty last row ends the table, as an empty item ends a list
            s_text->moveTo(Pos{c.line, 0}, false);
            return;
        }
        addRowBelow(c.line);
        return;
    }
    const Str &line = s_text->line(c.line);
    MdState st;
    const LineInfo info = classify(line, st);
    const bool item = info.listItem() || info.block == Block::Quote;
    if (item && !s_text->hasSelection()) {
        const Str cont = continuation(line);
        if (cont.empty()) {  // an empty item ends the list
            s_text->setLine(c.line, "");
            s_text->moveTo(Pos{c.line, 0}, false);
            return;
        }
        if (c.col >= (int)info.prefix) {
            s_text->beginGroup();
            s_text->newline(false);
            s_text->type(std::string_view(cont.data(), cont.size()));
            s_text->endGroup();
            return;
        }
    }
    s_text->newline(info.block == Block::Code);
}

void tab(bool back)
{
    const bool oneLine = s_text->selStart().line == s_text->selEnd().line;
    if (oneLine && inTableLine(s_text->cursor().line)) {  // a cell's text selected by Tab still tabs on
        back ? prevCell() : nextCell();
        return;
    }
    if (refuseReadOnly()) return;
    if (s_text->hasSelection()) {  // indenting the selected lines would cut a row
        for (int i = s_text->selStart().line; i <= s_text->selEnd().line; ++i)
            if (inTableLine(i)) {
                hb::shell::toast("Tab does not indent a table");
                return;
            }
    }
    const Pos c = s_text->cursor();
    const Str &line = s_text->line(c.line);
    const char *unit = indentUnit();
    const int ulen = (int)strlen(unit);
    MdState st;
    const LineInfo info = classify(line, st);
    const bool atStart = s_mode == Mode::Document && (info.listItem() || info.block == Block::Quote);
    if (back) {
        int n = 0;
        while (n < ulen && n < (int)line.size() && (line[(size_t)n] == ' ' || line[(size_t)n] == '\t')) {
            ++n;
            if (line[(size_t)n - 1] == '\t') break;
        }
        if (n == 0) return;
        s_text->replace(Pos{c.line, 0}, Pos{c.line, n}, "");
        s_text->moveTo(Pos{c.line, std::max(0, c.col - n)}, false);
        return;
    }
    if (atStart || s_text->hasSelection()) {  // indent the item (or the selected lines)
        const int a = s_text->hasSelection() ? s_text->selStart().line : c.line;
        const int b = s_text->hasSelection() ? s_text->selEnd().line : c.line;
        s_text->beginGroup();
        for (int i = a; i <= b; ++i) s_text->replace(Pos{i, 0}, Pos{i, 0}, unit);
        s_text->endGroup();
        s_text->moveTo(Pos{c.line, c.col + ulen}, false);
        return;
    }
    s_text->type(unit);
}

void keyCb(lv_event_t *e)
{
    if (!lv_obj_is_visible(s_obj)) return;  // the Documents view is showing
    const uint32_t k = lv_event_get_key(e);
    switch (k) {
        case km::kKeyLeft: s_text->move(Move::Left, false); s_goalX = -1; moved(); return;
        case km::kKeyRight: s_text->move(Move::Right, false); s_goalX = -1; moved(); return;
        case km::kKeyUp: moveVertical(-1, false); moved(); return;
        case km::kKeyDown: moveVertical(1, false); moved(); return;
        case km::kKeyHome: s_text->move(Move::LineStart, false); s_goalX = -1; moved(); return;
        case km::kKeyEnd: s_text->move(Move::LineEnd, false); s_goalX = -1; moved(); return;
        case km::kKeyPageUp:
            for (int i = pageRows(); i > 0; --i) moveVertical(-1, false);
            moved();
            return;
        case km::kKeyPageDown:
            for (int i = pageRows(); i > 0; --i) moveVertical(1, false);
            moved();
            return;
        case km::kKeyBackspace:
            if (refuseReadOnly()) return;
            if (s_text->hasSelection() ? !tableAllows(s_text->selStart(), s_text->selEnd(), "")
                                       : !tableAllows(charBefore(s_text->cursor()), s_text->cursor(), "", true))
                return;  // at a cell's start: nothing (docs/apps/word.md "Tables")
            if (!backIndent()) s_text->backspace();
            edited();
            return;
        case km::kKeyDel:
            if (refuseReadOnly()) return;
            if (s_text->hasSelection() ? !tableAllows(s_text->selStart(), s_text->selEnd(), "")
                                       : !tableAllows(s_text->cursor(), charAfter(s_text->cursor()), "", true))
                return;
            s_text->del();
            edited();
            return;
        case km::kKeyEnter:
            enter();
            edited();
            return;
        case km::kKeyEsc: return;  // the app's
        default: break;
    }
    if (k < 0x20 || k >= 0xF0000) return;
    if (refuseReadOnly()) return;
    char buf[4];
    int n = 0;
    if (k < 0x80) {
        buf[n++] = (char)k;
    } else if (k < 0x800) {
        buf[n++] = (char)(0xC0 | (k >> 6));
        buf[n++] = (char)(0x80 | (k & 0x3F));
    } else if (k < 0x10000) {
        buf[n++] = (char)(0xE0 | (k >> 12));
        buf[n++] = (char)(0x80 | ((k >> 6) & 0x3F));
        buf[n++] = (char)(0x80 | (k & 0x3F));
    } else {
        buf[n++] = (char)(0xF0 | (k >> 18));
        buf[n++] = (char)(0x80 | ((k >> 12) & 0x3F));
        buf[n++] = (char)(0x80 | ((k >> 6) & 0x3F));
        buf[n++] = (char)(0x80 | (k & 0x3F));
    }
    cursorIntoCell();
    if (!tableAllows(s_text->selStart(), s_text->selEnd(), std::string_view(buf, (size_t)n))) {
        moved();
        return;
    }
    if (k == '}' || k == ']' || k == ')') {
        s_text->beginGroup();
        closeBracket();
        s_text->type(std::string_view(buf, (size_t)n));
        s_text->endGroup();
    } else {
        s_text->type(std::string_view(buf, (size_t)n));
    }
    edited();
}

// ---- touch ------------------------------------------------------------------------------

struct Touch {
    lv_point_t start{};
    int32_t lastY = 0;
    int32_t acc = 0;
    bool scrolling = false;
    bool selecting = false;
} s_touch;

bool posAt(lv_point_t p, Pos *out)
{
    lv_area_t box;
    lv_obj_get_content_coords(s_obj, &box);
    const int32_t y = p.y - box.y1, x = p.x - box.x1 - textLeft();
    const Lay *found = nullptr;
    for (const Lay &L : *s_lays) {
        if (L.line < 0) break;
        found = &L;
        if (y < L.y + L.h) break;
    }
    if (found == nullptr) return false;
    // Lay the line as it will look with the cursor on it.
    Lay &T = *s_tmp;
    layout(found->line, T, true);
    int row = 0;
    for (size_t r = 0; r < found->rows.size(); ++r)
        if (y >= found->y + found->rows[r].y) row = (int)r;
    // A raw layout may have other rows; keep the row index in range.
    row = std::min(row, (int)T.rows.size() - 1);
    *out = Pos{found->line, hit(T, row, x)};
    return true;
}

// A tap on a checkbox in document mode ticks it.
bool tapBox(lv_point_t p)
{
    if (s_mode != Mode::Document || s_ro) return false;
    lv_area_t box;
    lv_obj_get_content_coords(s_obj, &box);
    const int32_t y = p.y - box.y1, x = p.x - box.x1 - textLeft();
    for (const Lay &L : *s_lays) {
        if (L.line < 0) break;
        if (y < L.y || y >= L.y + L.h) continue;
        if (L.mark != Mark::Box && L.mark != Mark::BoxChecked) return false;
        const int32_t w = s_face[kBody]->line_height + 8;
        if (x < L.markX - 8 || x > L.markX + w) return false;
        const bool checked = L.mark == Mark::Box;
        const int line = L.line;
        const Str now = withChecked(s_text->line(line), checked);
        s_text->setLine(line, std::string_view(now.data(), now.size()));
        edited();
        if (s_onTick) s_onTick(line, checked);
        return true;
    }
    return false;
}

void scrollRows(int n)
{
    s_follow = false;
    Lay &T = *s_tmp;
    while (n > 0) {
        layout(s_top, T, rawFor(s_top));
        if (s_topRow + 1 < (int)T.rows.size()) {
            ++s_topRow;
        } else if (s_top + 1 < s_text->lineCount()) {
            ++s_top;
            s_topRow = 0;
        } else {
            break;
        }
        --n;
    }
    while (n < 0) {
        if (s_topRow > 0) {
            --s_topRow;
        } else if (s_top > 0) {
            --s_top;
            layout(s_top, T, rawFor(s_top));
            s_topRow = (int)T.rows.size() - 1;
        } else {
            break;
        }
        ++n;
    }
    relayout();
}

void touchCb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    // The keypad's Enter also sends PRESSED / SHORT_CLICKED to the focused
    // object: only the touch screen places the cursor.
    if (indev == nullptr || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    switch (code) {
        case LV_EVENT_PRESSED:
            s_touch = Touch{};
            s_touch.start = p;
            s_touch.lastY = p.y;
            break;
        case LV_EVENT_LONG_PRESSED: {
            if (s_touch.scrolling) break;
            Pos pos;
            if (posAt(s_touch.start, &pos)) {
                s_text->moveTo(pos, false);
                s_touch.selecting = true;
                moved();
            }
            break;
        }
        case LV_EVENT_PRESSING: {
            if (s_touch.selecting) {
                Pos pos;
                if (posAt(p, &pos)) {
                    s_text->moveTo(pos, true);
                    moved();
                }
                break;
            }
            const int32_t dy = p.y - s_touch.lastY;
            if (!s_touch.scrolling && LV_ABS(p.y - s_touch.start.y) > 12) s_touch.scrolling = true;
            if (s_touch.scrolling) {
                s_touch.lastY = p.y;
                s_touch.acc += dy;
                const int32_t rowH = s_face[kBody]->line_height + kRowGap;
                const int rows = (int)(-s_touch.acc / rowH);
                if (rows != 0) {
                    s_touch.acc += rows * rowH;
                    scrollRows(rows);
                }
            }
            break;
        }
        case LV_EVENT_SHORT_CLICKED: {
            if (s_touch.scrolling || s_touch.selecting) break;
            if (tapBox(p)) break;
            Pos pos;
            if (posAt(p, &pos)) {
                s_text->moveTo(pos, false);
                s_goalX = -1;
                moved();
            }
            break;
        }
        default: break;
    }
}

void sizeCb(lv_event_t *) { relayout(), lv_obj_invalidate(s_obj); }

template <typename T>
T *psNew()
{
    void *m = lv_malloc(sizeof(T));
    return new (m) T();
}

}  // namespace

// ---- public -------------------------------------------------------------------------------

lv_obj_t *create(lv_obj_t *parent, lv_group_t *group)
{
    s_text = psNew<Text>();
    s_states = psNew<Vec<uint8_t>>();
    s_lays = psNew<Vec<Lay>>();
    s_old = psNew<Vec<Lay>>();
    s_tmp = psNew<Lay>();
    s_tmp2 = psNew<Lay>();
    s_spans = psNew<Vec<Span>>();
    s_runs = psNew<Vec<Run>>();
    s_cells = psNew<Vec<tb::Cell>>();
    s_measure = psNew<Lay>();
    chooseFaces();

    s_obj = lv_obj_create(parent);
    lv_obj_remove_style_all(s_obj);
    lv_obj_add_style(s_obj, hb::theme::field(), 0);
    lv_obj_set_size(s_obj, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(s_obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_obj, drawCb, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(s_obj, keyCb, LV_EVENT_KEY, nullptr);
    lv_obj_add_event_cb(s_obj, touchCb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(s_obj, touchCb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(s_obj, touchCb, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(s_obj, touchCb, LV_EVENT_SHORT_CLICKED, nullptr);
    lv_obj_add_event_cb(s_obj, sizeCb, LV_EVENT_SIZE_CHANGED, nullptr);
    if (group != nullptr) lv_group_add_obj(group, s_obj);
    return s_obj;
}

Text &text() { return *s_text; }
Mode mode() { return s_mode; }
Lang lang() { return s_lang; }
bool showMarks() { return s_marks; }
bool readOnly() { return s_ro; }
void setOnEdit(Notify fn) { s_onEdit = fn; }
void setOnCursor(Notify fn) { s_onCursor = fn; }

void setMode(Mode m, Lang l)
{
    s_mode = m;
    s_lang = l;
    s_statesValid = 1;
    s_scrollX = 0;
    s_top = s_topRow = 0;  // follow() brings the cursor back into view
    chooseFaces();
    s_follow = true;
    relayout();
    lv_obj_invalidate(s_obj);
}

void setZoom(int level)
{
    s_zoom = std::clamp(level, 0, 3);
    chooseFaces();
    s_follow = true;
    relayout();
    lv_obj_invalidate(s_obj);
}

void setShowMarks(bool on)
{
    s_marks = on;
    relayout();
    lv_obj_invalidate(s_obj);
}

void setReadOnly(bool ro)
{
    s_ro = ro;
    lv_obj_invalidate(s_obj);
}

void reset()
{
    dropTableGeo();  // a loaded text starts its versions again
    s_top = s_topRow = 0;
    s_scrollX = 0;
    s_goalX = -1;
    s_statesValid = 1;
    s_follow = true;
    s_usesTabs = false;
    for (int i = 0; i < s_text->lineCount() && i < 2000; ++i)
        if (!s_text->line(i).empty() && s_text->line(i)[0] == '\t') {
            s_usesTabs = true;
            break;
        }
    relayout();
    lv_obj_invalidate(s_obj);
    if (s_onCursor) s_onCursor();
}

void refresh() { edited(); }

void lineStart()
{
    s_text->move(Move::LineStart, false);
    s_goalX = -1;
    moved();
}

void lineEnd()
{
    s_text->move(Move::LineEnd, false);
    s_goalX = -1;
    moved();
}

void pageUp()
{
    for (int i = pageRows(); i > 0; --i) moveVertical(-1, false);
    moved();
}

void pageDown()
{
    for (int i = pageRows(); i > 0; --i) moveVertical(1, false);
    moved();
}

bool chord(const hb::input::KeyEvent &ev)
{
    const uint32_t k = ev.key.code;
    const uint8_t m = ev.key.mods;
    const bool alt = (m & km::kAlt) != 0, shift = (m & km::kShift) != 0, ctrl = (m & km::kCtrl) != 0;
    if (m == 0 && k == km::kKeyNext) {
        tab(false);
        edited();
        return true;
    }
    if (k == km::kKeyPrev || (shift && k == km::kKeyNext)) {
        tab(true);
        edited();
        return true;
    }
    // Ctrl+Alt+arrows: line start / end, page up / down — the Tab5 keyboard has
    // no Home / End / PgUp / PgDn (the user's choice, 2026-12-20).
    if (ctrl && alt && !shift) {
        switch (k) {
            case km::kKeyLeft: lineStart(); return true;
            case km::kKeyRight: lineEnd(); return true;
            case km::kKeyUp: pageUp(); return true;
            case km::kKeyDown: pageDown(); return true;
            default: return false;
        }
    }
    const bool extend = alt || shift;
    if (!ctrl && !extend) return false;
    switch (k) {
        case km::kKeyLeft: s_text->move(ctrl ? Move::WordLeft : Move::Left, extend); break;
        case km::kKeyRight: s_text->move(ctrl ? Move::WordRight : Move::Right, extend); break;
        case km::kKeyUp:
            if (ctrl) s_text->move(Move::DocStart, extend);
            else moveVertical(-1, true);
            break;
        case km::kKeyDown:
            if (ctrl) s_text->move(Move::DocEnd, extend);
            else moveVertical(1, true);
            break;
        case km::kKeyHome: s_text->move(ctrl ? Move::DocStart : Move::LineStart, extend); break;
        case km::kKeyEnd: s_text->move(ctrl ? Move::DocEnd : Move::LineEnd, extend); break;
        case km::kKeyPageUp:
            for (int i = pageRows(); i > 0; --i) moveVertical(-1, extend);
            break;
        case km::kKeyPageDown:
            for (int i = pageRows(); i > 0; --i) moveVertical(1, extend);
            break;
        default: return false;
    }
    if (k != km::kKeyUp && k != km::kKeyDown && k != km::kKeyPageUp && k != km::kKeyPageDown) s_goalX = -1;
    moved();
    return true;
}

// The shared clipboard (hb_clipboard.h): what Calc copies pastes here too.
void copySelection()
{
    const Str s = s_text->selectedText();
    hb::clipboard::set(std::string_view(s.data(), s.size()));
}

void copy()
{
    if (!s_text->hasSelection()) {
        hb::shell::toast("Nothing selected");
        return;
    }
    copySelection();
}

void cut()
{
    if (refuseReadOnly()) return;
    if (!s_text->hasSelection()) {
        hb::shell::toast("Nothing selected");
        return;
    }
    if (!tableAllows(s_text->selStart(), s_text->selEnd(), "")) return;
    copySelection();
    s_text->backspace();
    edited();
}

void paste()
{
    if (refuseReadOnly()) return;
    const std::string_view clip = hb::clipboard::get();
    if (clip.empty()) {
        hb::shell::toast("Nothing to paste");
        return;
    }
    cursorIntoCell();
    if (!tableAllows(s_text->selStart(), s_text->selEnd(), clip)) return;
    s_text->breakUndo();
    const Pos a = s_text->selStart();
    const Pos end = s_text->replace(a, s_text->selEnd(), clip);
    s_text->moveTo(end, false);
    edited();
}

void undo()
{
    if (refuseReadOnly()) return;
    if (!s_text->canUndo()) {
        hb::shell::toast("Nothing to undo");
        return;
    }
    s_text->undo();
    edited();
}

void redo()
{
    if (refuseReadOnly()) return;
    if (!s_text->canRedo()) {
        hb::shell::toast("Nothing to redo");
        return;
    }
    s_text->redo();
    edited();
}

void selectAll()
{
    s_text->selectAll();
    moved();
}

static bool eqNoCase(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a | 0x20);
    if (b >= 'A' && b <= 'Z') b = (char)(b | 0x20);
    return a == b;
}

static int findIn(const Str &s, std::string_view needle, int from)
{
    if (needle.empty() || s.size() < needle.size()) return -1;
    for (size_t i = (size_t)std::max(0, from); i + needle.size() <= s.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && eqNoCase(s[i + k], needle[k])) ++k;
        if (k == needle.size()) return (int)i;
    }
    return -1;
}

bool find(const char *needle)
{
    const std::string_view nd(needle);
    if (nd.empty()) return false;
    const Pos from = s_text->selEnd();
    const int n = s_text->lineCount();
    for (int step = 0; step <= n; ++step) {
        const int line = (from.line + step) % n;
        const int start = step == 0 ? from.col : 0;
        const int at = findIn(s_text->line(line), nd, start);
        if (at >= 0 && !(step == n && at >= from.col)) {
            s_text->moveTo(Pos{line, at}, false);
            s_text->moveTo(Pos{line, at + (int)nd.size()}, true);
            moved();
            return true;
        }
    }
    return false;
}

int s_skipped = 0;  // replaceAll: table rows left alone (lines)

int replaceAll(const char *needle, const char *with)
{
    if (s_ro) {
        hb::shell::toast("Read only");
        return 0;
    }
    const std::string_view nd(needle), w(with);
    if (nd.empty()) return 0;
    int count = 0;
    s_skipped = 0;
    s_text->beginGroup();
    for (int i = 0; i < s_text->lineCount(); ++i) {
        const Str &line = s_text->line(i);
        int at = findIn(line, nd, 0);
        if (at < 0) continue;
        const int before = count;
        Str out;
        int prev = 0;
        while (at >= 0) {
            out.append(line, (size_t)prev, (size_t)(at - prev));
            out.append(w.data(), w.size());
            prev = at + (int)nd.size();
            ++count;
            at = findIn(line, nd, prev);
        }
        out.append(line, (size_t)prev);
        if (inTableLine(i)) {  // a replacement may not add or remove a cell
            const std::string_view o(out.data(), out.size());
            if (!tb::isRow(o) || tb::cellCount(o) != tb::cellCount(lineView(i))) {
                ++s_skipped;
                count = before;
                continue;
            }
        }
        s_text->setLine(i, std::string_view(out.data(), out.size()));
    }
    s_text->endGroup();
    s_text->moveTo(s_text->cursor(), false);
    if (count > 0) edited();
    return count;
}

void gotoLine(int line)
{
    line = std::clamp(line, 0, s_text->lineCount() - 1);
    s_text->moveTo(Pos{line, 0}, false);
    // Put it near the top rather than at the bottom edge.
    s_top = std::max(0, line - 2);
    s_topRow = 0;
    moved();
}

void style(Block b)
{
    if (refuseReadOnly()) return;
    if (s_mode != Mode::Document) {
        hb::shell::toast("Styles are for documents (Ctrl+M)");
        return;
    }
    const int a = s_text->selStart().line, z = s_text->selEnd().line;
    for (int i = a; i <= z; ++i)
        if (inTableLine(i)) {
            hb::shell::toast("Styles do not apply inside a table");
            return;
        }
    bool all = true;
    for (int i = a; i <= z; ++i) {
        MdState st;
        if (classify(s_text->line(i), st).block != b) all = false;
    }
    const Block to = all ? Block::Body : b;
    const Pos c = s_text->cursor();
    MdState st0;
    const int oldPrefix = classify(s_text->line(c.line), st0).prefix;
    s_text->beginGroup();
    for (int i = a; i <= z; ++i) {
        const Str next = restyle(s_text->line(i), to);
        if (next != s_text->line(i)) s_text->setLine(i, std::string_view(next.data(), next.size()));
    }
    s_text->endGroup();
    MdState st1;
    const int newPrefix = classify(s_text->line(c.line), st1).prefix;
    s_text->moveTo(Pos{c.line, std::max(newPrefix, c.col - oldPrefix + newPrefix)}, false);
    edited();
}

void toggleInline(const char *marker)
{
    if (refuseReadOnly()) return;
    const std::string_view mk(marker);
    const Pos a = s_text->selStart(), b = s_text->selEnd();
    if (a.line != b.line) {
        hb::shell::toast("Select within one line");
        return;
    }
    if (inTableLine(a.line) && !tableAllows(a, b, "x", true)) {
        hb::shell::toast("Select within one cell");
        return;
    }
    const Str &line = s_text->line(a.line);
    const int n = (int)mk.size();
    const bool wrapped = a.col >= n && b.col + n <= (int)line.size() &&
                         std::string_view(line).substr((size_t)(a.col - n), (size_t)n) == mk &&
                         std::string_view(line).substr((size_t)b.col, (size_t)n) == mk;
    s_text->beginGroup();
    if (wrapped) {
        s_text->replace(Pos{a.line, b.col}, Pos{a.line, b.col + n}, "");
        s_text->replace(Pos{a.line, a.col - n}, Pos{a.line, a.col}, "");
        s_text->endGroup();
        s_text->moveTo(Pos{a.line, a.col - n}, false);
        s_text->moveTo(Pos{a.line, b.col - n}, true);
    } else {
        s_text->replace(Pos{a.line, b.col}, Pos{a.line, b.col}, mk);
        s_text->replace(Pos{a.line, a.col}, Pos{a.line, a.col}, mk);
        s_text->endGroup();
        if (a == b) {
            s_text->moveTo(Pos{a.line, a.col + n}, false);
        } else {
            s_text->moveTo(Pos{a.line, a.col + n}, false);
            s_text->moveTo(Pos{a.line, b.col + n}, true);
        }
    }
    edited();
}

void setOnTick(TickFn fn) { s_onTick = fn; }

void toggleCheck()
{
    if (refuseReadOnly()) return;
    const int line = s_text->cursor().line;
    if (inTableLine(line)) {
        hb::shell::toast("Styles do not apply inside a table");
        return;
    }
    bool checked = false;
    if (!s_text->hasSelection() && taskLine(s_text->line(line), &checked, nullptr)) {
        const Str now = withChecked(s_text->line(line), !checked);
        s_text->setLine(line, std::string_view(now.data(), now.size()));
        edited();
        if (s_onTick) s_onTick(line, !checked);
        return;
    }
    style(Block::Check);
}

Block currentBlock()
{
    const int line = s_text->cursor().line;
    MdState md = unpackMd(stateBefore(line));
    return classify(s_text->line(line), md).block;
}

uint8_t inlineAtCursor()
{
    const Pos c = s_text->cursor();
    const Str &line = s_text->line(c.line);
    MdState md = unpackMd(stateBefore(c.line));
    const LineInfo info = classify(line, md);
    if (info.block == Block::Code || info.block == Block::Fence) return 0;  // the block, not inline code
    spans(line, info, *s_spans);
    // The character before the cursor carries the style being typed in.
    const int at = c.col > 0 ? c.col - 1 : 0;
    for (const Span &r : *s_spans)
        if (at >= r.start && at < r.end) return r.style & (kBold | kItalic | kStrike | kCode);
    return 0;
}

void codeBlock()
{
    if (refuseReadOnly()) return;
    if (s_mode != Mode::Document) return;
    const int a = s_text->selStart().line, z = s_text->selEnd().line;
    MdState md = unpackMd(stateBefore(a));
    const Block b = classify(s_text->line(a), md).block;
    if (b == Block::Code || b == Block::Fence) {
        // Remove the fences around the block: the nearest Fence line above
        // (or this one) and the next one below.
        // On a closing fence the search for the opening one starts above it.
        int open = (b == Block::Fence && stateBefore(a) != 0) ? a - 1 : a;
        while (open >= 0) {
            MdState m = unpackMd(stateBefore(open));
            if (classify(s_text->line(open), m).block == Block::Fence) break;
            --open;
        }
        if (open < 0) return;
        int close = open + 1;
        while (close < s_text->lineCount()) {
            MdState m = unpackMd(stateBefore(close));
            if (classify(s_text->line(close), m).block == Block::Fence) break;
            ++close;
        }
        const Pos c = s_text->cursor();
        s_text->beginGroup();
        if (close < s_text->lineCount()) {
            const int prevLen = (int)s_text->line(close - 1).size();
            s_text->replace(Pos{close - 1, prevLen}, Pos{close, (int)s_text->line(close).size()}, "");
        }
        if (open + 1 < s_text->lineCount()) s_text->replace(Pos{open, 0}, Pos{open + 1, 0}, "");
        else s_text->setLine(open, "");
        s_text->endGroup();
        s_text->moveTo(Pos{std::max(0, c.line - (c.line > open ? 1 : 0)), c.col}, false);
    } else {
        s_text->beginGroup();
        s_text->replace(Pos{z, (int)s_text->line(z).size()}, Pos{z, (int)s_text->line(z).size()}, "\n```");
        s_text->replace(Pos{a, 0}, Pos{a, 0}, "```\n");
        s_text->endGroup();
        s_text->moveTo(Pos{a + 1, 0}, false);
    }
    edited();
}

// ---- Table menu (docs/apps/word.md "Tables") -----------------------------------------

bool inTable() { return inTableLine(s_text->cursor().line); }

static bool tableCmdReady(bool needTable)
{
    if (refuseReadOnly()) return false;
    if (s_mode != Mode::Document) {
        hb::shell::toast("Tables are for documents (Ctrl+M)");
        return false;
    }
    if (needTable && !inTable()) {
        hb::shell::toast("Put the cursor in a table first");
        return false;
    }
    return true;
}

void tableInsert()
{
    if (!tableCmdReady(false)) return;
    if (inTable()) {
        hb::shell::toast("Already in a table");
        return;
    }
    const int line = s_text->cursor().line;
    const Str t = tb::newTable(2);
    s_text->beginGroup();
    int head = line;
    if (s_text->line(line).empty()) {
        s_text->replace(Pos{line, 0}, Pos{line, 0}, std::string_view(t.data(), t.size()));
    } else {
        const int len = (int)s_text->line(line).size();
        Str ins("\n\n");
        ins += t;
        s_text->replace(Pos{line, len}, Pos{line, len}, std::string_view(ins.data(), ins.size()));
        head = line + 2;
    }
    s_text->endGroup();
    // The first heading selected, so typing names it.
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(head), cs);
    uint32_t a = 0, b = 0;
    if (!cs.empty()) tb::trimmed(lineView(head), cs[0], &a, &b);
    s_text->moveTo(Pos{head, (int)a}, false);
    s_text->moveTo(Pos{head, (int)b}, true);
    edited();
}

void tableAddRow()
{
    if (!tableCmdReady(true)) return;
    addRowBelow(s_text->cursor().line);
    edited();
}

static int cursorCell()
{
    const Pos c = s_text->cursor();
    Vec<tb::Cell> &cs = *s_cells;
    tb::cells(lineView(c.line), cs);
    const int k = tb::cellAt(cs, (uint32_t)c.col);
    return k >= 0 ? k : (int)cs.size() - 1;
}

void tableAddColumn()
{
    if (!tableCmdReady(true)) return;
    const Pos c = s_text->cursor();
    const int k = cursorCell();
    int first, last;
    tableRun(c.line, &first, &last);
    s_text->beginGroup();
    for (int i = first; i <= last; ++i) {
        const Str now = tb::withColumnAdded(lineView(i), k);
        if (now != s_text->line(i)) s_text->setLine(i, std::string_view(now.data(), now.size()));
    }
    s_text->endGroup();
    toCell(tb::isSeparator(lineView(c.line)) ? std::max(first, c.line - 1) : c.line, k + 1);
    edited();
}

void tableDeleteRow()
{
    if (!tableCmdReady(true)) return;
    const int line = s_text->cursor().line;
    const bool sep = tb::isSeparator(lineView(line));
    const bool header = line + 1 < s_text->lineCount() && tb::isSeparator(lineView(line + 1));
    if (sep || header) {
        hb::shell::toast("The header stays - select the table's lines to delete it");
        return;
    }
    const int k = cursorCell();
    if (line + 1 < s_text->lineCount()) {
        s_text->replace(Pos{line, 0}, Pos{line + 1, 0}, "");
    } else if (line > 0) {
        s_text->replace(Pos{line - 1, (int)s_text->line(line - 1).size()}, Pos{line, (int)s_text->line(line).size()}, "");
    } else {
        s_text->setLine(line, "");
    }
    const int at = std::min(line, s_text->lineCount() - 1);
    if (inTableLine(at) && !tb::isSeparator(lineView(at))) toCell(at, k);
    else if (at > 0 && inTableLine(at - 1) && !tb::isSeparator(lineView(at - 1))) toCell(at - 1, k);
    else s_text->moveTo(Pos{at, 0}, false);
    edited();
}

void tableDeleteColumn()
{
    if (!tableCmdReady(true)) return;
    const Pos c = s_text->cursor();
    if (tb::cellCount(lineView(c.line)) <= 1) {
        hb::shell::toast("A table keeps one column");
        return;
    }
    const int k = cursorCell();
    int first, last;
    tableRun(c.line, &first, &last);
    s_text->beginGroup();
    for (int i = first; i <= last; ++i) {
        const Str now = tb::withColumnRemoved(lineView(i), k);
        if (now != s_text->line(i)) s_text->setLine(i, std::string_view(now.data(), now.size()));
    }
    s_text->endGroup();
    if (!tb::isSeparator(lineView(c.line))) toCell(c.line, k);
    edited();
}

int replaceSkipped() { return s_skipped; }

}  // namespace hb::app::word::editor
