// hb_xml — see hb_xml.h. Pure: no allocation, no I/O.
#include "hb_xml.h"

#include <cstring>

namespace hb::xml {

bool startsWith(const char *p, const char *end, const char *lit)
{
    const size_t n = strlen(lit);
    return (size_t)(end - p) >= n && memcmp(p, lit, n) == 0;
}

bool eqLit(const char *s, size_t n, const char *lit) { return strlen(lit) == n && memcmp(s, lit, n) == 0; }

bool eqLitCase(const char *s, size_t n, const char *lit)
{
    if (strlen(lit) != n) return false;
    for (size_t i = 0; i < n; ++i)
        if (lower(s[i]) != lit[i]) return false;
    return true;
}

const char *find(const char *p, const char *end, const char *lit)
{
    const size_t n = strlen(lit);
    for (; (size_t)(end - p) >= n; ++p)
        if (memcmp(p, lit, n) == 0) return p;
    return nullptr;
}

const char *localName(const char *n, size_t len, size_t *outLen)
{
    const char *c = nullptr;
    for (size_t i = len; i > 0; --i)
        if (n[i - 1] == ':') {
            c = n + i - 1;
            break;
        }
    if (!c) {
        *outLen = len;
        return n;
    }
    *outLen = len - (size_t)(c + 1 - n);
    return c + 1;
}

const Attr *attr(const Token &t, const char *name)
{
    for (int i = 0; i < t.na; ++i) {
        size_t ll;
        const char *ln = localName(t.attrs[i].name, t.attrs[i].nlen, &ll);
        if (eqLit(ln, ll, name)) return &t.attrs[i];
    }
    return nullptr;
}

size_t putUtf8(uint32_t cp, char *out)
{
    if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) cp = 0xFFFD;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// windows-1252's 0x80–0x9F (ISO-8859-1 has control codes there; documents
// that say ISO-8859-1 mean this in practice).
static const uint16_t kCp1252[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};

uint32_t latin1Point(unsigned char c) { return c >= 0x80 && c < 0xA0 ? kCp1252[c - 0x80] : c; }

bool declaresLatin1(const char *s, size_t n)
{
    const char *e = s + n;
    const char *enc = find(s, e, "encoding");
    if (!enc) return false;
    const char *q = enc + 8;
    while (q < e && (isSpace(*q) || *q == '=')) ++q;
    if (q >= e || (*q != '"' && *q != '\'')) return false;
    const char quote = *q++;
    const char *v = q;
    while (q < e && *q != quote) ++q;
    const size_t vl = (size_t)(q - v);
    return eqLitCase(v, vl, "iso-8859-1") || eqLitCase(v, vl, "latin1") || eqLitCase(v, vl, "iso-8859-15") ||
           eqLitCase(v, vl, "windows-1252") || eqLitCase(v, vl, "cp1252");
}

static bool nameStart(char c) { return isAlpha(c) || c == '_' || c == ':' || (unsigned char)c >= 0x80; }
static bool nameChar(char c) { return nameStart(c) || isDigit(c) || c == '-' || c == '.'; }

Tok Scanner::strictTag(Token &t)
{
    if (startsWith(p, end, "</")) {
        const char *n = p + 2;
        const char *ne = n;
        while (ne < end && nameChar(*ne)) ++ne;
        const char *q = ne;
        while (q < end && isSpace(*q)) ++q;
        if (ne == n || q >= end || *q != '>') return Tok::Bad;
        t.s = localName(n, (size_t)(ne - n), &t.n);
        p = q + 1;
        return Tok::End;
    }
    const char *n = p + 1;
    if (n >= end || !nameStart(*n)) return Tok::Bad;
    const char *ne = n;
    while (ne < end && nameChar(*ne)) ++ne;
    const char *q = ne;
    for (;;) {
        const char *ws = q;
        while (q < end && isSpace(*q)) ++q;
        if (q >= end) return Tok::Bad;
        if (*q == '>') {
            ++q;
            break;
        }
        if (*q == '/') {
            if (q + 1 >= end || q[1] != '>') return Tok::Bad;
            t.selfClose = true;
            q += 2;
            break;
        }
        if (q == ws || !nameStart(*q)) return Tok::Bad;  // attributes need a space before them
        const char *an = q;
        while (q < end && nameChar(*q)) ++q;
        const char *ae = q;
        while (q < end && isSpace(*q)) ++q;
        if (q >= end || *q != '=') return Tok::Bad;
        ++q;
        while (q < end && isSpace(*q)) ++q;
        if (q >= end || (*q != '"' && *q != '\'')) return Tok::Bad;
        const char quote = *q++;
        const char *v = q;
        while (q < end && *q != quote) {
            if (*q == '<') return Tok::Bad;
            ++q;
        }
        if (q >= end) return Tok::Bad;
        if (t.na < kMaxAttrs) t.attrs[t.na++] = Attr{an, (size_t)(ae - an), v, (size_t)(q - v)};
        ++q;
    }
    t.s = localName(n, (size_t)(ne - n), &t.n);
    p = q;
    return Tok::Start;
}

// `p` is at '<' followed by a name or "</name" (next() checked).
Tok Scanner::lenientTag(Token &t)
{
    const bool closing = p[1] == '/';
    const char *n = p + (closing ? 2 : 1);
    const char *q = n;
    while (q < end && nameChar(*q)) ++q;
    t.s = localName(n, (size_t)(q - n), &t.n);
    while (q < end && *q != '>') {
        if (isSpace(*q)) {
            ++q;
            continue;
        }
        if (*q == '/') {
            t.selfClose = !closing && q + 1 < end && q[1] == '>';
            ++q;
            continue;
        }
        const char *an = q;
        while (q < end && !isSpace(*q) && *q != '=' && *q != '>' && *q != '/') ++q;
        if (q == an) {  // a stray '='
            ++q;
            continue;
        }
        const char *ae = q;
        while (q < end && isSpace(*q)) ++q;
        const char *v = ae, *ve = ae;
        if (q < end && *q == '=') {
            ++q;
            while (q < end && isSpace(*q)) ++q;
            if (q < end && (*q == '"' || *q == '\'')) {
                const char quote = *q++;
                v = q;
                while (q < end && *q != quote) ++q;
                ve = q;
                if (q < end) ++q;
            } else {
                v = q;
                while (q < end && !isSpace(*q) && *q != '>') ++q;
                ve = q;
            }
        }
        if (!closing && t.na < kMaxAttrs) t.attrs[t.na++] = Attr{an, (size_t)(ae - an), v, (size_t)(ve - v)};
    }
    p = q < end ? q + 1 : end;
    return closing ? Tok::End : Tok::Start;
}

Tok Scanner::next(Token &t)
{
    t.na = 0;
    t.selfClose = false;
    t.s = p;
    t.n = 0;
    auto give = [&t](Tok k) { return t.kind = k; };
    for (;;) {
        if (p >= end) return give(Tok::Eof);
        if (*p != '<') {
            const char *q = (const char *)memchr(p, '<', (size_t)(end - p));
            if (!q) q = end;
            t.s = p;
            t.n = (size_t)(q - p);
            p = q;
            return give(Tok::Text);
        }
        if (startsWith(p, end, "<!--")) {
            const char *e = find(p + 4, end, "-->");
            if (!e && !lenient) return give(Tok::Bad);
            p = e ? e + 3 : end;
            continue;
        }
        if (startsWith(p, end, "<?")) {
            const char *e = find(p + 2, end, "?>");
            if (!e && !lenient) return give(Tok::Bad);
            t.s = p + 2;
            t.n = (size_t)((e ? e : end) - t.s);
            p = e ? e + 2 : end;
            return give(Tok::Decl);
        }
        if (startsWith(p, end, "<![CDATA[")) {
            const char *e = find(p + 9, end, "]]>");
            if (!e && !lenient) return give(Tok::Bad);
            t.s = p + 9;
            t.n = (size_t)((e ? e : end) - t.s);
            p = e ? e + 3 : end;
            return give(Tok::CData);
        }
        if (startsWith(p, end, "<!")) {
            int br = 0;
            char quote = 0;
            const char *q = p + 2;
            for (; q < end; ++q) {
                if (quote) {
                    if (*q == quote) quote = 0;
                } else if (*q == '"' || *q == '\'') {
                    quote = *q;
                } else if (*q == '[') {
                    ++br;
                } else if (*q == ']') {
                    --br;
                } else if (*q == '>' && br <= 0) {
                    break;
                }
            }
            if (q >= end && !lenient) return give(Tok::Bad);
            p = q < end ? q + 1 : end;
            return give(Tok::Doctype);
        }
        if (!lenient) return give(strictTag(t));
        const bool tag = p + 1 < end && (nameStart(p[1]) || (p[1] == '/' && p + 2 < end && nameStart(p[2])));
        if (tag) return give(lenientTag(t));
        t.s = p++;  // a '<' that opens nothing is text
        t.n = 1;
        return give(Tok::Text);
    }
}

}  // namespace hb::xml
