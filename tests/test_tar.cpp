// The backup archive (hb_tar.h; docs/apps/web-apps.md R8).

#include <algorithm>
#include <cstring>
#include <map>
#include <string>

#include "harness.h"
#include "hb_tar.h"

using namespace hb::tar;

namespace {

struct Files : Reader::Sink {
    std::map<std::string, std::string> got;
    std::string at;
    int ended = 0;
    bool file(const char *path, uint64_t) override { at = path; got[at]; return true; }
    bool data(const uint8_t *p, size_t n) override { got[at].append((const char *)p, n); return true; }
    bool fileEnd() override { ++ended; return true; }
};

std::string add(const std::string &path, const std::string &body)
{
    uint8_t h[kMaxHeader];
    const size_t n = header(h, path.c_str(), (uint32_t)body.size(), 1798120000);
    return std::string((char *)h, n) + body + std::string(padding(body.size()), '\0');
}

std::string fixSum(std::string b)
{
    memset(&b[148], ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < kBlock; ++i) sum += (uint8_t)b[i];
    snprintf(&b[148], 8, "%06o", sum);
    return b;
}

bool feedAll(Reader &r, const std::string &a, size_t step)
{
    for (size_t i = 0; i < a.size(); i += step)
        if (!r.feed((const uint8_t *)a.data() + i, std::min(step, a.size() - i))) return false;
    return true;
}

std::string stage(const char *n)
{
    char out[300];
    return stagePath(n, out, sizeof out) ? out : "<refused>";
}

const std::string kEndMark(kEnd, '\0');

}  // namespace

TEST(tar_roundtrip_in_any_pieces)
{
    const std::string longName = "Home/Documents/" + std::string(180, 'x') + ".md", big(1500, 'b');
    const std::string a = add("5herbet/agenda/entries.json", "{}") + add(longName, big) + add("Home/Sheets/empty.csv", "") +
                          add("Home/Journal/çay.md", std::string(512, 'e')) + kEndMark;
    CHECK_EQ(a.size() % kBlock, (size_t)0);
    for (size_t step : {(size_t)1, (size_t)7, (size_t)511, (size_t)512, (size_t)513, a.size()}) {
        Files f;
        Reader r(f);
        CHECK(feedAll(r, a, step));
        CHECK(r.complete());
        CHECK_EQ(f.ended, 4);
        CHECK_EQ(f.got.size(), (size_t)4);
        CHECK(f.got[longName] == big);
        CHECK_EQ(f.got["5herbet/agenda/entries.json"], std::string("{}"));
        CHECK_EQ(f.got["Home/Journal/çay.md"].size(), (size_t)512);
    }
}

TEST(tar_cut_or_damaged)
{
    const std::string a = add("5herbet/a", "hello") + kEndMark;
    for (size_t n = 0; n < a.size(); n += 100) {
        Files f;
        Reader r(f);
        feedAll(r, a.substr(0, n), 64);
        CHECK(!r.complete());
    }
    std::string b = a;
    b[3] ^= 1;
    Files f;
    Reader r(f);
    CHECK(!feedAll(r, b, 512));
    CHECK(!r.feed((const uint8_t *)a.data(), 512));  // stays refused
    Files g;
    Reader q(g);
    CHECK(!feedAll(q, a + add("5herbet/b", "x"), 512));  // after the end
    Files h;
    Reader s(h);
    CHECK(!feedAll(s, std::string(512, 'P'), 512));  // not a tar at all
}

TEST(tar_links_refused_folders_skipped)
{
    std::string link = add("5herbet/a", "");
    link[156] = '2';
    Files f;
    Reader r(f);
    CHECK(!feedAll(r, fixSum(link), 512));
    std::string dir = add("5herbet/", "");
    dir[156] = '5';
    Files g;
    Reader q(g);
    CHECK(feedAll(q, fixSum(dir) + add("5herbet/a", "1") + kEndMark, 512));
    CHECK(q.complete());
    CHECK_EQ(g.got.size(), (size_t)1);
}

TEST(tar_other_makers_names)
{
    // POSIX: a pax header ("path=") as bsdtar and Python write for long names, and a prefix.
    std::string pax = add("PaxHeader/x", "13 mtime=1.5\n28 path=Home/Documents/a.md\n");
    pax[156] = 'x';
    std::string pre = add("a.csv", "2");
    memcpy(&pre[257], "ustar\0" "00", 8);
    memcpy(&pre[345], "Home/Sheets", 11);
    Files f;
    Reader r(f);
    CHECK(feedAll(r, fixSum(pax.substr(0, 512)) + pax.substr(512) + add("short", "1") + fixSum(pre.substr(0, 512)) + pre.substr(512) + kEndMark, 100));
    CHECK_EQ(f.got["Home/Documents/a.md"], std::string("1"));
    CHECK_EQ(f.got["Home/Sheets/a.csv"], std::string("2"));
    std::string badPax = add("PaxHeader/x", "99 path=a\n");
    badPax[156] = 'x';
    Files g;
    Reader q(g);
    CHECK(!feedAll(q, fixSum(badPax.substr(0, 512)) + badPax.substr(512), 512));
}

TEST(tar_stage_paths)
{
    CHECK_EQ(stage("5herbet/agenda/entries.json"), std::string("/sd/5herbet.new/agenda/entries.json"));
    CHECK_EQ(stage("Home/Documents/a b.md"), std::string("/sd/Home/.new/Documents/a b.md"));
    for (const char *bad : {"", "5herbet", "5herbet/", "5herbet/../x", "5herbet/a/../../x", "/5herbet/a", "5herbet//a",
                            "5herbet/a\\b", "5herbet2/a", "Home/Maps/a.img", "Home/a", "Home/Documents/..", "../5herbet/a",
                            "5herbet/a:b", "5herbet/./a"})
        CHECK_EQ(stage(bad), std::string("<refused>"));
    char small[20];
    CHECK(!stagePath("5herbet/agenda/entries.json", small, sizeof small));
}
