// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_irc_lists.h"

#include <algorithm>
#include <cstring>

#include "hb_irc.h"

namespace hb::irc {

namespace {

constexpr std::string_view kRanks = "~&!@%+";  // highest first

int rankOf(char c)
{
    const size_t i = kRanks.find(c);
    return i == std::string_view::npos ? (int)kRanks.size() : (int)i;
}

char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

int compare(std::string_view a, std::string_view b)
{
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (low(a[i]) != low(b[i])) return (unsigned char)low(a[i]) < (unsigned char)low(b[i]) ? -1 : 1;
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

bool before(const Person &a, const Person &b)
{
    if (rankOf(a.rank) != rankOf(b.rank)) return rankOf(a.rank) < rankOf(b.rank);
    return compare(a.nick, b.nick) < 0;
}

template <size_t N>
void put(char (&to)[N], std::string_view s)  // never cut inside a letter
{
    size_t len = std::min(s.size(), N - 1);
    if (len < s.size())
        while (len > 0 && (s[len] & 0xC0) == 0x80) --len;
    memcpy(to, s.data(), len);
    to[len] = 0;
}

Person person(std::string_view s)
{
    Person p;
    size_t n = 0;
    while (n < s.size() && kRanks.find(s[n]) != std::string_view::npos) ++n;
    if (n > 0) p.rank = s[0];
    put(p.nick, s.substr(n));
    return p;
}

bool holds(std::string_view text, std::string_view part)
{
    return std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b) { return low(a) == low(b); }) != text.end();
}

}  // namespace

void People::names(std::string_view t)
{
    while (!t.empty()) {
        const size_t end = std::min(t.find(' '), t.size());
        if (const Person p = person(t.substr(0, end)); p.nick[0] != 0) coming_.push_back(p);
        t.remove_prefix(std::min(end + 1, t.size()));
    }
}

void People::namesEnd()
{
    std::sort(coming_.begin(), coming_.end(), before);
    all_.swap(coming_);
    hb::json::Vec<Person>().swap(coming_);
}

void People::clear()
{
    hb::json::Vec<Person>().swap(all_);
    hb::json::Vec<Person>().swap(coming_);
}

int People::find(std::string_view nick) const
{
    char n[sizeof Person::nick];
    put(n, nick);
    for (int i = 0; i < size(); ++i)
        if (sameName(at(i).nick, n)) return i;
    return -1;
}

void People::insert(Person p) { all_.insert(std::upper_bound(all_.begin(), all_.end(), p, before), p); }

bool People::add(std::string_view nick)
{
    if (nick.empty() || has(nick)) return false;
    Person p;
    put(p.nick, nick);
    insert(p);
    return true;
}

bool People::remove(std::string_view nick)
{
    const int i = find(nick);
    if (i >= 0) all_.erase(all_.begin() + i);
    return i >= 0;
}

bool People::rename(std::string_view from, std::string_view to)
{
    const int i = find(from);
    if (i < 0) return false;
    Person p = at(i);
    put(p.nick, to);
    all_.erase(all_.begin() + i);
    insert(p);
    return true;
}

std::string People::complete(std::string_view start, std::string_view after) const
{
    const Person *first = nullptr, *next = nullptr;
    for (const Person &p : all_) {
        const std::string_view n = p.nick;
        if (n.size() < start.size() || !sameName(n.substr(0, start.size()), start)) continue;
        if (first == nullptr || compare(n, first->nick) < 0) first = &p;
        if (!after.empty() && compare(n, after) > 0 && (next == nullptr || compare(n, next->nick) < 0)) next = &p;
    }
    return next ? next->nick : first ? first->nick : "";
}

void Channels::clear()
{
    hb::json::Vec<Listed>().swap(all_);
    hb::json::Vec<uint16_t>().swap(shown_);
}

bool Channels::add(std::string_view name, int people, std::string_view topic)
{
    if (all() >= kMost) return false;
    Listed l;
    l.people = people;
    put(l.name, name);
    if (name.size() >= sizeof l.name) return true;  // cut, it could not be joined
    put(l.topic, topic);
    all_.push_back(l);
    return true;
}

void Channels::filter(std::string_view text)
{
    shown_.clear();
    for (size_t i = 0; i < all_.size(); ++i)
        if (text.empty() || holds(all_[i].name, text) || holds(all_[i].topic, text)) shown_.push_back((uint16_t)i);
    std::sort(shown_.begin(), shown_.end(), [this](uint16_t a, uint16_t b) {
        if (all_[a].people != all_[b].people) return all_[a].people > all_[b].people;
        return compare(all_[a].name, all_[b].name) < 0;
    });
}

}  // namespace hb::irc
