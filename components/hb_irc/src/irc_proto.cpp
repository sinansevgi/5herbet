// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_irc.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace hb::irc {

// ---- lines ------------------------------------------------------------------------

std::string Line::nick() const { return prefix.substr(0, prefix.find_first_of("!@")); }

const std::string &Line::at(size_t i) const
{
    static const std::string none;
    return i < params.size() ? params[i] : none;
}

std::string Line::tag(std::string_view key) const
{
    std::string_view t = tags;
    while (!t.empty()) {
        const size_t semi = t.find(';');
        const std::string_view one = t.substr(0, semi);
        const size_t eq = one.find('=');
        if (one.substr(0, eq) == key) {
            std::string v;
            if (eq == std::string_view::npos) return v;
            for (size_t i = eq + 1; i < one.size(); ++i) {
                if (one[i] != '\\') {
                    v += one[i];
                    continue;
                }
                if (++i >= one.size()) break;
                v += one[i] == ':' ? ';' : one[i] == 's' ? ' ' : one[i] == 'r' ? '\r' : one[i] == 'n' ? '\n' : one[i];
            }
            return v;
        }
        if (semi == std::string_view::npos) break;
        t.remove_prefix(semi + 1);
    }
    return {};
}

bool parse(std::string_view s, Line *out)
{
    *out = Line();
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    auto word = [&] {
        const size_t end = std::min(s.find(' '), s.size());
        const std::string w(s.substr(0, end));
        s.remove_prefix(end);
        while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
        return w;
    };
    if (!s.empty() && s.front() == '@') out->tags = word().substr(1);
    if (!s.empty() && s.front() == ':') out->prefix = word().substr(1);
    out->command = word();
    for (char &c : out->command)
        if (c >= 'a' && c <= 'z') c -= 32;
    while (!s.empty()) {
        if (s.front() == ':') {
            out->params.emplace_back(s.substr(1));
            break;
        }
        out->params.push_back(word());
    }
    return !out->command.empty();
}

std::string strip(std::string_view t)
{
    std::string o;
    auto digits = [&](size_t i, int most) {
        int n = 0;
        while (n < most && i + (size_t)n < t.size() && t[i + (size_t)n] >= '0' && t[i + (size_t)n] <= '9') ++n;
        return (size_t)n;
    };
    for (size_t i = 0; i < t.size(); ++i) {
        const unsigned char c = (unsigned char)t[i];
        if (c == 3) {  // colour: up to two digits, a comma and two more
            const size_t n = digits(i + 1, 2);
            i += n;
            if (n > 0 && i + 1 < t.size() && t[i + 1] == ',')
                if (const size_t m = digits(i + 2, 2)) i += 1 + m;
        } else if (c == 4) {  // the same in hexadecimal
            size_t n = 0;
            while (n < 6 && i + 1 + n < t.size() && isxdigit((unsigned char)t[i + 1 + n])) ++n;
            if (n == 6) i += 6;
        } else if (c == '\t') {
            o += ' ';
        } else if (c >= ' ' && c != 127) {
            o += (char)c;
        }
    }
    return o;
}

