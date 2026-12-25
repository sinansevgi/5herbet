// IRC lines and one server's login (docs/apps/irc.md).

#include <string>

#include "harness.h"
#include "hb_irc.h"
#include "hb_irc_lists.h"

using namespace hb::irc;

static std::string lines(Client &c)
{
    std::string s;
    for (const std::string &l : c.takeLines()) s += l + "|";
    return s;
}

TEST(irc_parse_tags_prefix_params)
{
    Line l;
    CHECK(parse("@time=2026-12-21T14:02:05.123Z;x=a\\:b\\sc;y :Kemal!k@host privmsg #esp32 :hello  there: ok\r\n", &l));
    CHECK_EQ(l.command, std::string("PRIVMSG"));
    CHECK_EQ(l.nick(), std::string("Kemal"));
    CHECK_EQ(l.tag("x"), std::string("a;b c"));
    CHECK(l.tag("y").empty() && l.tag("z").empty());
    CHECK_EQ(l.at(0) + "|" + l.at(1) + "|" + l.at(9), std::string("#esp32|hello  there: ok|"));
    CHECK_EQ(serverTime(l.tag("time")), (int64_t)1797861725);
    CHECK_EQ(serverTime("1970"), (int64_t)0);
    CHECK_EQ(serverTime("2024-02-29T00:00:00Z"), (int64_t)1709164800);
    CHECK(!parse("", &l) && !parse(":only.prefix", &l));
    CHECK(parse("PING", &l) && l.params.empty());
}

TEST(irc_strip_formatting)
{
    CHECK_EQ(strip("\x03" "04,12red\x03 \x02" "bold\x02 \x1Dit\x0F \x03" "7,x \x04" "FF00FFhex"), std::string("red bold it ,x hex"));
    CHECK_EQ(strip("a\x03" "123"), std::string("a3"));
    CHECK_EQ(strip("t\xC3\xBCrk\t!"), std::string("t\xC3\xBCrk !"));
}

TEST(irc_split_long)
{
    std::string t;
    for (int i = 0; i < 200; ++i) t += "word" + std::to_string(i) + " ";
    std::string back;
    for (const std::string &p : split("#chan", t)) {
        CHECK(100 + 11 + 5 + 2 + p.size() <= 510);

        back += p + " ";
    }
    CHECK_EQ(back.substr(0, t.size()), t);
    std::string u;
    for (int i = 0; i < 400; ++i) u += "\xC4\x9F";  // no space: cut between letters
    size_t total = 0;
    for (const std::string &p : split("#chan", u)) {
        CHECK_EQ(p.size() % 2, (size_t)0);
        total += p.size();
    }
    CHECK_EQ(total, u.size());
    CHECK(split("#c", "").empty());
}

TEST(irc_cap_sasl_steps)
{
    Config cfg;
    cfg.nick = "sin";
    cfg.saslUser = "sin";
    cfg.saslPassword = "pw";
    cfg.channels = {"#a", "#b"};
    Client c(cfg);
    c.start();
    CHECK_EQ(lines(c), std::string("CAP LS 302|NICK sin|USER sin 0 * :sin|"));
    c.receive(":s CAP * LS * :multi-prefix sasl=PLAIN,EXTERNAL");
    CHECK(lines(c).empty());  // more to come
    c.receive(":s CAP * LS :server-time message-tags");
    CHECK_EQ(lines(c), std::string("CAP REQ :server-time message-tags sasl|"));
    c.receive(":s CAP * ACK :server-time message-tags sasl");
    c.receive("AUTHENTICATE +");
    CHECK_EQ(lines(c), std::string("AUTHENTICATE PLAIN|AUTHENTICATE AHNpbgBwdw==|"));
    c.receive(":s 903 sin :ok");
    c.receive(":s 433 * sin :in use");
    c.receive(":s 001 sin_ :Welcome");
    CHECK_EQ(lines(c), std::string("CAP END|NICK sin_|JOIN #a|JOIN #b|"));
    CHECK(c.ready() && c.nick() == "sin_");
    c.receive("PING :x y");
    CHECK_EQ(lines(c), std::string("PONG :x y|"));

    Client f(cfg);  // refused: said, and the login goes on
    f.receive(":s CAP * LS :sasl");
    f.receive(":s CAP * ACK :sasl");
    f.receive(":s 904 * :failed");
    CHECK_EQ(lines(f), std::string("CAP REQ :sasl|AUTHENTICATE PLAIN|CAP END|"));
    CHECK(f.takeEvents().at(0).kind == Event::Error);
    Client n(cfg);  // no SASL there: NickServ
    n.receive(":s CAP * LS :");
    n.receive(":s 001 sin :Hi");
    CHECK_EQ(lines(n), std::string("CAP END|PRIVMSG NickServ :IDENTIFY sin pw|JOIN #a|JOIN #b|"));
    CHECK_EQ(backoffSeconds(1), 5);
    CHECK_EQ(backoffSeconds(3), 20);
    CHECK_EQ(backoffSeconds(50), 300);
}

