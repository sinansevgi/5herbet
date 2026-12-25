#include "hb_epub.h"

#include <cstring>

#include "hb_feed.h"
#include "hb_xml.h"

namespace hb::book {

using namespace hb::xml;

namespace {

std::string_view view(const Attr *a) { return a ? std::string_view(a->val, a->vlen) : std::string_view(); }

// Text with entities decoded and blanks collapsed, appended to `out`.
void addText(Str &out, const char *s, size_t n, bool entities)
{
    for (size_t i = 0; i < n && out.size() < 1024;) {
        if (isSpace(s[i])) {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            ++i;
            continue;
        }
        if (entities && s[i] == '&') {
            char u[4];
            size_t ub = 0;
            const size_t used = hb::feed::decodeEntity(s + i, n - i, u, &ub);
            if (used) {
                out.append(u, ub);
                i += used;
                continue;
            }
        }
        out.push_back(s[i++]);
    }
}

void trim(Str &s)
{
    while (!s.empty() && s.back() == ' ') s.pop_back();
}

Str decoded(std::string_view v)
{
    Str s;
    addText(s, v.data(), v.size(), true);
    trim(s);
    return s;
}

bool hasWord(std::string_view list, std::string_view word)
{
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && isSpace(list[i])) ++i;
        size_t j = i;
        while (j < list.size() && !isSpace(list[j])) ++j;
        if (j > i && list.substr(i, j - i) == word) return true;
        i = j;
    }
    return false;
}

Scanner scan(const Bytes &b)
{
    Scanner sc;
    sc.p = (const char *)b.data();
    sc.end = sc.p + b.size();
    sc.lenient = true;
    if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) sc.p += 3;
    return sc;
}

int hexVal(char c)
{
    if (isDigit(c)) return c - '0';
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

struct Manifest {
    std::string_view id, href, type, properties;
};

// Encrypted parts that are not just scrambled fonts: copy protection.
bool copyProtected(const Zip &zip)
{
    Bytes b;
    const int i = zip.find("META-INF/encryption.xml");
    if (i < 0 || zip.read(i, 1024 * 1024, b) != Error::None) return false;
    Scanner sc = scan(b);
    Token t;
    while (sc.next(t) != Tok::Eof) {
        if (t.kind != Tok::Start || !eqLit(t.s, t.n, "EncryptionMethod")) continue;
        const std::string_view a = view(attr(t, "Algorithm"));
        if (a != "http://www.idpf.org/2008/embedding" && a != "http://ns.adobe.com/pdf/enc#RC") return true;
    }
    return false;
}

void addToc(Epub &e, const Str &file, Str &title, std::string_view href, int depth)
{
    trim(title);
    if (title.empty() || e.toc.size() >= Epub::kMaxToc) return;
    TocItem it;
    const Str path = resolve({file.data(), file.size()}, href, &it.anchor);
    if (path.empty()) return;
    it.chapter = e.chapterOf(e.zip.find({path.data(), path.size()}));
    if (it.chapter < 0) return;
    it.title = title;
    it.depth = (uint8_t)(depth < 0 ? 0 : depth > 6 ? 6 : depth);
    e.toc.push_back(std::move(it));
}

// EPUB 3: <nav epub:type="toc"> with nested <ol><li><a href>.
void readNav(Epub &e, const Bytes &b, const Str &file)
{
    Scanner sc = scan(b);
    Token t;
    bool in = false, inLink = false;
    int depth = 0;
    Str title, href;
    while (sc.next(t) != Tok::Eof) {
        if (t.kind == Tok::Start) {
            if (eqLitCase(t.s, t.n, "nav")) {
                const Attr *ty = attr(t, "type");
                in = !t.selfClose && ty && hasWord(view(ty), "toc");
                depth = 0;
            } else if (in && eqLitCase(t.s, t.n, "ol") && !t.selfClose) {
                ++depth;
            } else if (in && eqLitCase(t.s, t.n, "a") && !t.selfClose) {
                inLink = true;
                title.clear();
                href = decoded(view(attr(t, "href")));
            }
        } else if (t.kind == Tok::End) {
            if (in && eqLitCase(t.s, t.n, "nav")) return;
            if (in && eqLitCase(t.s, t.n, "ol")) --depth;
            if (inLink && eqLitCase(t.s, t.n, "a")) {
                inLink = false;
                addToc(e, file, title, {href.data(), href.size()}, depth - 1);
            }
        } else if (inLink && (t.kind == Tok::Text || t.kind == Tok::CData)) {
            addText(title, t.s, t.n, t.kind == Tok::Text);
        }
    }
}

// EPUB 2: nested <navPoint> with <navLabel><text> and <content src>.
void readNcx(Epub &e, const Bytes &b, const Str &file)
{
    Scanner sc = scan(b);
    Token t;
    bool inMap = false, inText = false;
    int depth = 0;
    Str title;
    while (sc.next(t) != Tok::Eof) {
        if (t.kind == Tok::Start) {
            if (eqLit(t.s, t.n, "navMap")) {
                inMap = true;
            } else if (inMap && eqLit(t.s, t.n, "navPoint")) {
                ++depth;
                title.clear();
            } else if (inMap && eqLit(t.s, t.n, "text")) {
                inText = !t.selfClose;
            } else if (inMap && eqLit(t.s, t.n, "content")) {
                const Str src = decoded(view(attr(t, "src")));
                addToc(e, file, title, {src.data(), src.size()}, depth - 1);
                title.clear();
            }
        } else if (t.kind == Tok::End) {
            if (eqLit(t.s, t.n, "navMap")) return;
            if (inMap && eqLit(t.s, t.n, "navPoint")) --depth;
            if (eqLit(t.s, t.n, "text")) inText = false;
        } else if (inText && (t.kind == Tok::Text || t.kind == Tok::CData)) {
            addText(title, t.s, t.n, t.kind == Tok::Text);
        }
    }
}

}  // namespace

