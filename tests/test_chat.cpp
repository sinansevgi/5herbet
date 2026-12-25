// Conversations (docs/apps/mesh.md R4, R7, R9, R11).

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_chat.h"

using namespace hb::chat;

TEST(chat_unread_and_keep)
{
    Book b;
    const int all = b.open("Mesh", "Primary", Kind::Channel, 0), kem = b.open("Mesh", "Kemal", Kind::Direct, 7);
    CHECK_EQ(b.open("mesh", "PRIMARY", Kind::Channel, 0), all);
    CHECK_EQ(b.findAddress("Mesh", Kind::Direct, 7), kem);
    CHECK_EQ(b.nextUnread(0), -1);
    CHECK(!b.add(all, make("Ay", "hi", 10), false));  // a channel's chatter: counted, not told
    CHECK(b.add(kem, make("Kemal", "you?", 11), false));
    CHECK(!b.add(kem, make("Kemal", "seen", 12), true));
    CHECK_EQ(b.unread(), 2);
    CHECK_EQ(b.nextUnread(kem), kem);  // the one for me first
    b.read(kem);
    CHECK_EQ(b.nextUnread(kem), all);
    b.add(all, make("Ay", "late", 5), true);
    CHECK_EQ(std::string(b.at(all).messages[0].view()), std::string("late"));
    for (int i = 0; i < 1200; ++i) b.add(all, make("Ay", std::to_string(i), 100 + i), true);
    CHECK((int)b.at(all).messages.size() <= kKept && b.at(all).messages.size() > 400);
    CHECK_EQ(std::string(b.at(all).messages.back().view()), std::string("1199"));
    b.remove(all);
    CHECK_EQ(b.size(), 1);
    Book none;
    CHECK_EQ(none.nextUnread(-1), -1);
}

static Message mine(uint32_t id, int64_t utc)
{
    Message m = make("me", "x", utc);
    m.mine = true;
    m.id = id;
    m.state = State::Sending;
    return m;
}

TEST(chat_delivery)
{
    Book b;
    const int all = b.open("Mesh", "Primary", Kind::Channel, 0), kem = b.open("Mesh", "Kemal", Kind::Direct, 7);
    b.add(kem, mine(1, 100), true);
    b.add(kem, mine(2, 100), true);
    b.add(kem, mine(3, 100), true);
    b.add(all, mine(4, 100), true);
    CHECK_EQ(b.unread(), 0);
    CHECK(b.delivered(1, true) && b.delivered(1, false) && b.delivered(2, false) && !b.delivered(9, true) && !b.delivered(0, true));
    CHECK_EQ(b.expire(159), 0);
    CHECK_EQ(b.expire(160), 2);
    const auto &m = b.at(kem).messages;
    CHECK(m[0].state == State::Delivered && m[1].state == State::Failed && m[2].state == State::Failed);
    CHECK(b.at(all).messages[0].state == State::Sent);  // nobody confirms to a channel
    b.delivered(3, true);  // it did arrive, late
    CHECK(m[2].state == State::Delivered);
}

TEST(chat_log_line)
{
    char out[200], stamp[20];
    Message m = make("Ay\xC5\x9F" "e", "At the\nharbour > soon", 0);
    const size_t n = logLine(m, "2026-12-21 14:02", out, sizeof out);
    CHECK_EQ(std::string(out, n), std::string("2026-12-21 14:02 <Ay\xC5\x9F" "e> At the harbour > soon\n"));
    Message r;
    CHECK(parseLog(out, stamp, &r));
    CHECK_EQ(std::string(stamp) + r.from, std::string("2026-12-21 14:02Ay\xC5\x9F" "e"));
    CHECK_EQ(std::string(r.view()), std::string("At the harbour > soon"));
    m.action = true;
    strcpy(m.from, "Kem");
    logLine(m, "2026-12-21 14:02", out, sizeof out);
    CHECK(parseLog(out, stamp, &r) && r.action && std::string(r.from) == "Kem");
    CHECK_EQ(logLine(m, "2026-12-21 14:02", out, 20), (size_t)0);
    for (const char *bad : {"", "x", "2026-12-21 14:02 hello there", "2026-12-21 14:02 <a>", "2026/12/21 14:02 <a> b"}) CHECK(!parseLog(bad, stamp, &r));
    fileName("#a/b:c. ", out, sizeof out);
    CHECK_EQ(std::string(out), std::string("#a_b_c"));
    fileName("..", out, sizeof out);
    CHECK_EQ(std::string(out), std::string("unnamed"));
}

TEST(chat_nearby_order)
{
    Near n[] = {{0, -1, 0, 50}, {1, 8400, 0, 1}, {2, 320, 0, 1}, {3, -1, 0, 90}, {4, 1200, 0, 1}};
    orderNear(n, 5);
    std::string s;
    for (const Near &x : n) s += std::to_string(x.node);
    CHECK_EQ(s, std::string("24130"));
}
