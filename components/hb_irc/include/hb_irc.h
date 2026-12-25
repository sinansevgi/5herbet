#pragma once

// IRC (docs/apps/irc.md): the line parser and one server's
// conversation up to and after the login. Pure: lines in, lines and events
// out (tests/test_irc.cpp); the socket is irc.cpp's.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::irc {

struct Line {
    std::string tags, prefix, command;
    std::vector<std::string> params;
    std::string nick() const;                     // of the prefix
    std::string tag(std::string_view key) const;  // unescaped; empty when absent
    const std::string &at(size_t i) const;        // a parameter, or empty
};
bool parse(std::string_view raw, Line *out);  // without its CR LF

std::string strip(std::string_view text);  // colours, bold and the like taken out
int64_t serverTime(std::string_view iso);  // "2026-12-21T14:02:05.123Z" -> UTC; 0: not one
bool mentions(std::string_view text, std::string_view nick);  // as a word, any case
bool sameName(std::string_view a, std::string_view b);        // IRC's own idea of case
bool isChannel(std::string_view name);
// Pieces that fit a 512-byte line to `target`, cut at a space, never inside a letter.
std::vector<std::string> split(std::string_view target, std::string_view text);

struct Config {
    std::string nick, realName;
    std::string saslUser, saslPassword;  // empty: none
    std::string serverPassword;          // a bouncer's (user:password)
    std::vector<std::string> channels;
};

struct Event {
    enum Kind : uint8_t {
        Ready,    // logged in; `text`: my nick
        Message,  // from, target (a channel, or a nick for a direct one), text
        Notice,
        Action,   // /me
        Join,     // from, target
        Part,     // from, target, text
        Quit,     // from, text
        Nick,     // from, text: the new one
        Topic,    // target, text
        Names,    // target, text: nicks with spaces between
        Mode,     // from, target, text
        NamesEnd, // target
        Channel,  // of the channel list: target, count, text: its topic
        ChannelsEnd,
        Whois,    // text: one thing about `target`
        WhoisEnd, // target
        Server,   // text: for the server's window
        Error,    // text: a sentence of the server's
    } kind;
    std::string from, target, text;
    int count = 0;
    int64_t utc = 0;    // the server's; 0: now
    bool mine = false;  // I sent it (a bouncer's playback, or my own join)
};

class Client {
public:
    explicit Client(Config c) : cfg_(std::move(c)), nick_(cfg_.nick) {}
    void start();                    // the first lines
    void receive(std::string_view raw);
    // What the user typed in `target`: a message, or a command after / or \.
    // Null when sent, else what is wrong as a sentence.
    const char *type(std::string_view target, std::string_view text);

    // An account for my nick: null when asked for, else what is wrong. The answer
    // comes as events: from NickServ (*nickServ), else for the server's window.
    const char *registerAccount(std::string_view email, std::string_view password, bool *nickServ);
    const char *confirmAccount(std::string_view code);

    const std::string &nick() const { return nick_; }
    bool ready() const { return ready_; }
    std::vector<std::string> takeLines();   // to send, without CR LF
    std::vector<Event> takeEvents();

private:
    void send(std::string s);
    void event(Event e) { events_.push_back(std::move(e)); }
    void capDone();
    void identify();
    void say(std::string_view target, std::string_view text, bool action);

    Config cfg_;
    std::string nick_, offered_;
    bool ready_ = false, saslOk_ = false, capOver_ = false;
    bool ownRegister_ = false, confirm_ = false, listMin_ = false;  // what the server, or its NickServ, can
    std::string whois_, ranks_ = "ov";
    std::vector<std::string> lines_;
    std::vector<Event> events_;
};

// What may be shown and logged of a text to `target`: a password to NickServ and
// the like is not (docs/apps/irc.md R1).
std::string masked(std::string_view target, std::string_view text);

int backoffSeconds(int failures);  // 5 s, doubled up to 5 min

}  // namespace hb::irc
