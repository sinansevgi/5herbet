#pragma once

namespace wiring {
// `ssh key` | `ssh USER@HOST[:PORT] COMMAND` | `ssh yes|no|stop`: the login
// proof of docs/apps/ssh.md §11, with the Tab5's key (no passwords here).
void cmdSsh(const char *args);
}
