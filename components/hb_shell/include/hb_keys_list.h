#pragma once

// The keyboard shortcut list (DECISIONS 2026-12-19): built from the shell's
// global keys and every app's own menu table, so it is never out of date.
// Pure, host-tested; the shell draws it and main writes it as Markdown.

#include <string>

namespace hb::keys {

struct Line {
    const char *keys;  // "Ctrl+N"
    const char *does;  // "New note"
};

struct Section {
    const char *title;  // "Everywhere", "Word"
    const Line *lines;
    int count;
};

// A menu label as a description: the trailing "..." of a dialog command dropped.
std::string describe(const char *menuLabel);

// True when `keys` is already among the first `n` lines — a toolbar button
// that repeats a menu item (same keys, shorter label) is then left out.
bool listed(const Line *lines, int n, const char *keys);

// The whole list as Markdown: a heading, then one table per section that has
// lines; '|' in a cell is escaped.
std::string markdown(const Section *sections, int count);

}  // namespace hb::keys
