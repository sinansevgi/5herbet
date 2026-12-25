// hb_xml — the one XML scanner (Feeds and Books; DECISIONS 2026-10-17: no XML
// library in ESP-IDF). Pure: no allocation, no I/O; tokens point into the
// document. It splits text and tags only: nesting is the caller's to check.
#pragma once

#include <cstddef>
#include <cstdint>

namespace hb::xml {

struct Attr {
    const char *name;  // as written, prefix included
    size_t nlen;
    const char *val;  // entities not decoded
    size_t vlen;
};
constexpr int kMaxAttrs = 24;  // more are left out

enum class Tok : uint8_t {
    Text,     // s, n: entities not decoded
    CData,    // s, n: as written
    Start,    // s, n: the local name; attrs; selfClose
    End,      // s, n: the local name
    Decl,     // <?…?>: s, n: what is between
    Doctype,
    Eof,
    Bad,      // not XML (strict only)
};

struct Token {
    Tok kind = Tok::Eof;
    const char *s = nullptr;
    size_t n = 0;
    bool selfClose = false;
    int na = 0;
    Attr attrs[kMaxAttrs];
};

struct Scanner {
    const char *p = nullptr, *end = nullptr;
    // Lenient (a book's chapter): what is not a tag is text, attributes may
    // lack quotes or a value, an unclosed comment ends the document. Never Bad.
    bool lenient = false;

    Tok next(Token &t);

private:
    Tok strictTag(Token &t);
    Tok lenientTag(Token &t);
};

inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
inline bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
bool startsWith(const char *p, const char *end, const char *lit);
bool eqLit(const char *s, size_t n, const char *lit);
bool eqLitCase(const char *s, size_t n, const char *lit);  // `lit` in lower case
const char *find(const char *p, const char *end, const char *lit);

// The name without its prefix ("dc:title" → "title").
const char *localName(const char *n, size_t len, size_t *outLen);
// By local name; null when absent.
const Attr *attr(const Token &t, const char *name);

size_t putUtf8(uint32_t cp, char *out);  // out ≥ 4 bytes; a bad code point is U+FFFD
// The declaration (Tok::Decl) names ISO-8859-1 / windows-1252.
bool declaresLatin1(const char *s, size_t n);
// A windows-1252 byte's code point (what "ISO-8859-1" means in practice).
uint32_t latin1Point(unsigned char c);

}  // namespace hb::xml