int64_t serverTime(std::string_view v)
{
    int y, mo, d, h, mi, s;
    if (sscanf(std::string(v).c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &s) != 6) return 0;
    if (y < 1990 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || s < 0 || s > 60) return 0;
    y -= mo <= 2;  // days since 1970 of a civil date
    const int64_t era = y / 400;
    const int yoe = y % 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

static char lower(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c == '[' ? '{' : c == ']' ? '}' : c == '\\' ? '|' : c == '~' ? '^' : c;
}

bool sameName(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

bool isChannel(std::string_view n) { return !n.empty() && (n[0] == '#' || n[0] == '&' || n[0] == '+' || n[0] == '!'); }

bool mentions(std::string_view t, std::string_view nick)
{
    if (nick.empty()) return false;
    auto part = [](char c) { return isalnum((unsigned char)c) || (c & 0x80) || c == '_' || c == '-'; };
    for (size_t i = 0; i + nick.size() <= t.size(); ++i)
        if (sameName(t.substr(i, nick.size()), nick) && (i == 0 || !part(t[i - 1])) &&
            (i + nick.size() == t.size() || !part(t[i + nick.size()])))
            return true;
    return false;
}

std::vector<std::string> split(std::string_view target, std::string_view text)
{
    // ":nick!user@host PRIVMSG target :" is added on the way: 100 bytes for the front.
    const size_t used = 100 + 11 + target.size() + 2;
    const size_t most = used < 500 ? 510 - used : 10;
    std::vector<std::string> out;
    while (!text.empty()) {
        size_t n = text.size();
        if (n > most) {
            n = most;
            const size_t space = text.substr(0, most + 1).rfind(' ');
            if (space != std::string_view::npos && space > most / 2) n = space;
            else
                while (n > 1 && (text[n] & 0xC0) == 0x80) --n;
        }
        out.emplace_back(text.substr(0, n));
        text.remove_prefix(n);
        while (!out.empty() && !text.empty() && text.front() == ' ') text.remove_prefix(1);
    }
    return out;
}

static bool among(std::string_view word, std::initializer_list<std::string_view> list)
{
    for (const std::string_view w : list)
        if (sameName(word, w)) return true;
    return false;
}

static std::string firstWord(std::string_view *t)
{
    while (!t->empty() && t->front() == ' ') t->remove_prefix(1);
    const size_t end = std::min(t->find(' '), t->size());
    const std::string w(t->substr(0, end));
    t->remove_prefix(std::min(end + 1, t->size()));
    return w;
}

std::string masked(std::string_view target, std::string_view text)
{
    const std::string_view who = target.substr(0, target.find('@'));
    if (!among(who, {"NickServ", "UserServ", "AuthServ", "Q", "X", "ChanServ", "OperServ"})) return std::string(text);
    std::string_view rest = text;
    const std::string cmd = firstWord(&rest);
    // Only what is known to carry none is kept whole.
    if (rest.empty() || among(cmd, {"HELP", "INFO", "LIST", "OP", "DEOP", "VOICE", "DEVOICE", "INVITE", "UNBAN", "FLAGS", "TOPIC", "STATUS", "ACC"}))
        return std::string(text);
    return cmd + " ****";
}

int backoffSeconds(int failures) { return std::min(300, 5 << std::clamp(failures - 1, 0, 6)); }

static std::string base64(std::string_view in)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t v = 0;
        for (size_t j = 0; j < 3; ++j) v = v << 8 | (i + j < in.size() ? (uint8_t)in[i + j] : 0);
        for (size_t j = 0; j < 4; ++j) o += i + j > in.size() ? '=' : k[v >> (18 - 6 * j) & 63];
    }
    return o;
}

// ---- one server ---------------------------------------------------------------------

void Client::send(std::string s)
{
    // One call, one line: a pasted line break must not become a command.
    std::replace_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n' || c == 0; }, ' ');
    if (s.size() > 510) s.resize(510);
    lines_.push_back(std::move(s));
}

std::vector<std::string> Client::takeLines()
{
    std::vector<std::string> l;
    l.swap(lines_);
    return l;
}
std::vector<Event> Client::takeEvents()
{
    std::vector<Event> e;
    e.swap(events_);
    return e;
}

void Client::start()
{
    send("CAP LS 302");
    if (!cfg_.serverPassword.empty()) send("PASS " + cfg_.serverPassword);
    send("NICK " + nick_);
    send("USER " + cfg_.nick + " 0 * :" + (cfg_.realName.empty() ? cfg_.nick : cfg_.realName));
}

void Client::capDone()
{
    if (!capOver_) send("CAP END");
    capOver_ = true;
}

static bool offers(std::string_view list, std::string_view cap)
{
    while (!list.empty()) {
        const size_t end = std::min(list.find(' '), list.size());
        std::string_view one = list.substr(0, end);
        if (one.substr(0, one.find('=')) == cap) return true;
        list.remove_prefix(std::min(end + 1, list.size()));
    }
    return false;
}