Str resolve(std::string_view from, std::string_view href, Str *fragment)
{
    if (fragment) fragment->clear();
    const size_t hash = href.find('#');
    auto unescape = [](std::string_view v) {
        Str s;
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] == '%' && i + 2 < v.size() && hexVal(v[i + 1]) >= 0 && hexVal(v[i + 2]) >= 0) {
                const char c = (char)(hexVal(v[i + 1]) << 4 | hexVal(v[i + 2]));
                if (c) s.push_back(c);
                i += 2;
            } else {
                s.push_back(v[i]);
            }
        }
        return s;
    };
    if (hash != std::string_view::npos) {
        if (fragment) *fragment = unescape(href.substr(hash + 1));
        href = href.substr(0, hash);
    }
    if (href.empty()) return Str(from.data(), from.size());  // "#id": this file
    const size_t colon = href.find(':'), firstSlash = href.find('/');
    if (colon != std::string_view::npos && (firstSlash == std::string_view::npos || colon < firstSlash)) return Str();
    const Str h = unescape(href);
    Str path;
    size_t i = 0;
    if (h[0] == '/') {
        i = 1;
    } else {
        const size_t slash = from.rfind('/');
        if (slash != std::string_view::npos) path.assign(from.data(), slash);
    }
    while (i <= h.size()) {
        size_t j = h.find('/', i);
        if (j == Str::npos) j = h.size();
        const std::string_view part(h.data() + i, j - i);
        if (part == "..") {
            if (path.empty()) return Str();  // out of the archive
            const size_t slash = path.rfind('/');
            path.resize(slash == Str::npos ? 0 : slash);
        } else if (!part.empty() && part != ".") {
            if (!path.empty()) path.push_back('/');
            path.append(part.data(), part.size());
        }
        i = j + 1;
    }
    return path;
}

int Epub::chapterOf(int entry) const
{
    if (entry < 0) return -1;
    for (size_t i = 0; i < spine.size(); ++i)
        if (spine[i].entry == entry) return (int)i;
    return -1;
}

int Epub::permille(int c, uint32_t part, uint32_t whole) const
{
    uint64_t total = 0, before = 0;
    for (size_t i = 0; i < spine.size(); ++i) {
        const uint64_t w = (uint64_t)spine[i].size + 1;
        if ((int)i < c) before += w * 1000;
        if ((int)i == c && whole > 0) before += w * 1000 * (part < whole ? part : whole) / whole;
        total += w;
    }
    return total ? (int)(before / total) : 0;
}

int Epub::atPermille(int pm, int *within) const
{
    *within = 0;
    if (spine.empty()) return 0;
    if (pm < 0) pm = 0;
    if (pm > 1000) pm = 1000;
    uint64_t total = 0;
    for (const Spine &s : spine) total += (uint64_t)s.size + 1;
    uint64_t want = total * (uint64_t)pm;  // in thousandths
    for (size_t i = 0; i < spine.size(); ++i) {
        const uint64_t w = ((uint64_t)spine[i].size + 1) * 1000;
        if (want < w || i + 1 == spine.size()) {
            *within = (int)((want > w ? w : want) * 1000 / w);
            return (int)i;
        }
        want -= w;
    }
    return 0;
}

