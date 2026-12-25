#pragma once

// Basic syntax colouring for Word's code mode (docs/apps/word.md "Modes").
// Pure. Line by line, with a small state carried across lines (block
// comments, Python triple-quoted strings, Markdown fences). Tokens name what
// a run is; the app maps them to theme roles.

#include <cstdint>
#include <string_view>

#include "hb_text.h"

namespace hb::word {

enum class Lang : uint8_t { Plain, C, Python, Js, Shell, Ini, Yaml, Csv, Markdown };

// By extension, case-insensitive: "notes.MD" -> Markdown; unknown -> Plain.
Lang langForPath(std::string_view path);
const char *langName(Lang l);  // "C/C++", "Python", …, "Text"
// True for the files Word opens in document mode by default.
bool documentByDefault(std::string_view path);

enum class Tok : uint8_t {
    Text,
    Keyword,
    Type,      // C types, Python builtins, true/false/null
    String,
    Comment,
    Number,
    Preproc,   // #include, decorators
    Key,       // INI/YAML keys, JSON object keys, Markdown headings
    Section,   // [section], Markdown list markers and quotes
    Punct,     // operators and brackets
    Column,    // CSV: odd columns (even ones stay Text)
};

struct SynState {
    uint8_t v = 0;  // language-specific: 1 = in a block comment / triple string / fence
    bool operator==(const SynState &) const = default;
};

struct Run {
    uint16_t start = 0;
    uint16_t end = 0;  // exclusive
    Tok tok = Tok::Text;
};

// Splits `line` into runs covering it and advances `st`. Lines longer than
// 65535 bytes are one Text run.
void tokenize(Lang lang, std::string_view line, SynState &st, Vec<Run> &out);

}  // namespace hb::word
