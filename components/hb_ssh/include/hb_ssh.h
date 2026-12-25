#pragma once

// hb_ssh — one SSH session (docs/apps/ssh.md). A worker task lives while there
// is a session; the UI asks, reads what arrived and reads the state.

#include <cstddef>
#include <cstdint>

#include "hb_ssh_hosts.h"

namespace hb::ssh {

enum class Phase : uint8_t {
    Idle,
    Connecting,
    AskHostKey,   // not seen before: trust(), with status().fingerprint
    AskPassword,  // password()
    Open,
    Closed,       // over; status().said says why
};

struct Status {
    Phase phase = Phase::Idle;
    char said[160] = "";
    char fingerprint[64] = "";  // the host's key, once known
    bool keyChanged = false;    // refused: it is not the one trusted before
    uint32_t openMs = 0;        // how long it has been open
    uint32_t received = 0, sent = 0;
};
Status status();

// Starts a session. `key`: the Tab5's private key (makeKey()), or null.
// `command`: runs that and ends, instead of a shell. False when one runs.
bool connect(const Host &host, const char *key, int cols, int rows, const char *command = nullptr);
void trust(bool yes);
void password(const char *text);  // null: give up
void disconnect();

size_t read(char *buf, size_t n);         // what the host sent; 0 = nothing new
size_t write(const char *buf, size_t n);  // to the host; less than n when it is behind
void resize(int cols, int rows);

// A new ed25519 key pair: the private half in OpenSSH form (kept in NVS, never
// on the card: D3), the public half as an authorized_keys line. Slow enough
// (~0.1 s) not to be called on the UI task... it is called once.
bool makeKey(char *priv, size_t privLen, char *pub, size_t pubLen);

}  // namespace hb::ssh
