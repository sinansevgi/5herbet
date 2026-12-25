// hb_book: zip, EPUB structure, chapter text, pages, places (docs/apps/books.md
// §7, §10). Every book here is made by the test.

#include <zlib.h>

#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "harness.h"
#include "hb_book_pages.h"
#include "hb_book_places.h"
#include "hb_epub.h"

using namespace hb::book;

namespace {

using V = std::vector<uint8_t>;

void p16(V &v, uint32_t x) { v.push_back(x & 255), v.push_back(x >> 8 & 255); }
void p32(V &v, uint32_t x) { p16(v, x & 0xFFFF), p16(v, x >> 16); }
void ps(V &v, const std::string &s) { v.insert(v.end(), s.begin(), s.end()); }

struct File {
    std::string name, data;
    bool deflate = true;
};

V packed(const std::string &d)
{
    V out(d.size() + d.size() / 100 + 64);
    z_stream z{};
    deflateInit2(&z, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    z.next_in = (Bytef *)d.data();
    z.avail_in = (uInt)d.size();
    z.next_out = out.data();
    z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

V makeZip(const std::vector<File> &files, const std::string &comment = "")
{
    V z, dir;
    for (const File &f : files) {
        const V body = f.deflate ? packed(f.data) : V(f.data.begin(), f.data.end());
        const uint32_t crc = crc32((const uint8_t *)f.data.data(), f.data.size());
        const uint32_t at = (uint32_t)z.size();
        auto common = [&](V &v) {
            p16(v, 20), p16(v, 0), p16(v, f.deflate ? 8 : 0), p32(v, 0), p32(v, crc);
            p32(v, (uint32_t)body.size()), p32(v, (uint32_t)f.data.size()), p16(v, (uint32_t)f.name.size());
        };
        p32(z, 0x04034B50), common(z), p16(z, 0), ps(z, f.name);
        z.insert(z.end(), body.begin(), body.end());
        p32(dir, 0x02014B50), p16(dir, 20), common(dir);
        p16(dir, 0), p16(dir, 0), p16(dir, 0), p16(dir, 0), p32(dir, 0), p32(dir, at), ps(dir, f.name);
    }
    const uint32_t at = (uint32_t)z.size();
    z.insert(z.end(), dir.begin(), dir.end());
    p32(z, 0x06054B50), p16(z, 0), p16(z, 0), p16(z, (uint32_t)files.size()), p16(z, (uint32_t)files.size());
    p32(z, (uint32_t)dir.size()), p32(z, at), p16(z, (uint32_t)comment.size()), ps(z, comment);
    return z;
}

Source source(const V &v)
{
    Source s;
    s.ctx = (void *)&v;
    s.read = [](void *c, uint64_t off, void *buf, size_t n) {
        const V &d = *(const V *)c;
        if (off + n > d.size()) return false;
        memcpy(buf, d.data() + off, n);
        return true;
    };
    s.inflate = [](void *, const uint8_t *in, size_t inLen, uint8_t *out, size_t outLen, size_t *written) {
        z_stream z{};
        inflateInit2(&z, -15);
        z.next_in = (Bytef *)in;
        z.avail_in = (uInt)inLen;
        z.next_out = out;
        z.avail_out = (uInt)outLen;
        const int r = inflate(&z, Z_SYNC_FLUSH);
        *written = z.total_out;
        inflateEnd(&z);
        return r == Z_STREAM_END || ((r == Z_OK || r == Z_BUF_ERROR) && z.avail_out == 0);
    };
    return s;
}

std::string S(const Str &s) { return std::string(s.data(), s.size()); }

const char *kContainer =
    "<?xml version=\"1.0\"?><container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
    "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>";

std::vector<File> book3()
{
    return {
        {"mimetype", "application/epub+zip", false},
        {"META-INF/container.xml", kContainer},
        {"OEBPS/content.opf",
         "<package version=\"3.0\" unique-identifier=\"bid\"><metadata>"
         "<dc:identifier id=\"other\">x</dc:identifier><dc:identifier id=\"bid\">urn:uuid:1</dc:identifier>"
         "<dc:title>  Çay &amp;\n Simit </dc:title><dc:creator>A. Yazar</dc:creator><dc:creator>B. Er</dc:creator>"
         "<dc:language>tr</dc:language></metadata><manifest>"
         "<item id=\"n\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
         "<item id=\"c2\" href=\"text/two%20x.xhtml\" media-type=\"application/xhtml+xml\"/>"
         "<item id=\"c1\" href=\"text/one.xhtml\" media-type=\"application/xhtml+xml\"/>"
         "</manifest><spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/><itemref idref=\"gone\"/></spine></package>"},
        {"OEBPS/nav.xhtml",
         "<html><body><nav epub:type=\"landmarks\"><ol><li><a href=\"text/one.xhtml\">No</a></li></ol></nav>"
         "<nav epub:type=\"toc\"><h1>Contents</h1><ol><li><a href=\"text/one.xhtml\">First <b>one</b></a><ol>"
         "<li><a href=\"text/one.xhtml#mid\">Middle</a></li></ol></li>"
         "<li><a href=\"text/two%20x.xhtml\">Second</a></li><li><a href=\"../../out.xhtml\">Bad</a></li></ol></nav>"
         "</body></html>"},
        {"OEBPS/text/one.xhtml", "<html><body><p>One.</p><p id=\"mid\">Mid.</p></body></html>"},
        {"OEBPS/text/two x.xhtml", "<html><body><p>Two.</p></body></html>", false},
    };
}

Chapter chapter(const std::string &x)
{
    Chapter c;
    CHECK(c.parse((const uint8_t *)x.data(), x.size()) == Error::None);
    return c;
}
std::string para(const Chapter &c, size_t i)
{
    if (i >= c.paras.size()) return "(none)";
    return S(c.text).substr(c.paras[i].start, c.paras[i].end - c.paras[i].start);
}

Metrics metrics(int width, int height, int size)
{
    Metrics m;
    static int s_size;
    s_size = size;
    m.advance = [](void *, Face f, uint32_t cp) {
        return s_size * (cp == ' ' || cp == 'i' ? 3 : 6) / 10 + ((int)f >= (int)Face::H1 && f != Face::Mono ? 3 : 0);
    };
    for (int i = 0; i < (int)Face::Count; ++i) m.lineHeight[i] = size + 4;
    m.lineHeight[(int)Face::H1] = size * 2;
    m.width = width;
    m.height = height;
    m.indent = 20;
    m.gap = size / 2;
    return m;
}

// R5 and R6 over one chapter.
void checkPages(const Chapter &c, const Metrics &m)
{
    PageStarts p;
    CHECK(paginate(c, m, p));
    CHECK(!p.empty() && p[0] == 0);
    hb::json::Vec<Line> lines;
    std::vector<int> seen(c.text.size(), 0);
    for (size_t i = 0; i < p.size(); ++i) {
        const uint32_t next = layoutPage(c, m, p[i], lines);
        CHECK_EQ(next, i + 1 < p.size() ? p[i + 1] : (uint32_t)c.text.size());
        int bottom = 0;
        for (size_t k = 0; k < lines.size(); ++k) {
            const Line &l = lines[k];
            CHECK(l.start <= l.end && l.end <= c.text.size());
            CHECK(l.y >= bottom);
            bottom = l.y + l.h;
            CHECK(bottom <= m.height || k == 0);
            for (uint32_t b = l.start; b < l.end; ++b) ++seen[b];
        }
        for (size_t k = 0; k < lines.size(); ++k) CHECK_EQ(pageOf(p, lines[k].start), i);
    }
    int lost = 0, twice = 0;
    for (size_t b = 0; b < seen.size(); ++b) {
        if (seen[b] > 1) ++twice;
        if (seen[b] == 0 && c.text[b] != ' ' && c.text[b] != '\n') ++lost;
    }
    CHECK_EQ(lost, 0);
    CHECK_EQ(twice, 0);
}

}  // namespace

TEST(book_zip_reads_and_finds)
{
    std::string big;
    for (int i = 0; i < 20000; ++i) big += "line " + std::to_string(i) + "\n";
    const V z = makeZip({{"a/B.txt", "hello", false}, {"big", big}, {"empty", ""}}, "a comment");
    Zip zip;
    CHECK(zip.open(source(z), z.size()) == Error::None);
    CHECK_EQ(zip.count(), 3u);
    CHECK_EQ(zip.find("a/B.txt"), 0);
    CHECK_EQ(zip.find("A/b.TXT"), 0);
    CHECK_EQ(zip.find("nope"), -1);
    Bytes b;
    CHECK(zip.read(1, 1 << 20, b) == Error::None);
    CHECK(std::string(b.begin(), b.end()) == big);
    CHECK(zip.read(2, 10, b) == Error::None && b.empty());
    CHECK(zip.read(1, 100, b) == Error::TooBig);
    CHECK(zip.read(-1, 100, b) == Error::NoEntry);
    CHECK(zip.readStart(1, 100, b) == Error::None);
    CHECK(std::string(b.begin(), b.end()) == big.substr(0, 100));
    const V longComment = makeZip({{"x", "y"}}, std::string(60000, 'c'));
    CHECK(zip.open(source(longComment), longComment.size()) == Error::None);
}

TEST(book_zip_trusts_nothing)
{
    const V good = makeZip({{"one", std::string(3000, 'q') + "end"}, {"two", "stored", false}});
    Zip zip;
    Bytes b;
    // Cut anywhere: an error, never a crash.
    for (size_t n = 0; n < good.size(); ++n) {
        const V cut(good.begin(), good.begin() + (long)n);
        if (zip.open(source(cut), n) == Error::None)
            for (int i = 0; i < (int)zip.count(); ++i) zip.read(i, 1 << 16, b);
    }
    // Any one byte changed: the content is right or refused.
    for (size_t at = 0; at < good.size(); ++at)
        for (int x : {0x01, 0x80, 0xFF}) {
            V bad = good;
            bad[at] ^= (uint8_t)x;
            if (zip.open(source(bad), bad.size()) != Error::None) continue;
            for (int i = 0; i < (int)zip.count(); ++i)
                if (zip.read(i, 1 << 16, b) == Error::None && zip.name((size_t)i) == "one") CHECK_EQ(b.size(), 3003u);
        }
    V enc = good;  // the encrypted flag, in the directory
    for (size_t i = 0; i + 4 < enc.size(); ++i)
        if (enc[i] == 'P' && enc[i + 1] == 'K' && enc[i + 2] == 1 && enc[i + 3] == 2) enc[i + 8] |= 1;
    CHECK(zip.open(source(enc), enc.size()) == Error::None);
    CHECK(zip.read(0, 1 << 16, b) == Error::Unsupported);
    CHECK(zip.open(source(V{1, 2, 3}), 3) == Error::NotZip);
}

TEST(book_epub3_structure)
{
    const V z = makeZip(book3());
    Epub e;
    CHECK(e.open(source(z), z.size()) == Error::None);
    CHECK_EQ(S(e.title), std::string("Çay & Simit"));
    CHECK_EQ(S(e.author), std::string("A. Yazar, B. Er"));
    CHECK_EQ(S(e.language), std::string("tr"));
    CHECK_EQ(S(e.id), std::string("urn:uuid:1"));
    CHECK_EQ(e.spine.size(), 2u);
    CHECK(e.zip.name((size_t)e.spine[1].entry) == "OEBPS/text/two x.xhtml");
    CHECK_EQ(e.toc.size(), 3u);
    CHECK_EQ(S(e.toc[0].title), std::string("First one"));
    CHECK_EQ(S(e.toc[1].anchor), std::string("mid"));
    CHECK_EQ((int)e.toc[1].depth, 1);
    CHECK_EQ((int)e.toc[2].depth, 0);
    CHECK_EQ(e.toc[2].chapter, 1);
}

TEST(book_epub2_ncx)
{
    std::vector<File> f = book3();
    f[2].data =
        "<package><metadata><dc:title>T</dc:title></metadata><manifest>"
        "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>"
        "<item id=\"c1\" href=\"text/one.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
        "<spine toc=\"ncx\"><itemref idref=\"c1\"/></spine></package>";
    f[3] = {"OEBPS/toc.ncx",
            "<ncx><docTitle><text>Not this</text></docTitle><navMap><navPoint><navLabel><text>A</text></navLabel>"
            "<content src=\"text/one.xhtml\"/><navPoint><navLabel><text>B</text></navLabel>"
            "<content src=\"text/one.xhtml#mid\"/></navPoint></navPoint></navMap></ncx>"};
    const V z = makeZip(f);
    Epub e;
    CHECK(e.open(source(z), z.size()) == Error::None);
    CHECK_EQ(e.toc.size(), 2u);
    CHECK_EQ(S(e.toc[0].title), std::string("A"));
    CHECK_EQ((int)e.toc[1].depth, 1);
}

TEST(book_copy_protection)
{
    std::vector<File> f = book3();
    auto with = [&](const char *alg) {
        std::vector<File> g = f;
        g.push_back({"META-INF/encryption.xml",
                     std::string("<encryption><enc:EncryptedData><enc:EncryptionMethod Algorithm=\"") + alg +
                         "\"/></enc:EncryptedData></encryption>"});
        const V z = makeZip(g);
        Epub e;
        return e.open(source(z), z.size());
    };
    CHECK(with("http://www.idpf.org/2008/embedding") == Error::None);  // scrambled fonts only
    CHECK(with("http://ns.adobe.com/pdf/enc#RC") == Error::None);
    CHECK(with("http://www.w3.org/2001/04/xmlenc#aes128-cbc") == Error::Protected);
    const V other = makeZip({{"readme.txt", "hi"}});
    Epub e;
    CHECK(e.open(source(other), other.size()) == Error::NotEpub);
}

TEST(book_paths)
{
    Str frag;
    CHECK_EQ(S(resolve("OEBPS/text/a.xhtml", "../img/b%20c.png#x", &frag)), std::string("OEBPS/img/b c.png"));
    CHECK_EQ(S(frag), std::string("x"));
    CHECK_EQ(S(resolve("OEBPS/a.xhtml", "#here", &frag)), std::string("OEBPS/a.xhtml"));
    CHECK_EQ(S(resolve("a.xhtml", "../../etc/x", nullptr)), std::string(""));
    CHECK_EQ(S(resolve("a/b", "http://x.org/y", nullptr)), std::string(""));
    CHECK_EQ(S(resolve("a/b", "/c/./d", nullptr)), std::string("c/d"));
    CHECK_EQ(S(resolve("a/b", "%00", nullptr)), std::string("a"));
}

TEST(book_position_in_the_book)
{
    const V z = makeZip(book3());
    Epub e;
    CHECK(e.open(source(z), z.size()) == Error::None);
    CHECK_EQ(e.permille(0, 0, 100), 0);
    CHECK_EQ(e.permille(1, 100, 100), 1000);
    CHECK(e.permille(0, 50, 100) < e.permille(1, 0, 100));
    int within;
    for (int pm = 0; pm <= 1000; pm += 7) {
        const int c = e.atPermille(pm, &within);
        const int back = e.permille(c, (uint32_t)within, 1000);
        CHECK(back >= pm - 3 && back <= pm + 3);
    }
}

TEST(book_text_marks)
{
    const Chapter c = chapter(
        "<?xml version=\"1.0\"?><!DOCTYPE html><html><head><title>No</title><style>p{}</style></head><body>"
        "<h1 id=\"t\">Title</h1>\n<p>Some <b>bold</b> and <i>ital<b>ic</b></i>&nbsp;text&mdash;so\xC2\xAD"
        "ft.</p><p>  </p><blockquote><p>Quoted.</p></blockquote><hr/>"
        "<ul><li>One</li><li><p>Two</p><ol><li>In</li></ol></li></ul><p>Line<br/>break</p>"
        "<img src=\"p.png\" alt=\"A &amp; B\"/><pre>x\n  y</pre><p id=\"end\">See <a href=\"n.xhtml#f1\">1</a>.</p></body>");
    CHECK_EQ(para(c, 0), std::string("Title"));
    CHECK(c.paras[0].kind == ParaKind::H1);
    CHECK_EQ(para(c, 1), std::string("Some bold and italic\xC2\xA0text\xE2\x80\x94soft."));
    uint32_t until;
    const uint32_t p1 = c.paras[1].start;
    CHECK_EQ((int)c.marksAt(p1, &until), 0);
    CHECK_EQ(until, p1 + 5);
    CHECK_EQ((int)c.marksAt(p1 + 5, &until), (int)kBoldMark);
    CHECK_EQ((int)c.marksAt(p1 + 14, &until), (int)kItalicMark);
    CHECK_EQ((int)c.marksAt(p1 + 18, &until), (int)(kItalicMark | kBoldMark));
    CHECK_EQ(para(c, 2), std::string("Quoted."));
    CHECK(c.paras[2].kind == ParaKind::Quote && c.paras[2].indent == 1);
    CHECK(c.paras[3].kind == ParaKind::Rule);
    CHECK_EQ(para(c, 4), std::string("\xE2\x80\xA2 One"));
    CHECK_EQ(para(c, 5), std::string("\xE2\x80\xA2 Two"));
    CHECK(c.paras[5].tight);
    CHECK_EQ(para(c, 6), std::string("1. In"));
    CHECK_EQ((int)c.paras[6].indent, 2);
    CHECK_EQ(para(c, 7), std::string("Line"));
    CHECK_EQ(para(c, 8), std::string("break"));
    CHECK(c.paras[8].tight && !c.paras[7].tight);
    CHECK(c.paras[9].kind == ParaKind::Picture);
    CHECK_EQ(S(c.pictures[0].alt), std::string("A & B"));
    CHECK_EQ(para(c, 10), std::string("x"));
    CHECK_EQ(para(c, 11), std::string("  y"));
    CHECK_EQ(c.anchorAt("t"), 0u);
    CHECK_EQ(c.anchorAt("end"), c.paras[12].start);
    CHECK_EQ(c.links.size(), 1u);
    CHECK_EQ(S(c.links[0].href), std::string("n.xhtml#f1"));
    CHECK_EQ(S(c.text).substr(c.links[0].start, c.links[0].end - c.links[0].start), std::string("1"));
}

TEST(book_text_tables_covers_and_encodings)
{
    const Chapter c = chapter("<body><table><tr><th>A</th><td><p>b</p><p>c</p></td></tr><tr><td>1</td><td>2</td></tr></table>"
                              "<svg><title>x</title><image xlink:href=\"cover.jpg\"/></svg></body>");
    CHECK_EQ(para(c, 0), std::string("A \xC2\xB7 b c"));
    CHECK_EQ(para(c, 1), std::string("1 \xC2\xB7 2"));
    CHECK(c.paras[1].tight);
    CHECK_EQ(c.pictures.size(), 1u);
    CHECK_EQ(S(c.pictures[0].href), std::string("cover.jpg"));
    CHECK_EQ(para(chapter("<p>\xE2\x9D\xB6 a &#x278A;\xE2\x91\xB3</p>"), 0), std::string("(1) a (1)(20)"));
    // Letters whose marks come apart: s + cedilla, i + dot, bold g + breve; one there is no letter for.
    const Chapter m = chapter("<p>s\xCC\xA7 I\xCC\x87 <b>g\xCC\x86</b> x\xCC\x86</p>");
    CHECK_EQ(para(m, 0), std::string("\xC5\x9F \xC4\xB0 \xC4\x9F x"));
    uint32_t mu;
    CHECK_EQ((int)m.marksAt((uint32_t)m.text.find("\xC4\x9F"), &mu), (int)kBoldMark);
    CHECK_EQ((int)m.marksAt((uint32_t)m.text.find("x"), &mu), 0);
    const Chapter l = chapter("<?xml version='1.0' encoding='iso-8859-1'?><p>caf\xE9 \x93x\x94</p>");
    CHECK_EQ(para(l, 0), std::string("caf\xC3\xA9 \xE2\x80\x9Cx\xE2\x80\x9D"));
    Chapter u;
    const uint8_t utf16[] = {0xFF, 0xFE, '<', 0};
    CHECK(u.parse(utf16, 4) == Error::Unsupported);
}

TEST(book_text_broken_is_still_text)
{
    CHECK_EQ(para(chapter("<p>a < b & c <b>d<p>next</i></p>"), 0), std::string("a < b & c d"));
    CHECK_EQ(para(chapter("<p class=x id=y checked>ok<p"), 0), std::string("ok"));
    CHECK_EQ(para(chapter("<head><title>never closed<body><p>text"), 0), std::string("never closed"));
    CHECK_EQ(chapter("").paras.size(), 0u);
    // Random bytes and random cuts of real markup: no crash, and the parts add up.
    std::mt19937 r(7);
    const std::string parts[] = {"<p>", "</p>", "<b>", "</b>", "<i", "&amp;", "&", "<", ">", "\"", "<li>", "<ul>", "</ul>",
                                 "<td>", "<tr>", "</tr>", "<br/>", "<img src='a'/>", "word ", "\xC5\x9F", "\xC5", "<!--",
                                 "-->", "<pre>", "\n", "</pre>", "<h2>", "</h2>", "<a href='#x'>", "</a>", "<hr>"};
    for (int k = 0; k < 3000; ++k) {
        std::string x;
        for (int i = 0; i < 40; ++i) x += parts[r() % (sizeof parts / sizeof parts[0])];
        const Chapter c = chapter(x);
        uint32_t at = 0;
        for (const Para &p : c.paras) {
            CHECK(p.start >= at && p.end > p.start && p.end < c.text.size());
            at = p.end;
        }
        uint32_t s = 0;
        for (const Span &sp : c.spans) {
            CHECK(sp.start >= s && sp.end > sp.start && sp.end <= c.text.size());
            s = sp.end;
        }
        for (const Link &l : c.links) CHECK(l.start <= l.end && l.end <= c.text.size());
        if (k % 10 == 0) checkPages(c, metrics(200, 120, 20));
    }
}

TEST(book_pages_hold_everything_once)
{
    std::mt19937 r(3);
    std::string x = "<h1>Start</h1>";
    for (int i = 0; i < 120; ++i) {
        const int kind = (int)(r() % 12);
        x += kind == 0 ? "<h2>" : kind == 1 ? "<blockquote>" : kind == 2 ? "<ul><li>" : "<p>";
        for (int w = (int)(r() % 90); w >= 0; --w) {
            if (r() % 9 == 0) x += "<i>italic</i> ";
            x += std::string(1 + r() % (r() % 40 == 0 ? 80 : 9), (char)('a' + r() % 26)) + (r() % 15 == 0 ? "-" : " ");
        }
        x += kind == 0 ? "</h2>" : kind == 1 ? "</blockquote>" : kind == 2 ? "</li></ul>" : "</p>";
    }
    x += "<img src='a'/><p>after</p>";
    Chapter c = chapter(x);
    c.pictures[0].w = 3000;
    c.pictures[0].h = 1000;
    for (int size : {18, 22, 28, 36})
        for (int width : {40, 300, 990})
            for (int height : {30, 200, 560}) checkPages(c, metrics(width, height, size));
    // R4: another size, the same first word on the screen.
    PageStarts a, b;
    const Metrics small = metrics(990, 560, 18), large = metrics(990, 560, 36);
    paginate(c, small, a);
    paginate(c, large, b);
    CHECK(b.size() > a.size());
    for (const uint32_t s : a) {
        const size_t p = pageOf(b, s);
        CHECK(b[p] <= s && (p + 1 == b.size() || s < b[p + 1]));
    }
    // Asked to stop, it stops.
    CHECK(!paginate(c, small, a, [](void *) { return true; }));
}

TEST(book_heading_is_not_left_at_the_bottom)
{
    std::string x;
    for (int i = 0; i < 6; ++i) x += "<p>x</p>";
    x += "<h2>Next</h2><p>y</p>";
    const Chapter c = chapter(x);
    Metrics m = metrics(300, 0, 20);  // lines of 24, gaps of 10
    m.height = 6 * 24 + 5 * 10 + 20 + 24;  // room for the heading but not for what follows
    PageStarts p;
    paginate(c, m, p);
    CHECK_EQ(p.size(), 2u);
    CHECK_EQ(p[1], c.paras[6].start);
}

TEST(book_picture_sizes)
{
    int w, h;
    fitPicture(2000, 1000, 900, 560, &w, &h);
    CHECK(w == 900 && h == 450);
    fitPicture(100, 50, 900, 560, &w, &h);
    CHECK(w == 100 && h == 50);
    fitPicture(10, 100000, 900, 560, &w, &h);
    CHECK(w == 1 && h == 560);
    fitPicture(0, 5, 900, 560, &w, &h);
    CHECK(w == 0 && h == 0);
}

TEST(book_find)
{
    const Str t("Bir gün IŞIK İstanbul’a vardı, ışık söndü.");
    size_t len = 0;
    const size_t a = findText(t, "ışık", 0, &len);
    CHECK_EQ(std::string(t.data() + a, len), std::string("IŞIK"));
    const size_t b = findText(t, "işik", a + len, &len);
    CHECK_EQ(std::string(t.data() + b, len), std::string("ışık"));
    CHECK(findText(t, "istanbul'a", 0, &len) != Str::npos);
    CHECK(findText(t, "yok", 0, &len) == Str::npos);
    CHECK(findText(t, "", 0, &len) == Str::npos);
}

TEST(book_places)
{
    namespace pl = hb::book::places;
    CHECK(pl::adopt(hb::json::parse("{\"schema\":2}", 12)) == nullptr);
    hb::json::Doc d = pl::adopt(nullptr);
    char k1[17], k2[17];
    pl::keyOf("urn:1", "T", "a.epub", k1);
    pl::keyOf("urn:1", "T", "renamed.epub", k2);
    CHECK_EQ(std::string(k1), std::string(k2));
    pl::keyOf("", "", "b.epub", k2);
    CHECK(std::string(k1) != k2);
    cJSON *b = pl::put(d.get(), k1, "/sd/a.epub", 10, "T", "A");
    CHECK_EQ(pl::readUtc(b), (int64_t)0);
    pl::setPlace(b, {3, 1234, 420}, 1000);
    CHECK(pl::addMark(b, {3, 50, 1}, "later"));
    CHECK(pl::addMark(b, {1, 900, 1}, "first"));
    CHECK(pl::put(d.get(), k1, "/sd/moved.epub", 10, "T", "A") == b);  // a moved file keeps its place
    CHECK_EQ(pl::place(b).offset, 1234u);
    CHECK(pl::byFile(d.get(), "/sd/moved.epub", 10) == b);
    CHECK(pl::byFile(d.get(), "/sd/moved.epub", 11) == nullptr);
    pl::Place p;
    const char *text;
    CHECK(pl::markAt(b, 0, &p, &text) && std::string(text) == "first");
    CHECK_EQ(pl::markOn(b, 3, 0, 100), 1);
    CHECK_EQ(pl::markOn(b, 3, 51, 100), -1);
    pl::removeMark(b, 0);
    CHECK_EQ(pl::markCount(b), 1);
    pl::setPlace(b, {4, 1, 500}, 0);  // no clock: the time stays
    CHECK_EQ(pl::readUtc(b), (int64_t)1000);
    // Full: the unread go first, one with bookmarks and the new one stay.
    for (int i = 0; i < pl::kMaxBooks + 60; ++i) {
        char key[17];
        snprintf(key, sizeof key, "k%d", i);
        cJSON *x = pl::put(d.get(), key, "f", i, "t", "a");
        CHECK(x != nullptr && pl::byKey(d.get(), key) == x);
        if (i < 5) pl::setPlace(x, {}, 2000 + i);
    }
    CHECK_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(d.get(), "books")), pl::kMaxBooks);
    CHECK(pl::byKey(d.get(), k1) != nullptr);
    CHECK(pl::byKey(d.get(), "k0") != nullptr);
    CHECK(pl::byKey(d.get(), "k10") == nullptr);
    // A file from elsewhere with odd values is read without harm.
    hb::json::Doc odd = pl::adopt(hb::json::parse("{\"schema\":1,\"books\":[{\"key\":\"q\",\"chapter\":-5,\"offset\":1e99,\"marks\":7}]}", 71));
    CHECK(odd != nullptr);
    if (odd) {
        cJSON *q = pl::byKey(odd.get(), "q");
        CHECK_EQ(pl::place(q).chapter, 0);
        CHECK_EQ(pl::markCount(q), 0);
        CHECK(pl::addMark(q, {}, "x"));
    }
}