void Client::receive(std::string_view raw)
{
    Line l;
    if (!parse(raw, &l)) return;
    const std::string &c = l.command;
    const std::string from = l.nick();
    Event e{};
    e.from = from;
    e.utc = serverTime(l.tag("time"));
    e.mine = sameName(from, nick_);

    if (c == "PING") return send("PONG :" + l.at(0));
    if (c == "CAP") {
        const std::string &sub = l.at(1);
        if (sub == "LS") {
            const bool more = l.at(2) == "*";
            offered_ += " " + l.at(more ? 3 : 2);
            if (more) return;
            std::string want;
            for (const char *cap : {"server-time", "message-tags", "away-notify", "draft/account-registration"})
                if (offers(offered_, cap)) want += std::string(want.empty() ? "" : " ") + cap;
            if (!cfg_.saslUser.empty() && offers(offered_, "sasl")) want += std::string(want.empty() ? "" : " ") + "sasl";
            if (want.empty()) capDone();
            else send("CAP REQ :" + want);
        } else if (sub == "ACK") {
            ownRegister_ |= offers(l.at(2), "draft/account-registration");
            if (offers(l.at(2), "sasl") && !cfg_.saslUser.empty()) send("AUTHENTICATE PLAIN");
            else capDone();
        } else if (sub == "NAK") {
            capDone();
        }
        return;
    }
    if (c == "AUTHENTICATE" && l.at(0) == "+") {
        std::string b = base64(std::string(1, '\0') + cfg_.saslUser + std::string(1, '\0') + cfg_.saslPassword);
        for (size_t i = 0; i < b.size(); i += 400) send("AUTHENTICATE " + b.substr(i, 400));
        if (b.size() % 400 == 0) send("AUTHENTICATE +");
        return;
    }
    if (c == "903") {
        saslOk_ = true;
        return capDone();
    }
    if (c == "902" || c == "904" || c == "905" || c == "906" || c == "908") {
        e.kind = Event::Error;
        e.text = "The user name or password was not accepted";
        event(e);
        return capDone();
    }
    if (c == "001") {
        nick_ = l.at(0);
        ready_ = true;
        if (!cfg_.saslPassword.empty() && !saslOk_) send("PRIVMSG NickServ :IDENTIFY " + cfg_.saslUser + " " + cfg_.saslPassword);
        for (const std::string &ch : cfg_.channels) send("JOIN " + ch);
        e.kind = Event::Ready;
        e.text = nick_;
        event(e);
        e.kind = Event::Server;
        e.text = strip(l.at(1));
        return event(e);
    }
    if (c == "005") {
        for (size_t i = 1; i < l.params.size(); ++i) {
            const std::string &p = l.params[i];
            if (p.compare(0, 6, "ELIST=") == 0) listMin_ = p.find_first_of("Uu", 6) != std::string::npos;
            if (p.compare(0, 8, "PREFIX=(") == 0) ranks_ = p.substr(8, p.find(')') - 8);
        }
        return;
    }
    if (c == "433" && !ready_) {  // the nick is taken
        nick_ += "_";
        return send("NICK " + nick_);
    }
    if (c == "PRIVMSG" || c == "NOTICE") {
        std::string t = l.at(1);
        // The server's own words, not a person's.
        if (c == "NOTICE" && (from.empty() || (l.prefix.find('!') == std::string::npos && from.find('.') != std::string::npos) || !ready_)) {
            e.kind = Event::Server;
            e.text = strip(t);
            return event(e);
        }
        e.kind = c == "NOTICE" ? Event::Notice : Event::Message;
        if (t.size() > 1 && t[0] == 1) {
            if (t.compare(0, 8, "\1ACTION ") != 0) return;  // a client's question, not a person's
            t = t.substr(8, t.back() == 1 ? t.size() - 9 : std::string::npos);
            e.kind = Event::Action;
        }
        // A direct message belongs to the conversation with the other one.
        e.target = isChannel(l.at(0)) ? l.at(0) : e.mine ? l.at(0) : from;
        e.text = strip(t);
        if (e.mine) e.text = masked(e.target, e.text);
        if (sameName(from, "NickServ") && e.text.find("CONFIRM") != std::string::npos) confirm_ = true;
        return event(e);
    }
    if (c == "JOIN") e.kind = Event::Join, e.target = l.at(0);
    else if (c == "PART") e.kind = Event::Part, e.target = l.at(0), e.text = strip(l.at(1));
    else if (c == "KICK") {
        e.kind = Event::Part;
        e.from = l.at(1);
        e.mine = sameName(e.from, nick_);
        e.target = l.at(0);
        e.text = "kicked by " + from + (l.at(2).empty() ? "" : ": " + strip(l.at(2)));
    } else if (c == "QUIT") e.kind = Event::Quit, e.text = strip(l.at(0));
    else if (c == "NICK") {
        e.kind = Event::Nick;
        e.text = l.at(0);
        if (e.mine) nick_ = l.at(0);
    } else if (c == "TOPIC") e.kind = Event::Topic, e.target = l.at(0), e.text = strip(l.at(1));
    else if (c == "332") e.kind = Event::Topic, e.from.clear(), e.target = l.at(1), e.text = strip(l.at(2));
    else if (c == "353") e.kind = Event::Names, e.from.clear(), e.target = l.at(2), e.text = l.at(3);
    else if (c == "366") e.kind = Event::NamesEnd, e.from.clear(), e.target = l.at(1);
    else if (c == "MODE") {
        e.kind = Event::Mode;
        e.target = l.at(0);
        for (size_t i = 1; i < l.params.size(); ++i) e.text += (i > 1 ? " " : "") + l.params[i];
        // Somebody's rank changed: the names tell whose, whatever modes this server has.
        if (isChannel(e.target) && l.at(1).find_first_of(ranks_) != std::string::npos) send("NAMES " + e.target);
    } else if (c == "322") {
        e.kind = Event::Channel;
        e.target = l.at(1);
        e.count = atoi(l.at(2).c_str());
        e.text = strip(l.at(3));
        if (!isChannel(e.target)) return;
    } else if (c == "323") e.kind = Event::ChannelsEnd;
    else if (c == "321" || c == "333" || c == "324" || c == "329" || c == "376" || c == "422") return;
    else if (c == "263") {  // asked too often: a list asked for does not come
        e.kind = Event::Error;
        e.text = strip(l.params.empty() ? c : l.params.back());
        event(e);
        e.kind = Event::ChannelsEnd;
        e.text.clear();
    } else if (!whois_.empty() && sameName(l.at(1), whois_) &&
               among(c, {"301", "307", "311", "312", "313", "317", "318", "319", "320", "330", "335", "338", "378", "671"})) {
        e.kind = c == "318" ? Event::WhoisEnd : Event::Whois;
        e.from.clear();
        e.target = l.at(1);
        const std::string last = strip(l.params.back());
        if (c == "318") whois_.clear();
        else if (c == "301") e.text = "Away: " + last;
        else if (c == "311") e.text = last + "  (" + l.at(2) + "@" + l.at(3) + ")";
        else if (c == "312") e.text = "On " + l.at(2);
        else if (c == "317") e.text = "Quiet for " + std::to_string(atoi(l.at(2).c_str()) / 60) + " min";
        else if (c == "319") e.text = "In " + last;
        else if (c == "330") e.text = "Logged in as " + l.at(2);
        else e.text = last;
    } else if (c == "REGISTER" || c == "VERIFY" || c == "FAIL" || c == "WARN" || c == "NOTE") {
        e.kind = c == "FAIL" ? Event::Error : Event::Server;
        e.text = l.params.empty() ? c : strip(l.params.back());
    } else if (c == "ERROR") e.kind = Event::Error, e.text = strip(l.at(0));
    else if (c.size() == 3 && (c[0] == '4' || c[0] == '5')) {
        e.kind = Event::Error;
        e.target = l.params.size() > 2 ? l.at(1) : "";
        e.text = l.params.empty() ? c : strip(l.params.back());
    } else if (c.size() == 3 && c[0] >= '0' && c[0] <= '9') {  // the message of the day, counts...
        e.kind = Event::Server;
        for (size_t i = 1; i < l.params.size(); ++i) e.text += (i > 1 ? " " : "") + strip(l.params[i]);
        if (c == "372" && e.text.compare(0, 2, "- ") == 0) e.text.erase(0, 2);
    } else return;
    event(e);
}