TEST(irc_messages_and_commands)
{
    Config cfg;
    cfg.nick = "sin";
    Client c(cfg);
    CHECK(c.type("#a", "x") != nullptr);
    c.receive(":s 001 sin :Hi");
    c.takeEvents();
    lines(c);
    c.receive(":Kem!k@h PRIVMSG sin :hey");
    c.receive(":Kem!k@h PRIVMSG #a :\1ACTION waves\1");
    c.receive(":Kem!k@h PRIVMSG sin :\1VERSION\1");
    c.receive(":SIN!s@h PRIVMSG Kem :from my phone");
    c.receive(":op!o@h KICK #a sin :bye");
    auto e = c.takeEvents();
    CHECK_EQ(e.size(), (size_t)4);
    CHECK(e[0].target == "Kem" && !e[0].mine);
    CHECK(e[1].kind == Event::Action && e[1].text == "waves" && e[1].target == "#a");
    CHECK(e[2].mine && e[2].target == "Kem");
    CHECK(e[3].kind == Event::Part && e[3].mine);
    CHECK(c.type("#a", "hello\r\nQUIT") == nullptr);
    CHECK(c.type("#a", "\\join x") == nullptr);
    CHECK(c.type("#a", "/me sits") == nullptr);
    CHECK(c.type("#a", "/msg Kem hi you") == nullptr);
    CHECK(c.type("#a", "/part") == nullptr);
    CHECK_EQ(lines(c), std::string("PRIVMSG #a :hello  QUIT|JOIN #x|PRIVMSG #a :\1ACTION sits\1|PRIVMSG Kem :hi you|PART #a|"));
    CHECK(c.type("#a", "/names") == nullptr && c.takeLines().back() == "NAMES #a");
    CHECK(c.type("#a", "/fly") != nullptr && c.type("Kem", "/topic x") != nullptr);
    CHECK(mentions("Sin: look", "sin") && mentions("ask sin", "sin") && !mentions("since", "sin") && !mentions("using", "sin"));
    CHECK(sameName("a[b]", "A{B}") && isChannel("#a") && !isChannel("Kem"));
}

static Client up(std::vector<std::string> before = {})
{
    Config cfg;
    cfg.nick = "sin";
    Client c(cfg);
    for (const std::string &l : before) c.receive(l);
    c.receive(":s 001 sin :Hi");
    c.takeEvents();
    c.takeLines();
    return c;
}

TEST(irc_secrets_are_masked)
{
    CHECK_EQ(masked("NickServ", "IDENTIFY sin hunter2"), std::string("IDENTIFY ****"));
    CHECK_EQ(masked("nickserv@services.x", " set password hunter2"), std::string("set ****"));
    CHECK_EQ(masked("NickServ", "hunter2 oops"), std::string("hunter2 ****"));
    CHECK_EQ(masked("NickServ", "help register"), std::string("help register"));
    CHECK_EQ(masked("Kem", "identify yourself now"), std::string("identify yourself now"));
    Client c = up();
    for (const char *t : {"/msg NickServ IDENTIFY sin hunter2", "/ns identify hunter2"}) CHECK(c.type("#a", t) == nullptr);
    CHECK(c.type("NickServ", "REGISTER hunter2 a@b.c") == nullptr);
    c.receive(":sin!s@h PRIVMSG NickServ :IDENTIFY hunter2");  // a bouncer's copy
    const auto e = c.takeEvents();
    CHECK_EQ(e.size(), (size_t)4);
    for (const Event &x : e) CHECK(x.text.find("hunter2") == std::string::npos);
    CHECK_EQ(lines(c), std::string("PRIVMSG NickServ :IDENTIFY sin hunter2|PRIVMSG NickServ :identify hunter2|PRIVMSG NickServ :REGISTER hunter2 a@b.c|"));
}

TEST(irc_register_and_confirm)
{
    bool ns = false;
    Client c = up();
    CHECK(c.registerAccount("a@b.c", "abc", &ns) != nullptr && c.registerAccount("nobody", "hunter2", &ns) != nullptr);
    CHECK(c.takeLines().empty());
    CHECK(c.registerAccount("a@b.c", "hunter2", &ns) == nullptr && ns);
    CHECK(c.confirmAccount("k1") == nullptr);
    c.receive(":NickServ!n@s NOTICE sin :type /msg NickServ CONFIRM <code>");
    CHECK(c.confirmAccount("k1") == nullptr && c.confirmAccount("") != nullptr);
    CHECK_EQ(lines(c), std::string("PRIVMSG NickServ :REGISTER hunter2 a@b.c|PRIVMSG NickServ :VERIFY REGISTER sin k1|PRIVMSG NickServ :CONFIRM k1|"));
    Client o = up({":s CAP * LS :draft/account-registration=x", ":s CAP * ACK :draft/account-registration"});
    CHECK(o.registerAccount("a@b.c", "hunter2", &ns) == nullptr && !ns && o.confirmAccount("k1") == nullptr);
    CHECK_EQ(lines(o), std::string("REGISTER * a@b.c :hunter2|VERIFY sin k1|"));
    CHECK(o.takeEvents().empty());
    o.receive(":s FAIL REGISTER WEAK_PASSWORD sin :Too weak");
    const auto e = o.takeEvents();
    CHECK(e.size() == 1 && e[0].kind == Event::Error && e[0].text == "Too weak");
}

