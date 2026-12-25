# SSH — spec (M12)

A terminal to the user's own machines over the home network: a list of
saved hosts, Enter to log in, a VT100 screen. Takes the place of the
serial-terminal Comms (DECISIONS 2026-12-21 "Comms becomes Messages and
SSH").

| | |
| :--- | :--- |
| **Status** | Built (2026-12-24) — ran on hardware against the user's server (OpenSSH 9.9, by key and by password). Not yet: a wrong password, a changed host key, an access point or host that vanishes mid-session, the on-screen keyboard (§12). §9: the recommended answers |
| **Code** | `components/hb_app_ssh/` (in Extras); `components/hb_ssh/`: the session, a worker |
| **Logic (pure, host-tested)** | `hb_term` `hb_term.h` (screen model, VT100 / ANSI subset, scrollback), `hb_term_keys.h` (keys → bytes), `hb_ssh_hosts.h` (host list, known-host fingerprints) |
| **Tests** | `tests/test_term.cpp`, `tests/test_ssh_hosts.cpp` |
| **Decisions** | PROJECT.md §6.8 ("SSH … verify it negotiates with a modern OpenSSH before building UI around it") |

## 1. Purpose

Check on and fix the machines at home — the FreshRSS server, a Raspberry
Pi, the router — from the Tab5's keyboard: `htop`, `systemctl status`, a
log, editing a config in `nano` or `vi`. It serves *thinking* (tinkering)
and *commitments* (keeping one's own services running).

It deliberately does **not**: forward ports, copy files (no SCP / SFTP in
v1), keep sessions alive across a sleep (D5), run more than one session at a
time (D4), or emulate xterm in full (no mouse, no 256-colour).

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Screen model: cursor, wrap, scrolling region, CSI moves / erase / SGR (bold, reverse, underline, 8 colours mapped to theme roles), alternate screen (`?1049`) for `vi` / `htop`, scrollback 2000 lines, UTF-8 | `hb_term` (a shared pure lib) | yes |
| Keys → bytes: letters, `Ctrl+letter` → control codes, arrows (normal / application mode), Tab, Esc, Backspace (DEL) | `hb_term_keys.h` | yes |
| Hosts: name, address, port, user, auth (key / password), the host key fingerprint seen first (trust on first use) | `hb_ssh_hosts.h` | yes |
| SSH transport and channel (key exchange, ed25519 / RSA host keys, chacha20-poly1305 / aes-gcm, a PTY of the screen's size) | the library of D1, on mbedTLS | platform |
| The session worker (socket reads, the library, a PSRAM ring both ways) | `hb_app_ssh` worker, exists only while connected | platform |
| The terminal view, host list, dialogs | `hb_app_ssh` | UI |

The UI drains the ring on its timer, feeds `hb_term`, redraws changed rows
only; nothing on the UI task touches the socket (AGENTS §5).

## 3. Views

**Hosts** (no session):

```
┌────────────────────────────────────────────────────────────────────────┐
│ freshrss     admin@192.168.1.10         key  · last 21 Dec 14:02       │
│ pi           pi@raspberrypi.local       password                       │
│ router       admin@192.168.1.1:2222    password                       │
└────────────────────────────────────────────────────────────────────────┘
```

Empty state: "Ctrl+N adds a host — name, address, user".

**Terminal** (a session): 80 × 24 in the shell's mono face (`hb::theme::mono`, D6),
colours from theme roles, the cursor a block in `SelectionBg`. Status line:
host, size, "connected 12 min", bytes. Toolbar: **Hosts**, **Disconnect**,
**Paste**, **Keys** (a touch strip: Esc, Tab, Ctrl, arrows, `|`, `/`, `~`).

## 4. Keys and touch

In a session **every key goes to the host**, `Ctrl+letter` included
(`Ctrl+C` interrupts, `Ctrl+D` logs out). The app's own commands are on
`Alt`; the global keys stay global.

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| Host | Connect to the focused host | `Enter` (Hosts) |
| Host | New / edit / delete a host | `Ctrl+N` / `Ctrl+E` / `Del` (Hosts) |
| Session | Disconnect | `Alt+W` |
| Session | Back to Hosts (the session stays, D4) | `Alt+O` |
| Session | Paste the shared clipboard | `Alt+V` |
| View | Scroll back / forward | `Alt+Up` / `Alt+Down` — `Ctrl+Up/Down` go to the host |
| View | Text bigger / smaller | `Ctrl++` / `Ctrl+-` |

`Alt+H` stays the global shortcut list. The final keys are checked against
SHORTCUTS.md when built. Symbols that need Sym (`| / ~ : " = < >`) are on
the touch Keys strip as well. Without a Tab5 Keyboard, the on-screen
keyboard with that strip above it.

## 5. Dialogs

- **Host**: name, address, port (22), user, authentication (a key /
  password), key (a file in `Home/SSH/` — `id_ed25519` — or "make a new
  key", whose public half is shown and written to `Home/SSH/<name>.pub` to
  copy to the server, D3), password ("ask each time" or stored, D2).
- **New host key**: "freshrss presents ED25519 SHA256:… — trust it?" yes /
  no. A *changed* key: "The host key of freshrss has changed — this could
  be an attack. Not connected." (no button to accept; delete the host's
  stored key in its dialog on purpose).
- **Password**: asked when not stored.

## 6. Data

- NVS `ssh_hosts` (≤ 16 hosts, `schema`-versioned blob): names, addresses,
  users, auth choice, known host keys.
- Keys: `Home/SSH/<name>` (private, OpenSSH format), `<name>.pub`. The
  private key on the card is readable by anyone holding the card (D3).
- No card: hosts work with passwords; key auth says "No card: the key is on
  the card".

## 7. Rules

- R1. `hb_term` handles printable UTF-8, CR LF BS TAB BEL, CSI `A–H f J K
  m r d G` `?25 ?1 ?7 ?1049 h/l`, ESC `7 8 D M c = >`; anything else is
  consumed silently.
- R2. Wrap, scrolling region, alternate screen as xterm does for `vi`,
  `nano`, `htop`, `less`.
- R3. Scrollback 2000 lines in PSRAM.
- R4. Keys → bytes as §4; application cursor mode switches arrows to
  `ESC O x`.
- R5. Trust on first use; a changed host key never connects (§5).
- R6. The PTY is opened at the screen size; a text-size change sends a
  window-change request.
- R7. A dropped connection says so in the status line and keeps the screen;
  Enter reconnects.

## 8. Edge cases

No Wi-Fi ("SSH needs the network — Control panel › Wi-Fi") · a host that
does not answer (10 s, a sentence) · wrong password (three tries, then back
to Hosts) · sleep with a session open (D5) · no card (§6) · no keyboard
(touch strip) · a fast stream (`cat` of a big file): the ring and visible-
row drawing keep the UI live, bytes never lost while connected.

## 9. Open decisions

| # | Question | Options | Recommendation | Needed by |
| :-: | :--- | :--- | :--- | :-: |
| D1 | **The SSH library (a new dependency, AGENTS §3)** — *decided 2026-12-24: `david-cermak/libssh` 0.12.2; libssh2 on mbedTLS has no ed25519* | (a) libssh2 on mbedTLS (an ESP-IDF port in the component registry) · (b) wolfSSH (needs wolfSSL, a second TLS stack) · (c) our own client | (a), **if** step 1 proves it logs in to your servers' OpenSSH with ed25519 keys and a modern cipher; else stop and ask | step 1 |
| D2 | Passwords | (a) "ask each time" by default, storing allowed (NVS) · (b) never stored | (a) | step 3 |
| D3 | Keys | (a) a key made on the Tab5, private half on the card (`Home/SSH`) · (b) private half in NVS (flash) only, never on the card · (c) passwords only | (b): the card is removable; the public half on the card to copy | step 3 |
| D4 | Sessions | (a) one at a time · (b) several, switched with `Ctrl+Tab` | (a) for v1 | step 3 |
| D5 | Sleep with a session open | (a) the session drops on sleep, reconnect with Enter · (b) Wi-Fi kept up while a session is open | (a): calm on battery | step 3 |
| D6 | Size | (a) 80 × 24 fixed, face fitted · (b) as many columns as the text size gives | (b) with 80 × 24 the default | step 2 |

## 10. Tests

Host: `term_*` (as R1–R3: print / wrap, CSI, SGR roles, scroll region,
alternate screen, unknown ignored, UTF-8 split across reads, scrollback),
`term_keys_bytes` (R4), `ssh_hosts_blob_roundtrip`, `ssh_known_key_rules`
(R5).

Hardware: step 1 as a console command (connect, run `uname -a`, print);
then `htop`, `vi`, `nano`, `less` drawn right on the user's server; a
`cat` of 1 MB; Wi-Fi dropped mid-session (R7); a changed host key refused
(R5); 20 connect / disconnect cycles flat; worker stack measured; log clean.

## 11. Build order

| Step | Ends in |
| :-: | :--- |
| 1 | **Proof, before any UI**: the library builds, a console `ssh` test logs in to the user's server (ed25519, chacha20) and runs a command; measured RAM / time. Stop and ask if it fails |
| 2 | `hb_term` + tests |
| 3 | Hosts list and dialog, the terminal view, keys; on hardware |
| 4 | Keys made on the device, known hosts, scrollback, soak; record |

## 12. As built (2026-12-24)

- **Components**: `hb_ssh` (the session on a worker, hosts, the host-key rule)
  is a machine service; `hb_term` is pure.
- **Key**: ed25519, made on the device in 39 ms, both halves in NVS
  (`ssh_key`, `ssh_pub`). Made at the first boot that finds none; the public
  half is written to `Home/SSH/tab5.pub` at boot when no file is there. One key
  for all hosts, so the host dialog has no key field.
- **Handshake**: 424 ms to OpenSSH 10.3 on the home network
  (chacha20-poly1305, curve25519-sha256, ed25519 host key).
- **Cost**: 14 KB of internal memory at all times (242 → 228 KB free, largest
  block 136 → 124 KB), of which 10 KB is libssh's own tables; a session about
  4 KB more. The worker's 24 KB stack is in PSRAM, 12 KB of it never used.
- **What libssh needs here**: mbedTLS with locks
  (`MBEDTLS_THREADING_PTHREAD`); a `HOME`, although nothing is there
  (`PROCESS_CONFIG` is off, so it reads no files); and our own `connect()`,
  because its way calls `getnameinfo()`, which failed.
- **The socket**: libssh does not close one it was given, except on some
  errors. With 10 on the device, ten sessions would have ended the network.
  `SSH_OPTIONS_FD` is cleared after `ssh_connect`, so the library closes it
  exactly once; 12 sessions in a row ran.
- **Login**: with the key in 90-230 ms after a 410-460 ms handshake.
- **Every `Ctrl+letter` goes to the host** while a session is open, the
  shell's `Ctrl+K`, `Ctrl+T` and `Ctrl+Q` too (nano needs them): `App::takesCtrl`.
  `Ctrl+L` stays the bag lock; `clear` clears the screen. `Alt+letter` that is
  no command of the app is sent as Esc and the letter.
- **Screen**: 83 x 24 at the default size, 64 x 19 one larger (the server's
  `stty size` agreed). Its own face, `term_mono`, with lines, blocks and Turkish
  letters. Colours: red is Danger, green / yellow / cyan Code2, blue / magenta
  Code1; anything on a coloured ground is inverse.
- **Terminal modes are ours** (`kModes`): what libssh sends without a terminal
  of its own had no ONLCR, so each line started where the last one ended.
- **Paste** leaves out control characters, so a copied text cannot press keys.
- **Touch keys** (`Alt+K`) show by themselves without a keyboard.
- **Run on hardware**: shell, `nano`, `top`, 1.1 MB of output, scrollback, text
  size, 38 connects in a row: internal memory 218 KB before and after. The first
  session costs 5 KB for good, and the largest block goes from 120 to 92 KB.
- **Run with the user** (2026-12-24): a password login, typed when asked and not
  saved. Then `less` with a search, `vi -R`, Wi-Fi switched off mid-session, a
  logout and sleep (D5): the text stays, and the line under it says which it was.
- **A cut connection closes the channel too**, so it read "Logged out" at first:
  only a session `ssh_is_connected` still holds was logged out of.
- **Compiles only**: Wi-Fi gone for 8 s without being switched off ends the
  session ("Wi-Fi was lost"); TCP keepalive finds a vanished host after a minute.
- **Not run yet**: a wrong password, a changed host key (the rule is
  host-tested), the on-screen keyboard.
