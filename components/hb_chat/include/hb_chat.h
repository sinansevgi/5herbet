#pragma once

// Conversations of Mesh and IRC (docs/apps/mesh.md §2, R4, R7, R11). Pure.

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "hb_json.h"

namespace hb::chat {

using Str = hb::json::Vec<char>;  // in PSRAM, not terminated

enum class State : uint8_t { Got, Sending, Sent, Delivered, Failed };
constexpr int kKept = 500;          // messages per conversation
constexpr int64_t kAckWaitS = 60;   // R4

struct Message {
    int64_t utc = 0;
    uint32_t id = 0;     // the mesh packet's
    State state = State::Got;
    bool mine = false, highlight = false, action = false;
    char from[40] = "";
    Str text;
    std::string_view view() const { return {text.data(), text.size()}; }
};

enum class Kind : uint8_t { Channel, Direct, Console };  // Console: an IRC server's own window

struct Conversation {
    char network[24] = "";  // "Mesh", or the IRC server's name
    char name[64] = "";
    Kind kind = Kind::Channel;
    uint32_t address = 0;   // mesh: the channel's index or the node's number
    int unread = 0;
    bool highlight = false; // one of the unread is for me
    hb::json::Vec<Message> messages;
};

class Book {
public:
    int size() const { return (int)all_.size(); }
    Conversation &at(int i) { return all_[(size_t)i]; }
    const Conversation &at(int i) const { return all_[(size_t)i]; }

    int find(std::string_view network, std::string_view name) const;  // -1; any case
    int findAddress(std::string_view network, Kind kind, uint32_t address) const;
    int open(std::string_view network, std::string_view name, Kind kind, uint32_t address);  // found or made
    void remove(int i);

    // `seen`: it is on the screen now. True when the user should be told (R7).
    bool add(int i, Message m, bool seen);
    void read(int i);
    // R4: the answer about packet `id`. False when no message of ours has it.
    bool delivered(uint32_t id, bool ok);
    // A message to a channel is only ever "sent".
    int expire(int64_t now);  // how many gave up waiting

    int unread() const;             // over all conversations
    int nextUnread(int from) const; // highlights first; -1 none

private:
    hb::json::Vec<Conversation> all_;
};

Message make(std::string_view from, std::string_view text, int64_t utc);

// "2026-12-21 14:02 <Ayşe> At the harbour" (R9; `stamp` is local, 16 letters).
size_t logLine(const Message &m, const char *stamp, char *out, size_t n);
// Back again: false for a line that is not one. `stamp` gets 16 letters and a 0.
bool parseLog(std::string_view line, char *stamp, Message *out);
// A conversation's name as a file name.
void fileName(std::string_view name, char *out, size_t n);

struct Near {
    int node = 0;        // the caller's index
    double metres = -1;  // -1: no position
    double bearing = 0;
    int64_t heard = 0;
};
void orderNear(Near *list, size_t n);  // nearest first; without a position last, latest heard first

}  // namespace hb::chat
