// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_chat.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace hb::chat {

static bool same(std::string_view a, std::string_view b)
{
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return low(x) == low(y); });
}

// Cut to fit, never inside a letter.
static void copy(char *to, size_t n, std::string_view s)
{
    size_t len = std::min(s.size(), n - 1);
    if (len < s.size())
        while (len > 0 && (s[len] & 0xC0) == 0x80) --len;
    memcpy(to, s.data(), len);
    to[len] = 0;
}

int Book::find(std::string_view network, std::string_view name) const
{
    for (int i = 0; i < size(); ++i)
        if (same(at(i).network, network) && same(at(i).name, name)) return i;
    return -1;
}

int Book::findAddress(std::string_view network, Kind kind, uint32_t address) const
{
    for (int i = 0; i < size(); ++i)
        if (at(i).kind == kind && at(i).address == address && same(at(i).network, network)) return i;
    return -1;
}

int Book::open(std::string_view network, std::string_view name, Kind kind, uint32_t address)
{
    if (const int i = find(network, name); i >= 0 && at(i).kind == kind && at(i).address == address) return i;
    Conversation c;
    copy(c.network, sizeof c.network, network);
    copy(c.name, sizeof c.name, name);
    c.kind = kind;
    c.address = address;
    all_.push_back(std::move(c));
    return size() - 1;
}

void Book::remove(int i) { all_.erase(all_.begin() + i); }

bool Book::add(int i, Message m, bool seen)
{
    Conversation &c = at(i);
    const bool tell = !m.mine && !seen;
    if (tell) {
        ++c.unread;
        c.highlight |= m.highlight || c.kind == Kind::Direct;
    }
    // Fifty go at once, so that a busy channel does not move 500 for each line.
    if ((int)c.messages.size() >= kKept) c.messages.erase(c.messages.begin(), c.messages.begin() + 50);
    // By time: a bouncer or the mesh may bring an older one late.
    auto at = c.messages.end();
    while (at != c.messages.begin() && std::prev(at)->utc > m.utc) --at;
    const bool forMe = m.highlight || c.kind == Kind::Direct;
    c.messages.insert(at, std::move(m));
    return tell && forMe;
}

void Book::read(int i)
{
    at(i).unread = 0;
    at(i).highlight = false;
}

bool Book::delivered(uint32_t id, bool ok)
{
    if (id == 0) return false;
    for (Conversation &c : all_)
        for (auto m = c.messages.rbegin(); m != c.messages.rend(); ++m)
            if (m->mine && m->id == id) {
                // A late "nobody answered" does not undo an arrival.
                if (m->state != State::Delivered) m->state = !ok ? State::Failed : c.kind == Kind::Direct ? State::Delivered : State::Sent;
                return true;
            }
    return false;
}

int Book::expire(int64_t now)
{
    int n = 0;
    for (Conversation &c : all_)
        for (auto m = c.messages.rbegin(); m != c.messages.rend(); ++m)
            if (m->state == State::Sending && now - m->utc >= kAckWaitS) {
                m->state = c.kind == Kind::Direct ? State::Failed : State::Sent;
                ++n;
            }
    return n;
}

int Book::unread() const
{
    int n = 0;
    for (const Conversation &c : all_) n += c.unread;
    return n;
}

int Book::nextUnread(int from) const
{
    for (const bool wanted : {true, false})
        for (int k = 1; k <= size(); ++k) {
            const int i = (from + k + size()) % size();
            if (at(i).unread > 0 && at(i).highlight == wanted) return i;
        }
    return -1;
}

Message make(std::string_view from, std::string_view text, int64_t utc)
{
    Message m;
    m.utc = utc;
    copy(m.from, sizeof m.from, from);
    m.text.assign(text.begin(), text.end());
    return m;
}

size_t logLine(const Message &m, const char *stamp, char *out, size_t n)
{
    const std::string_view t = m.view();
    const int len = snprintf(out, n, m.action ? "%s * %s %.*s\n" : "%s <%s> %.*s\n", stamp, m.from, (int)t.size(), t.data());
    if (len <= 0 || (size_t)len >= n) return 0;
    std::replace(out, out + len - 1, '\n', ' ');  // a message is one line
    return (size_t)len;
}

bool parseLog(std::string_view l, char *stamp, Message *out)
{
    while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.remove_suffix(1);
    static const char shape[] = "dddd-dd-dd dd:dd ";
    if (l.size() < sizeof shape + 2) return false;
    for (size_t i = 0; i + 1 < sizeof shape; ++i)
        if (shape[i] == 'd' ? l[i] < '0' || l[i] > '9' : l[i] != shape[i]) return false;
    memcpy(stamp, l.data(), 16);
    stamp[16] = 0;
    l.remove_prefix(17);
    const bool action = l.substr(0, 2) == "* ";
    if (!action && l[0] != '<') return false;
    l.remove_prefix(action ? 2 : 1);
    const size_t end = l.find(action ? " " : "> ");
    if (end == std::string_view::npos || end == 0) return false;
    *out = make(l.substr(0, end), l.substr(end + (action ? 1 : 2)), 0);
    out->action = action;
    return true;
}

void fileName(std::string_view name, char *out, size_t n)
{
    copy(out, n, name);
    for (char *p = out; *p; ++p)
        if ((unsigned char)*p < ' ' || strchr("\\/:*?\"<>|", *p) != nullptr) *p = '_';
    for (size_t len = strlen(out); len > 0 && (out[len - 1] == '.' || out[len - 1] == ' ');) out[--len] = 0;
    if (out[0] == 0 || out[0] == '.') snprintf(out, n, "unnamed");
}

void orderNear(Near *l, size_t n)
{
    std::stable_sort(l, l + n, [](const Near &a, const Near &b) {
        if ((a.metres < 0) != (b.metres < 0)) return b.metres < 0;
        return a.metres < 0 ? a.heard > b.heard : a.metres < b.metres;
    });
}

}  // namespace hb::chat
