// Saved SSH hosts and the host-key rule (docs/apps/ssh.md §6, R5).

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_ssh_hosts.h"

using namespace hb::ssh;

TEST(ssh_hosts_blob_roundtrip)
{
    Hosts in;
    Host h;
    strcpy(h.name, "freshrss");
    CHECK(parseAddress("admin@192.168.1.10:2222", &h));
    strcpy(h.known, "SHA256:abc");
    h.last = 1798070400;
    in.push_back(h);
    strcpy(h.name, "pi \"4\"");
    CHECK(parseAddress("raspberrypi", &h));
    h.useKey = false;
    strcpy(h.password, "p\\\"w");
    in.push_back(h);
    const hb::json::Text t = encode(in);
    Hosts out;
    CHECK(decode(t.get(), &out));
    CHECK_EQ(out.size(), (size_t)2);
    CHECK_EQ(std::string(out[0].user), std::string("admin"));
    CHECK_EQ(std::string(out[0].address), std::string("192.168.1.10"));
    CHECK_EQ((int)out[0].port, 2222);
    CHECK(out[0].useKey && out[0].password[0] == 0 && out[0].last == 1798070400);
    CHECK_EQ(std::string(out[1].password), std::string("p\\\"w"));
    CHECK_EQ(std::string(out[1].name), std::string("pi \"4\""));
    CHECK(!decode("{", &out) && out.empty());
    CHECK(!decode("{\"schema\":9,\"hosts\":[]}", &out));
    CHECK(decode("{\"schema\":1,\"hosts\":[{\"name\":\"x\"},5]}", &out) && out.empty());  // unusable ones are left out
}

TEST(ssh_hosts_address)
{
    Host h;
    CHECK(parseAddress("fe80::1", &h) && h.port == 22);
    CHECK_EQ(std::string(h.address), std::string("fe80::1"));
    for (const char *bad : {"", "a:", "a:0", "a:70000", "a:2x", "@a", "user@"}) CHECK(!parseAddress(bad, &h));
    Host p;
    CHECK(problem(p) != nullptr);
    strcpy(p.name, "x");
    strcpy(p.address, "a b");
    strcpy(p.user, "u");
    CHECK(problem(p) != nullptr);
    strcpy(p.address, "ab");
    CHECK(problem(p) == nullptr);
}

TEST(ssh_known_key_rules)
{
    Host h;
    CHECK(checkKey(h, "SHA256:a") == KeyCheck::New);
    strcpy(h.known, "SHA256:a");
    CHECK(checkKey(h, "SHA256:a") == KeyCheck::Same);
    CHECK(checkKey(h, "SHA256:b") == KeyCheck::Changed);
    CHECK(checkKey(h, "") == KeyCheck::Changed);
}
