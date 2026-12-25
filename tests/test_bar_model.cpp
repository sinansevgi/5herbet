#include <string>

#include "harness.h"
#include "hb_bar_model.h"

using namespace hb::shell;

static BarModel make()
{
    BarModel m;
    const char *ids[] = {"agenda", "time", "word", "files", "habits", "feeds", "listen", "calc", "record", "gps"};
    for (const char *id : ids) m.ids[m.appCount++] = id;
    return m;
}

static std::string saved(const BarModel &m)
{
    char buf[128];
    CHECK(m.save(buf, sizeof buf));
    return buf;
}

TEST(bar_default_and_extras)
{
    BarModel m = make();
    m.load(kDefaultPinned);
    CHECK_EQ(m.pinnedCount, 4);
    CHECK_EQ(saved(m), "agenda,time,word,files");
    int ex[kMaxApps];
    const int n = m.extras(ex, kMaxApps);
    CHECK_EQ(n, 6);
    CHECK_EQ(std::string(m.ids[ex[0]]), "habits");  // registration order
    CHECK_EQ(std::string(m.ids[ex[5]]), "gps");
    for (int i = 0; i < n; ++i) CHECK(!m.isPinned(ex[i]));  // never in both places
}

TEST(bar_load_is_forgiving)
{
    BarModel m = make();
    m.load("word,,gone,word,agenda,");  // empty, unknown, duplicate, trailing comma
    CHECK_EQ(saved(m), "word,agenda");
    m.load("");
    CHECK_EQ(m.pinnedCount, 0);
    m.load(nullptr);
    CHECK_EQ(m.pinnedCount, 0);
    m.load("agenda,time,word,files,habits,feeds,listen,calc,record,gps");  // more than fit
    CHECK_EQ(m.pinnedCount, kMaxPinned);
    CHECK(!m.isPinned(m.indexOf("gps")));
    m.load("an_id_much_longer_than_thirty_one_characters,time");
    CHECK_EQ(saved(m), "time");
}

TEST(bar_pin_unpin_move)
{
    BarModel m = make();
    m.load(kDefaultPinned);
    const int feeds = m.indexOf("feeds"), time = m.indexOf("time"), agenda = m.indexOf("agenda");
    CHECK(m.pin(feeds));  // leaves Extras, goes to the end
    CHECK_EQ(saved(m), "agenda,time,word,files,feeds");
    CHECK(!m.pin(feeds));  // already pinned
    int ex[kMaxApps];
    CHECK_EQ(m.extras(ex, kMaxApps), 5);
    CHECK(m.unpin(time));  // back to Extras
    CHECK_EQ(saved(m), "agenda,word,files,feeds");
    CHECK(!m.unpin(time));
    CHECK(m.move(feeds, -1));
    CHECK_EQ(saved(m), "agenda,word,feeds,files");
    CHECK(!m.move(agenda, -1));  // already first
    CHECK(!m.move(m.indexOf("files"), 1));  // already last
    CHECK(!m.move(time, 1));  // not on the bar
    CHECK(!m.pin(-1));
    CHECK(!m.pin(m.appCount));
    for (int i = 0; i < m.appCount; ++i) m.pin(i);
    CHECK_EQ(m.pinnedCount, kMaxPinned);  // full: the rest stay in Extras
    CHECK_EQ(m.extras(ex, kMaxApps), m.appCount - kMaxPinned);
    char tiny[8];
    CHECK(!m.save(tiny, sizeof tiny));
}
