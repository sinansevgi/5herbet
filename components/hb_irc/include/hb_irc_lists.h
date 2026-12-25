#pragma once

// The people of a channel and a server's channel list (docs/apps/irc.md R6,
// R8). Pure; in PSRAM: a channel has thousands of people.

#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::irc {

struct Person {
    char rank = ' ';  // '@', '+'...; ' ': none
    char nick[32] = "";
};

class People {  // by rank, then name
public:
    void names(std::string_view text);  // "@ann +bob cem", gathered until...
    void namesEnd();                    // ...they replace the list
    bool add(std::string_view nick);    // false: was there
    bool remove(std::string_view nick);
    bool rename(std::string_view from, std::string_view to);
    bool has(std::string_view nick) const { return find(nick) >= 0; }
    void clear();
    int size() const { return (int)all_.size(); }
    const Person &at(int i) const { return all_[(size_t)i]; }
    // The nick starting with `start` that follows `after` by name, round again
    // from the first; empty: none.
    std::string complete(std::string_view start, std::string_view after) const;

private:
    int find(std::string_view nick) const;
    void insert(Person p);
    hb::json::Vec<Person> all_, coming_;
};

struct Listed {
    int people = 0;
    char name[52] = "";
    char topic[124] = "";
};

class Channels {
public:
    static constexpr int kMost = 5000;
    void clear();
    bool add(std::string_view name, int people, std::string_view topic);  // false: full
    void filter(std::string_view text);  // in the name or topic, any case; most people first
    int all() const { return (int)all_.size(); }
    int size() const { return (int)shown_.size(); }
    const Listed &at(int i) const { return all_[shown_[(size_t)i]]; }

private:
    hb::json::Vec<Listed> all_;
    hb::json::Vec<uint16_t> shown_;
};

}  // namespace hb::irc