void Client::say(std::string_view target, std::string_view text, bool action)
{
    for (const std::string &p : split(target, text)) {
        send("PRIVMSG " + std::string(target) + " :" + (action ? "\1ACTION " + p + "\1" : p));
        Event e{};
        e.kind = action ? Event::Action : Event::Message;
        e.from = nick_;
        e.target = target;
        e.text = masked(target, p);
        e.mine = true;
        event(e);
    }
}

const char *Client::registerAccount(std::string_view email, std::string_view password, bool *nickServ)
{
    if (!ready_) return "Not connected";
    if (password.size() < 5 || password.find(' ') != std::string_view::npos) return "The password needs 5 letters or more, and no spaces";
    if (email.find('@') == std::string_view::npos || email.find(' ') != std::string_view::npos) return "That is not an email address";
    *nickServ = !ownRegister_;
    if (ownRegister_) send("REGISTER * " + std::string(email) + " :" + std::string(password));
    else say("NickServ", "REGISTER " + std::string(password) + " " + std::string(email), false);
    return nullptr;
}

const char *Client::confirmAccount(std::string_view code)
{
    if (!ready_) return "Not connected";
    if (code.empty() || code.find(' ') != std::string_view::npos) return "The code is one word";
    const std::string k(code);
    if (ownRegister_) send("VERIFY " + nick_ + " " + k);
    else say("NickServ", confirm_ ? "CONFIRM " + k : "VERIFY REGISTER " + nick_ + " " + k, false);
    return nullptr;
}

