#include <string>

#include "harness.h"
#include "hb_json.h"
#include "hb_store_recovery.h"
#include "hb_wifi_list.h"

using namespace hb::store;
using namespace hb::net;

TEST(store_recovery_actions)
{
    const auto acts = recoveryActions({".", "..", "wifi.json", "wifi.json.tmp", "todos.json.tmp", "a.tmp", ".tmp",
                                       "x.json.tmp.bak", "y.json.bad-1792236341"});
    CHECK_EQ(acts.size(), 3u);
    // Target present: the cut came before the remove — drop the (maybe partial) .tmp.
    CHECK(acts[0].kind == RecoveryAction::DeleteTmp);
    CHECK_EQ(acts[0].target, "wifi.json");
    // Target missing: the cut came between remove and rename — promote.
    CHECK(acts[1].kind == RecoveryAction::PromoteTmp);
    CHECK_EQ(acts[1].target, "todos.json");
    CHECK(acts[2].kind == RecoveryAction::PromoteTmp);
    CHECK_EQ(acts[2].target, "a");
    CHECK(recoveryActions({}).empty());
}

static Load parse(const std::string &s, WifiList &l, int &skipped)
{
    return parseWifiList(s.data(), s.size(), &l, &skipped);
}

TEST(wifi_list_parse)
{
    WifiList l;
    int skipped = 0;
    CHECK(parse(R"({"schema":1,"networks":[{"ssid":"Home","password":"secret12"},{"ssid":"Cafe"}]})", l,
                skipped) == Load::Ok);
    CHECK_EQ(l.count, 2);
    CHECK_EQ(std::string(l.nets[0].ssid), "Home");
    CHECK_EQ(std::string(l.nets[1].password), "");  // open network
    CHECK_EQ(skipped, 0);

    // Bad entries are skipped, not fatal; duplicates keep the first.
    CHECK(parse(R"({"schema":1,"networks":[{"ssid":""},{"password":"x"},{"ssid":"123456789012345678901234567890123"},
                {"ssid":"A","password":"1"},{"ssid":"A","password":"2"},7]})",
                l, skipped) == Load::Ok);
    CHECK_EQ(l.count, 1);
    CHECK_EQ(std::string(l.nets[0].password), "1");
    CHECK_EQ(skipped, 5);

    CHECK(parse("", l, skipped) == Load::Malformed);
    CHECK(parse("{not json", l, skipped) == Load::Malformed);
    CHECK(parse("[]", l, skipped) == Load::Malformed);
    CHECK(parse(R"({"networks":[]})", l, skipped) == Load::Malformed);  // no schema
    CHECK(parse(R"({"schema":1})", l, skipped) == Load::Malformed);     // no list
    CHECK(parse(R"({"schema":2,"networks":[]})", l, skipped) == Load::NewerSchema);
    CHECK_EQ(l.count, 0);
}

TEST(wifi_list_roundtrip)
{
    WifiList l;
    CHECK(rememberNetwork(l, "Home", "pässwörd \"quoted\" \\ /"));
    CHECK(rememberNetwork(l, "Phone", ""));
    hb::json::Text t = serialiseWifiList(l);
    CHECK(t != nullptr);
    WifiList back;
    int skipped = 0;
    CHECK(parseWifiList(t.get(), std::string(t.get()).size(), &back, &skipped) == Load::Ok);
    CHECK_EQ(back.count, 2);
    CHECK_EQ(std::string(back.nets[0].ssid), "Phone");  // most recent first
    CHECK_EQ(std::string(back.nets[1].password), "pässwörd \"quoted\" \\ /");
    // Human-readable: pretty-printed, keys spelled out.
    CHECK(std::string(t.get()).find("\"schema\":\t1") != std::string::npos);
}

TEST(wifi_list_remember_forget_pick)
{
    WifiList l;
    CHECK(!rememberNetwork(l, "", "x"));
    CHECK(!rememberNetwork(l, "S", std::string(65, 'p').c_str()));
    for (int i = 0; i < kMaxNetworks; ++i) CHECK(rememberNetwork(l, ("N" + std::to_string(i)).c_str(), "pw"));
    CHECK_EQ(l.count, kMaxNetworks);
    CHECK(rememberNetwork(l, "New", "pw"));  // full: the oldest (N0) goes
    CHECK_EQ(l.count, kMaxNetworks);
    CHECK_EQ(findNetwork(l, "N0"), -1);
    CHECK_EQ(findNetwork(l, "New"), 0);
    CHECK(rememberNetwork(l, "N5", "changed"));  // rejoin moves to front, updates
    CHECK_EQ(findNetwork(l, "N5"), 0);
    CHECK_EQ(std::string(l.nets[0].password), "changed");
    CHECK_EQ(l.count, kMaxNetworks);
    CHECK(forgetNetwork(l, "N5"));
    CHECK(!forgetNetwork(l, "N5"));
    CHECK_EQ(l.count, kMaxNetworks - 1);

    WifiList w;
    rememberNetwork(w, "Office", "a");
    rememberNetwork(w, "Home", "b");  // Home is now the more recent
    const Seen scan[] = {{"Stranger", -30}, {"Office", -70}, {"Home", -60}};
    CHECK_EQ(pickNetwork(w, scan, 3), findNetwork(w, "Home"));
    const Seen tie[] = {{"Office", -60}, {"Home", -60}};
    CHECK_EQ(pickNetwork(w, tie, 2), findNetwork(w, "Home"));
    const Seen none[] = {{"Stranger", -30}};
    CHECK_EQ(pickNetwork(w, none, 1), -1);
    CHECK_EQ(pickNetwork(w, nullptr, 0), -1);
}
