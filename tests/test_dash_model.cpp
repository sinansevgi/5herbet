#include <string>

#include "dash_model.h"
#include "harness.h"

using namespace hb::app::system::dash;

static std::string grid(const Place *p, int n)
{
    // One letter per widget ('a' + i), '.' for a free cell; rows split by '/'.
    std::string g;
    for (int r = 0; r < kRows; ++r) {
        if (r) g += '/';
        for (int c = 0; c < kCols; ++c) {
            char ch = '.';
            for (int i = 0; i < n; ++i)
                if (p[i].placed() && c >= p[i].col && c < p[i].col + p[i].w && r >= p[i].row && r < p[i].row + p[i].h)
                    ch = (char)('a' + i);
            g += ch;
        }
    }
    return g;
}

TEST(dash_pack_default_fills_the_page)
{
    // day 2x1, month, due, habits 2x1, alarm, timers, world 2x1, notes
    const Want w[] = {{2, 1}, {1, 1}, {1, 1}, {2, 1}, {1, 1}, {1, 1}, {2, 1}, {1, 1}};
    Place p[8];
    CHECK_EQ(pack(w, 8, p), 8);
    CHECK_EQ(grid(p, 8), "aabc/ddef/gghh");  // notes grew into the last cell
}

TEST(dash_pack_hidden_widget_closes_the_gap)
{
    // Timers not running (0x0): notes takes its cell, world grows across.
    const Want w[] = {{2, 1}, {1, 1}, {1, 1}, {2, 1}, {1, 1}, {0, 0}, {2, 1}, {1, 1}};
    Place p[8];
    CHECK_EQ(pack(w, 8, p), 7);
    CHECK(!p[5].placed());
    CHECK_EQ(grid(p, 8), "aabc/ddeh/gggg");
}

TEST(dash_pack_few_widgets_grow)
{
    const Want one[] = {{2, 1}};
    Place p[3];
    CHECK_EQ(pack(one, 1, p), 1);
    CHECK_EQ(grid(p, 1), "aaaa/aaaa/aaaa");
    const Want two[] = {{1, 1}, {1, 2}};
    CHECK_EQ(pack(two, 2, p), 2);
    CHECK_EQ(grid(p, 2), "abbb/abbb/abbb");  // a grows down; b right, then down
}

TEST(dash_pack_too_many_are_left_out)
{
    Want w[14];
    for (Want &x : w) x = {1, 1};
    w[0] = {2, 2};
    Place p[14];
    CHECK_EQ(pack(w, 14, p), 9);  // 4 cells + 8 singles = 12
    CHECK(p[8].placed());
    CHECK(!p[9].placed());
    const Want big[] = {{5, 1}, {1, 4}, {1, 1}};
    CHECK_EQ(pack(big, 3, p), 1);  // larger than the page: never placed
    CHECK(!p[0].placed());
    CHECK(!p[1].placed());
}

static Layout make()
{
    Layout l;
    l.add("day", true);
    l.add("month", true);
    l.add("due", true);
    l.add("clock", false);
    return l;
}

static std::string saved(const Layout &l)
{
    char buf[128];
    CHECK(l.save(buf, sizeof buf));
    return buf;
}

TEST(dash_layout_default_and_load)
{
    Layout l = make();
    CHECK_EQ(saved(l), "day,month,due,-clock");
    l.load("due,-day,,gone,due,clock");  // empty, unknown, duplicate
    CHECK_EQ(saved(l), "due,-day,clock,month");  // month: not named, default on, appended
    CHECK(!l.on[l.indexOf("day")]);
    CHECK(l.on[l.indexOf("clock")]);
    l.load(nullptr);
    CHECK_EQ(saved(l), "day,month,due,-clock");
    l.load("a_name_much_longer_than_twenty_three,-month");
    CHECK_EQ(saved(l), "-month,day,due,-clock");
    l.reset();
    CHECK_EQ(saved(l), "day,month,due,-clock");
}

TEST(dash_layout_toggle_move)
{
    Layout l = make();
    const int clock = l.indexOf("clock"), day = l.indexOf("day");
    l.toggle(clock);
    CHECK(l.move(clock, -1));
    CHECK_EQ(saved(l), "day,month,clock,due");
    CHECK(!l.move(day, -1));
    CHECK(!l.move(l.indexOf("due"), 1));
    CHECK(!l.move(-1, 1));
    CHECK_EQ(l.position(clock), 2);
    char tiny[6];
    CHECK(!l.save(tiny, sizeof tiny));
    for (int i = 0; i < kMaxWidgets; ++i) l.add("x", true);
    CHECK_EQ(l.count, kMaxWidgets);
}
