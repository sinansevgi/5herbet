#pragma once

// Keys as the bytes a host expects (docs/apps/ssh.md R4). Pure.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace hb::term {

// The bytes for one key (hb_keymap.h codes; `ctrl` held or not) into `out`
// (at least 8 long); 0 when the key means nothing to a terminal.
size_t keyBytes(uint32_t code, bool ctrl, bool appCursorKeys, char *out);

// Pasted text as typed: line ends become Enter, control characters are left
// out (text must not press keys of its own), marked as a paste when the
// program asked for that (`bracketed`).
std::string pasteBytes(std::string_view text, bool bracketed);

}  // namespace hb::term