Error Epub::open(const Source &src, uint64_t fileSize)
{
    title.clear();
    author.clear();
    language.clear();
    id.clear();
    spine.clear();
    toc.clear();
    Error err = zip.open(src, fileSize);
    if (err != Error::None) return err;

    Bytes b;
    err = zip.read(zip.find("META-INF/container.xml"), 256 * 1024, b);
    if (err != Error::None) return err == Error::NoEntry ? Error::NotEpub : err;
    Str opfPath;
    Token t;
    for (Scanner sc = scan(b); opfPath.empty() && sc.next(t) != Tok::Eof;) {
        if (t.kind != Tok::Start || !eqLit(t.s, t.n, "rootfile")) continue;
        const Str full = decoded(view(attr(t, "full-path")));
        opfPath = resolve("", {full.data(), full.size()}, nullptr);
    }
    if (opfPath.empty()) return Error::NotEpub;
    if (copyProtected(zip)) return Error::Protected;

    err = zip.read(zip.find({opfPath.data(), opfPath.size()}), kMaxPart, b);
    if (err != Error::None) return err;
    hb::json::Vec<Manifest> items;
    hb::json::Vec<std::string_view> order;
    std::string_view idRef, tocRef;
    Str *into = nullptr;
    Str otherId;
    int authors = 0;
    for (Scanner sc = scan(b); sc.next(t) != Tok::Eof;) {
        if (t.kind == Tok::Start) {
            into = nullptr;
            if (eqLit(t.s, t.n, "package")) {
                idRef = view(attr(t, "unique-identifier"));
            } else if (eqLit(t.s, t.n, "title") && title.empty()) {
                into = &title;
            } else if (eqLit(t.s, t.n, "creator") && authors < 3) {
                if (authors++ > 0) author.append(", ");
                into = &author;
            } else if (eqLit(t.s, t.n, "language") && language.empty()) {
                into = &language;
            } else if (eqLit(t.s, t.n, "identifier")) {
                const Attr *a = attr(t, "id");
                if (a && !idRef.empty() && view(a) == idRef) into = &id;
                else if (otherId.empty()) into = &otherId;
            } else if (eqLit(t.s, t.n, "item")) {
                if (items.size() < Zip::kMaxEntries)
                    items.push_back({view(attr(t, "id")), view(attr(t, "href")), view(attr(t, "media-type")),
                                     view(attr(t, "properties"))});
            } else if (eqLit(t.s, t.n, "spine")) {
                tocRef = view(attr(t, "toc"));
            } else if (eqLit(t.s, t.n, "itemref")) {
                if (order.size() < kMaxChapters) order.push_back(view(attr(t, "idref")));
            }
            if (t.selfClose) into = nullptr;
        } else if (t.kind == Tok::End) {
            into = nullptr;
        } else if (into && (t.kind == Tok::Text || t.kind == Tok::CData)) {
            addText(*into, t.s, t.n, t.kind == Tok::Text);
        }
    }
    for (Str *s : {&title, &author, &language, &id, &otherId}) trim(*s);
    if (id.empty()) id = otherId;

    auto entryOf = [&](const Manifest &m) {
        const Str href = decoded(m.href);
        const Str path = resolve({opfPath.data(), opfPath.size()}, {href.data(), href.size()}, nullptr);
        return path.empty() ? -1 : zip.find({path.data(), path.size()});
    };
    size_t hint = 0;  // the reading order mostly follows the manifest's
    for (const std::string_view ref : order) {
        for (size_t k = 0; k < items.size(); ++k) {
            const size_t at = (hint + k) % items.size();
            if (items[at].id != ref) continue;
            hint = at + 1;
            const int en = entryOf(items[at]);
            if (en >= 0) spine.push_back({en, zip.entry((size_t)en).size});
            break;
        }
    }
    if (spine.empty()) return Error::NotEpub;

    // The contents: EPUB 3's nav, else the NCX.
    const Manifest *nav = nullptr, *ncx = nullptr;
    for (const Manifest &m : items) {
        if (!nav && hasWord(m.properties, "nav")) nav = &m;
        if (m.id == tocRef || (!ncx && m.type == "application/x-dtbncx+xml")) ncx = &m;
    }
    for (const Manifest *m : {nav, ncx}) {
        if (!m || !toc.empty()) continue;
        const int en = entryOf(*m);
        Bytes part;
        if (en < 0 || zip.read(en, kMaxPart, part) != Error::None) continue;
        const std::string_view n = zip.name((size_t)en);
        const Str file(n.data(), n.size());
        if (m == nav) readNav(*this, part, file);
        else readNcx(*this, part, file);
    }
    return Error::None;
}

}  // namespace hb::book
