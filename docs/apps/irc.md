# IRC — app spec

A full IRC client in the manner of mIRC: servers, a server window, channels
with their people, a channel list, accounts. Split out of Messages
(DECISIONS 2026-12-25 "Messages becomes Mesh and IRC").

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware 2026-12-25 against a pretend server. §6 says what has not been tried. |
| **Code** | `components/hb_app_irc/` (UI); `components/hb_irc/` (protocol, connections); `components/hb_chat/` (conversations, the log); `components/hb_chat_ui/` (the typing line, shared with Mesh) |
| **Logic (pure, host-tested)** | `hb_irc.h` (lines, login, commands, registering, secrets masked), `hb_irc_lists.h` (people of a channel, the channel list), `hb_chat.h` |
| **Tests** | `tests/test_irc.cpp`, `tests/test_chat.cpp` |

## 1. Purpose

Talk on IRC as on a PC. It does **not** do: file transfer (DCC), scripts,
colours (stripped), pictures.

## 2. Screen

```
┌ Libera ✓     ┬ #esp32 · topic of the channel ─┬ 214 people ┐
│  Server      │ 14:02   ann  hello             │ @chanop    │
│  #esp32   12 │ 14:03        bob joined        │ +helper    │
│  #psion      │ 14:05    me  hi ann            │  ann       │
│  ann       1 │ Libera: connected as me        │  bob       │
│              │ > _                            │            │
└──────────────┴────────────────────────────────┴────────────┘
```

- **Left:** every server with its Server window, channels, private chats and
  unread counts.
- **Middle:** the conversation. In **Channels** (`Ctrl+F`) it is the server's
  channel list instead, most people first; typing filters by name or topic,
  `Enter` joins.
- **Right:** the people of the channel, operators first; `Alt+U` hides it.
- **Server window:** the welcome, notices, errors and answers. Not logged.

## 3. Keys

| Command | Key |
| :--- | :--- |
| Send / a `/` command (`\` too) | `Enter` |
| Finish a nick; with nothing typed: to the people and back | `Tab` |
| A person: private chat, who is, mention, ignore | `Enter` in the people |
| Join a channel or chat with someone | `Ctrl+N` |
| Channel list | `Ctrl+F` |
| People shown / hidden | `Alt+U` |
| Topic | `Ctrl+I` |
| Previous / next conversation, next unread | `Ctrl+Up` / `Ctrl+Down`, `Ctrl+J` |
| A page up / down | `Ctrl+Alt+Up` / `Ctrl+Alt+Down` |
| Leave / close | `Ctrl+W` |
| Paste | `Ctrl+V` |
| Servers | `Ctrl+Alt+S` |
| Register this nick, confirm the code | `Ctrl+R` |
| Settings | `Ctrl+,` |

Commands: `/join /part /msg /query /me /notice /nick /topic /names /list
/whois /away /kick /mode /op /deop /voice /devoice /ban /invite /ignore
/unignore /ns /cs /raw /quit`.

## 4. Rules

- R1. A password is never shown and never logged: what is typed to NickServ
  and the like is kept as its first word and `****`.
- R2. Registering needs an encrypted connection. It uses the server's own
  way (`draft/account-registration`) where there is one, else NickServ. The
  account and password are saved with the server and used at the next login.
- R3. Passwords are in NVS, not encrypted, as Wi-Fi's.
- R4. Comings and goings are shown muted, never count as unread, are not
  logged; a setting hides them.
- R5. An ignored nick's messages are dropped (20 at most, saved).
- R6. The channel list holds 5000; a server that can is asked for channels
  of five people and more.
- R7. As before: lines ≤ 512 bytes, reconnect 5 s → 5 min, no socket on the
  UI task, unread and highlights raise a toast, nothing rings.
- R8. A people list follows JOIN, PART, KICK, QUIT, NICK; a change of rank
  asks for the names again.

## 5. Data

NVS `irc_servers` (≤ 4, unchanged from Messages) and `irc_prefs`. Logs in
`Home/Messages/<server>/<channel>.log`, as before. No card: messages live for
the session, and the hint line says so.

## 6. As built (2026-12-25)

Ran on hardware against a pretend server on the LAN, without TLS: login, a
channel of 1,503 people, 4,000 channels listed and searched, who-is, nick
completion, a 600-line flood, a dropped connection and the return to the same
channels, 20 openings. Slowest draw 111 ms. `/ns identify` was in the log as
`identify ****`.

**Not tried on hardware:** registering an account (host-tested; it is refused
without TLS, which was seen), a login with a password, a real network with
this app, the on-screen keyboard.

A server with TLS on a private certificate cannot be used: certificates are
always checked.
