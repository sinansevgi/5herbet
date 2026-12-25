#pragma once

// The connections to the IRC servers (docs/apps/irc.md R7). One
// worker for all of them, alive while a server is switched on. Callers never
// wait for the network. Any task.

#include "hb_irc.h"

namespace hb::irc {

constexpr int kMaxServers = 4;

struct Server {  // as saved (NVS irc_servers)
    char name[24] = "";
    char host[64] = "";
    int32_t port = 6697;
    bool tls = true;
    bool on = true;
    char nick[32] = "";
    char user[48] = "";      // SASL; empty: none
    char password[64] = "";
    char channels[160] = "";  // "#a #b"
};

enum class Phase : uint8_t { Off, Waiting, Connecting, Up, Retry };
struct LinkStatus {
    Phase phase = Phase::Off;
    char nick[32] = "";
    char said[120] = "";  // why it is not up, as a sentence
};

// The whole list. A server that differs in more than its channels reconnects.
void setServers(const Server *list, int n);
void reconnect(int server);  // also after a /quit, which lasts until then
LinkStatus linkStatus(int server);
bool next(int *server, Event *out);  // the oldest event not yet taken
// What the user typed in `target`; null when sent, else what is wrong.
const char *type(int server, std::string_view target, std::string_view text);
// As hb::irc::Client's; refused without TLS (docs/apps/irc.md R2).
const char *registerAccount(int server, std::string_view email, std::string_view password, bool *nickServ);
const char *confirmAccount(int server, std::string_view code);
// A login changed for the next connection only: this one goes on.
void keepLogin(int server, const Server &now);

}  // namespace hb::irc