const char *Client::type(std::string_view target, std::string_view t)
{
    if (!ready_) return "Not connected";
    if (t.empty()) return "Nothing to send";
    if (t[0] != '/' && t[0] != '\\') {
        if (target.empty()) return "Choose a channel or a person first";
        say(target, t, false);
        return nullptr;
    }
    t.remove_prefix(1);
    auto word = [&] {
        const size_t end = std::min(t.find(' '), t.size());
        const std::string w(t.substr(0, end));
        t.remove_prefix(std::min(end + 1, t.size()));
        return w;
    };
    std::string cmd = word();
    for (char &c : cmd) c = (char)tolower((unsigned char)c);
    if (cmd == "join" || cmd == "j") {
        std::string ch = word();
        if (ch.empty()) return "Join which channel?";
        if (!isChannel(ch)) ch = "#" + ch;
        send("JOIN " + ch + (t.empty() ? "" : " " + std::string(t)));
    } else if (cmd == "part") {
        const std::string ch = isChannel(t) ? word() : std::string(target);
        if (!isChannel(ch)) return "Leave which channel?";
        send("PART " + ch + (t.empty() ? "" : " :" + std::string(t)));
    } else if (cmd == "msg" || cmd == "query") {
        const std::string to = word();
        if (to.empty() || (cmd == "msg" && t.empty())) return "To whom, and what?";
        if (!t.empty()) say(to, t, false);
    } else if (cmd == "me") {
        if (t.empty() || target.empty()) return "/me needs some words";
        say(target, t, true);
    } else if (cmd == "nick") {
        const std::string n = word();
        if (n.empty()) return "Which nick?";
        send("NICK " + n);
    } else if (cmd == "topic") {
        if (!isChannel(target)) return "Only a channel has a topic";
        send("TOPIC " + std::string(target) + (t.empty() ? "" : " :" + std::string(t)));
    } else if (cmd == "names") {
        if (!isChannel(target)) return "Only a channel has a list of people";
        send("NAMES " + std::string(target));
    } else if (cmd == "list") {
        send("LIST" + (!t.empty() ? " " + std::string(t) : listMin_ ? " >4" : ""));
    } else if (cmd == "whois") {
        const std::string n = word();
        if (n.empty()) return "Who?";
        whois_ = n;
        send("WHOIS " + n);
    } else if (cmd == "away") {
        send("AWAY" + (t.empty() ? std::string() : " :" + std::string(t)));
    } else if (cmd == "notice") {
        const std::string to = word();
        if (to.empty() || t.empty()) return "To whom, and what?";
        send("NOTICE " + to + " :" + std::string(t));
    } else if (cmd == "ns" || cmd == "cs") {
        if (t.empty()) return "Tell it what? /ns help";
        say(cmd == "ns" ? "NickServ" : "ChanServ", t, false);
    } else if (cmd == "invite") {
        const std::string n = word();
        const std::string ch = t.empty() ? std::string(target) : std::string(t);
        if (n.empty() || !isChannel(ch)) return "Invite whom?";
        send("INVITE " + n + " " + ch);
    } else if (cmd == "kick" || cmd == "op" || cmd == "deop" || cmd == "voice" || cmd == "devoice" || cmd == "ban") {
        if (!isChannel(target)) return "That is for a channel";
        const std::string n = word();
        if (n.empty()) return "Whom?";
        const std::string ch(target);
        if (cmd == "kick") send("KICK " + ch + " " + n + (t.empty() ? "" : " :" + std::string(t)));
        else if (cmd == "ban") send("MODE " + ch + " +b " + (n.find_first_of("!@*") == std::string::npos ? n + "!*@*" : n));
        else send("MODE " + ch + (cmd[0] == 'd' ? " -" : " +") + (cmd.find("voice") != std::string::npos ? "v " : "o ") + n);
    } else if (cmd == "mode") {
        const bool named = !t.empty() && t[0] != '+' && t[0] != '-';
        if (t.empty() || (!named && !isChannel(target))) return "Which mode, of what?";
        send("MODE " + (named ? std::string() : std::string(target) + " ") + std::string(t));
    } else if (cmd == "raw" || cmd == "quote") {
        if (t.empty()) return "Send what?";
        send(std::string(t));
    } else if (cmd == "quit") {
        send("QUIT" + (t.empty() ? std::string() : " :" + std::string(t)));
    } else {
        return "That command is not known here";
    }
    return nullptr;
}

}  // namespace hb::irc