TEST(irc_server_window_list_whois)
{
    Client c = up();
    c.receive(":s 005 sin PREFIX=(qov)~@+ ELIST=CMNTU :are supported");
    c.receive(":s 372 sin :- Welcome");
    c.receive(":irc.s.net NOTICE sin :Restart at noon");
    c.receive(":s 252 sin 40 :operators online");
    auto e = c.takeEvents();
    CHECK_EQ(e.size(), (size_t)3);
    for (const Event &x : e) CHECK(x.kind == Event::Server);
    CHECK_EQ(e[0].text + "|" + e[2].text, std::string("Welcome|40 operators online"));
    c.type("#a", "/list");
    c.type("#a", "/whois Ann");
    c.type("#a", "/kick bob go");
    c.type("#a", "/deop bob");
    c.type("#a", "/voice bob");
    c.type("#a", "/ban bob");
    c.type("#a", "/mode +t");
    c.type("#a", "/raw PING x");
    CHECK(c.type("Kem", "/op bob") != nullptr);
    CHECK_EQ(lines(c), std::string("LIST >4|WHOIS Ann|KICK #a bob :go|MODE #a -o bob|MODE #a +v bob|MODE #a +b bob!*@*|MODE #a +t|PING x|"));
    c.receive(":s 322 sin #esp32 214 :[+nt] Chips");
    c.receive(":s 323 sin :End");
    c.receive(":s 311 sin Ann ann host.x * :Ann B");
    c.receive(":s 317 sin ann 125 1700000000 :idle");
    c.receive(":s 318 sin ann :End");
    c.receive(":s 301 sin ann :Lunch");  // not asked: for the window
    e = c.takeEvents();
    CHECK_EQ(e.size(), (size_t)6);
    CHECK(e[0].kind == Event::Channel && e[0].target == "#esp32" && e[0].count == 214 && e[1].kind == Event::ChannelsEnd);
    CHECK(e[2].kind == Event::Whois && e[2].text == "Ann B  (ann@host.x)" && e[3].text == "Quiet for 2 min");
    CHECK(e[4].kind == Event::WhoisEnd && e[5].kind == Event::Server);
    c.receive(":op!o@h MODE #a +t");
    CHECK(lines(c).empty());
    c.receive(":op!o@h MODE #a +o Ann");
    CHECK_EQ(lines(c), std::string("NAMES #a|"));
    c.receive(":s 263 sin LIST :Try again later");
    e = c.takeEvents();
    CHECK(e.size() == 4 && e[1].text == "+o Ann" && e[2].kind == Event::Error && e[3].kind == Event::ChannelsEnd);
}

TEST(irc_people_and_channels)
{
    People p;
    p.names("zed @+Kem +bob ann ");
    CHECK_EQ(p.size(), 0);
    p.names("Bea");
    p.namesEnd();
    auto all = [&] {
        std::string s;
        for (int i = 0; i < p.size(); ++i) s += std::string(1, p.at(i).rank) + p.at(i).nick + ",";
        return s;
    };
    CHECK_EQ(all(), std::string("@Kem,+bob, ann, Bea, zed,"));
    CHECK(p.add("cem") && !p.add("CEM") && p.remove("ZED") && !p.remove("zed") && p.rename("kem", "abe") && !p.rename("no", "x"));
    CHECK_EQ(all(), std::string("@abe,+bob, ann, Bea, cem,"));
    CHECK_EQ(p.complete("b", ""), std::string("Bea"));
    CHECK_EQ(p.complete("b", "Bea"), std::string("bob"));
    CHECK_EQ(p.complete("b", "bob"), std::string("Bea"));
    CHECK(p.complete("q", "").empty());
    const std::string longNick(60, 'x');
    CHECK(p.add(longNick) && p.has(longNick) && p.remove(longNick));

    Channels l;
    l.add("#small", 3, "ESP things");
    l.add("#esp32", 214, "Chips");
    l.add("#a", 214, "");
    l.filter("");
    CHECK_EQ(std::string(l.at(0).name) + l.at(1).name + l.at(2).name, std::string("#a#esp32#small"));
    l.filter("esp");
    CHECK_EQ(l.size(), 2);
    for (int i = 0; i < 6000; ++i) l.add("#x" + std::to_string(i), i, "t");
    CHECK_EQ(l.all(), Channels::kMost);
}
