// Basic syntax colouring (hb_syntax.h). Pure.

#include "hb_syntax.h"

#include <cstring>

#include "hb_markdown.h"

namespace hb::word {

// ---- languages ----------------------------------------------------------------------

namespace {

struct ExtLang {
    const char *ext;
    Lang lang;
};

constexpr ExtLang kExts[] = {
    {"c", Lang::C},        {"h", Lang::C},          {"cpp", Lang::C},      {"cc", Lang::C},
    {"hpp", Lang::C},      {"ino", Lang::C},        {"py", Lang::Python},  {"js", Lang::Js},
    {"ts", Lang::Js},      {"json", Lang::Js},      {"sh", Lang::Shell},   {"bash", Lang::Shell},
    {"ini", Lang::Ini},    {"toml", Lang::Ini},     {"conf", Lang::Ini},   {"cfg", Lang::Ini},
    {"yml", Lang::Yaml},   {"yaml", Lang::Yaml},    {"csv", Lang::Csv},    {"md", Lang::Markdown},
    {"markdown", Lang::Markdown},
};

bool eqNoCase(std::string_view a, const char *b)
{
    if (a.size() != strlen(b)) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if ((char)(a[i] | 0x20) != b[i]) return false;
    return true;
}

std::string_view extension(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0) return std::string_view();
    return name.substr(dot + 1);
}

}  // namespace

Lang langForPath(std::string_view path)
{
    const std::string_view ext = extension(path);
    for (const ExtLang &e : kExts)
        if (eqNoCase(ext, e.ext)) return e.lang;
    return Lang::Plain;
}

const char *langName(Lang l)
{
    switch (l) {
        case Lang::C: return "C/C++";
        case Lang::Python: return "Python";
        case Lang::Js: return "JavaScript";
        case Lang::Shell: return "Shell";
        case Lang::Ini: return "INI";
        case Lang::Yaml: return "YAML";
        case Lang::Csv: return "CSV";
        case Lang::Markdown: return "Markdown";
        case Lang::Plain: break;
    }
    return "Text";
}

bool documentByDefault(std::string_view path) { return langForPath(path) == Lang::Markdown; }

// ---- tokenizer ----------------------------------------------------------------------

namespace {

constexpr const char *kCKeywords[] = {
    "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto",
    "struct", "class", "union", "enum", "typedef", "namespace", "using", "template", "typename", "public",
    "private", "protected", "virtual", "override", "static", "const", "constexpr", "extern", "inline",
    "volatile", "sizeof", "new", "delete", "this", "operator", "friend", "static_cast", "reinterpret_cast",
    "const_cast", "noexcept", "nullptr", "true", "false", "NULL", "auto", "register", nullptr};
constexpr const char *kCTypes[] = {
    "void", "bool", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "size_t",
    "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "esp_err_t",
    "std", "string", "string_view", "vector", nullptr};
constexpr const char *kPyKeywords[] = {
    "def", "class", "if", "elif", "else", "for", "while", "return", "import", "from", "as", "try", "except",
    "finally", "raise", "with", "yield", "lambda", "pass", "break", "continue", "in", "is", "not", "and",
    "or", "global", "nonlocal", "assert", "del", "async", "await", nullptr};
constexpr const char *kPyTypes[] = {
    "None", "True", "False", "self", "int", "str", "float", "list", "dict", "set", "tuple", "bool", "bytes",
    "print", "len", "range", "open", nullptr};
constexpr const char *kJsKeywords[] = {
    "function", "return", "if", "else", "for", "while", "do", "switch", "case", "default", "break",
    "continue", "var", "let", "const", "new", "delete", "typeof", "instanceof", "in", "of", "class",
    "extends", "import", "export", "from", "async", "await", "try", "catch", "finally", "throw", "this",
    "yield", "interface", "type", nullptr};
constexpr const char *kJsTypes[] = {"true", "false", "null", "undefined", "NaN", "Infinity", nullptr};
constexpr const char *kShKeywords[] = {
    "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case", "esac", "in",
    "function", "return", "export", "local", "set", "source", "echo", "exit", nullptr};
constexpr const char *kYamlTypes[] = {"true", "false", "null", "yes", "no", "on", "off", "~", nullptr};

bool inList(const char *const *list, std::string_view w)
{
    for (; list != nullptr && *list != nullptr; ++list)
        if (w.size() == strlen(*list) && memcmp(w.data(), *list, w.size()) == 0) return true;
    return false;
}

bool isIdStart(char c) { return c == '_' || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || (unsigned char)c >= 0x80; }
bool isIdChar(char c) { return isIdStart(c) || (c >= '0' && c <= '9'); }
bool isDigitC(char c) { return c >= '0' && c <= '9'; }

class Out {
public:
    explicit Out(Vec<Run> &o) : m_o(o) { m_o.clear(); }
    void add(size_t a, size_t b, Tok t)
    {
        if (b <= a) return;
        if (!m_o.empty() && m_o.back().tok == t && m_o.back().end == a) {
            m_o.back().end = (uint16_t)b;
            return;
        }
        m_o.push_back(Run{(uint16_t)a, (uint16_t)b, t});
    }

private:
    Vec<Run> &m_o;
};

// End of a quoted string starting at s[i] (the quote), escapes honoured;
// s.size() if it does not close on this line.
size_t stringEnd(std::string_view s, size_t i, bool escapes = true)
{
    const char q = s[i];
    for (size_t k = i + 1; k < s.size(); ++k) {
        if (escapes && s[k] == '\\') {
            ++k;
            continue;
        }
        if (s[k] == q) return k + 1;
    }
    return s.size();
}

size_t numberEnd(std::string_view s, size_t i)
{
    size_t k = i;
    while (k < s.size() && (isIdChar(s[k]) || s[k] == '.')) ++k;
    return k;
}

struct Spec {
    const char *const *keywords;
    const char *const *types;
    const char *lineComment;   // "//", "#"
    bool blockComment;         // /* */
    bool preproc;              // C: '#' at line start
    bool triple;               // Python: ''' """
    bool decorators;           // '@name'
    bool jsonKeys;             // "key": -> Key
    bool shellVars;            // $NAME, ${...}
};

void code(const Spec &sp, std::string_view s, SynState &st, Out &out)
{
    size_t i = 0;
    // Carried: a block comment (1) or a triple string (2 = """, 3 = ''').
    if (st.v == 1) {
        const size_t e = s.find("*/");
        if (e == std::string_view::npos) {
            out.add(0, s.size(), Tok::Comment);
            return;
        }
        out.add(0, e + 2, Tok::Comment);
        i = e + 2;
        st.v = 0;
    } else if (st.v == 2 || st.v == 3) {
        const char *q = st.v == 2 ? "\"\"\"" : "'''";
        const size_t e = s.find(q);
        if (e == std::string_view::npos) {
            out.add(0, s.size(), Tok::String);
            return;
        }
        out.add(0, e + 3, Tok::String);
        i = e + 3;
        st.v = 0;
    }
    size_t first = 0;
    while (first < s.size() && (s[first] == ' ' || s[first] == '\t')) ++first;
    if (sp.preproc && i == 0 && first < s.size() && s[first] == '#') {
        // The directive's word; the rest of the line is coloured normally.
        size_t k = first + 1;
        while (k < s.size() && (s[k] == ' ' || isIdChar(s[k]))) ++k;
        out.add(0, k, Tok::Preproc);
        i = k;
    }
    const size_t lcLen = sp.lineComment != nullptr ? strlen(sp.lineComment) : 0;
    while (i < s.size()) {
        const char c = s[i];
        if (lcLen > 0 && s.compare(i, lcLen, sp.lineComment) == 0 &&
            (lcLen > 1 || !sp.shellVars || i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            out.add(i, s.size(), Tok::Comment);
            return;
        }
        if (sp.blockComment && c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const size_t e = s.find("*/", i + 2);
            if (e == std::string_view::npos) {
                out.add(i, s.size(), Tok::Comment);
                st.v = 1;
                return;
            }
            out.add(i, e + 2, Tok::Comment);
            i = e + 2;
            continue;
        }
        if (sp.triple && (c == '"' || c == '\'') && s.compare(i, 3, c == '"' ? "\"\"\"" : "'''") == 0) {
            const size_t e = s.find(c == '"' ? "\"\"\"" : "'''", i + 3);
            if (e == std::string_view::npos) {
                out.add(i, s.size(), Tok::String);
                st.v = c == '"' ? 2 : 3;
                return;
            }
            out.add(i, e + 3, Tok::String);
            i = e + 3;
            continue;
        }
        if (c == '"' || c == '\'' || (c == '`' && sp.jsonKeys)) {
            const size_t e = stringEnd(s, i, !(sp.shellVars && c == '\''));
            Tok t = Tok::String;
            if (sp.jsonKeys && c == '"') {
                size_t k = e;
                while (k < s.size() && s[k] == ' ') ++k;
                if (k < s.size() && s[k] == ':') t = Tok::Key;
            }
            out.add(i, e, t);
            i = e;
            continue;
        }
        if (sp.decorators && c == '@' && i + 1 < s.size() && isIdStart(s[i + 1])) {
            size_t k = i + 1;
            while (k < s.size() && (isIdChar(s[k]) || s[k] == '.')) ++k;
            out.add(i, k, Tok::Preproc);
            i = k;
            continue;
        }
        if (sp.shellVars && c == '$') {
            size_t k = i + 1;
            if (k < s.size() && s[k] == '{') {
                const size_t e = s.find('}', k);
                k = e == std::string_view::npos ? s.size() : e + 1;
            } else {
                while (k < s.size() && (isIdChar(s[k]) || (k == i + 1 && strchr("?#@*$!0123456789", s[k]) != nullptr))) ++k;
            }
            out.add(i, k, Tok::Type);
            i = k;
            continue;
        }
        if (isDigitC(c) || (c == '.' && i + 1 < s.size() && isDigitC(s[i + 1]))) {
            if (i == 0 || !isIdChar(s[i - 1])) {
                const size_t e = numberEnd(s, i);
                out.add(i, e, Tok::Number);
                i = e;
                continue;
            }
        }
        if (isIdStart(c)) {
            size_t k = i;
            while (k < s.size() && isIdChar(s[k])) ++k;
            const std::string_view w = s.substr(i, k - i);
            Tok t = Tok::Text;
            if (inList(sp.keywords, w)) t = Tok::Keyword;
            else if (inList(sp.types, w)) t = Tok::Type;
            out.add(i, k, t);
            i = k;
            continue;
        }
        if (strchr("+-*/%=<>!&|^~?:;,.()[]{}", c) != nullptr) {
            out.add(i, i + 1, Tok::Punct);
            ++i;
            continue;
        }
        out.add(i, i + 1, Tok::Text);
        ++i;
    }
}

void ini(std::string_view s, Out &out)
{
    size_t f = 0;
    while (f < s.size() && (s[f] == ' ' || s[f] == '\t')) ++f;
    if (f == s.size()) {
        out.add(0, s.size(), Tok::Text);
        return;
    }
    if (s[f] == ';' || s[f] == '#') {
        out.add(0, s.size(), Tok::Comment);
        return;
    }
    if (s[f] == '[') {
        out.add(0, s.size(), Tok::Section);
        return;
    }
    const size_t eq = s.find_first_of("=:", f);
    if (eq == std::string_view::npos) {
        out.add(0, s.size(), Tok::Text);
        return;
    }
    out.add(0, eq, Tok::Key);
    out.add(eq, eq + 1, Tok::Punct);
    size_t v = eq + 1;
    while (v < s.size() && s[v] == ' ') ++v;
    out.add(eq + 1, v, Tok::Text);
    if (v < s.size()) {
        const Tok t = (s[v] == '"' || s[v] == '\'') ? Tok::String
                      : (isDigitC(s[v]) || s[v] == '-') ? Tok::Number
                      : inList(kYamlTypes, s.substr(v)) ? Tok::Type
                                                        : Tok::Text;
        out.add(v, s.size(), t);
    }
}

void yaml(std::string_view s, Out &out)
{
    size_t f = 0;
    while (f < s.size() && s[f] == ' ') ++f;
    out.add(0, f, Tok::Text);
    if (f < s.size() && s[f] == '#') {
        out.add(f, s.size(), Tok::Comment);
        return;
    }
    if (f + 1 < s.size() && s[f] == '-' && s[f + 1] == ' ') {
        out.add(f, f + 2, Tok::Section);
        f += 2;
    }
    // "key:" (followed by a blank or the line end)
    size_t colon = std::string_view::npos;
    for (size_t k = f; k < s.size(); ++k) {
        if (s[k] == '"' || s[k] == '\'' || s[k] == '#') break;
        if (s[k] == ':' && (k + 1 == s.size() || s[k + 1] == ' ')) {
            colon = k;
            break;
        }
    }
    size_t v = f;
    if (colon != std::string_view::npos) {
        out.add(f, colon, Tok::Key);
        out.add(colon, colon + 1, Tok::Punct);
        v = colon + 1;
    }
    // The value, up to a comment.
    size_t hash = std::string_view::npos;
    for (size_t k = v; k < s.size(); ++k) {
        if (s[k] == '"' || s[k] == '\'') {
            k = stringEnd(s, k) - 1;
            continue;
        }
        if (s[k] == '#' && (k == 0 || s[k - 1] == ' ')) {
            hash = k;
            break;
        }
    }
    const size_t vend = hash == std::string_view::npos ? s.size() : hash;
    size_t a = v;
    while (a < vend && s[a] == ' ') ++a;
    size_t b = vend;
    while (b > a && s[b - 1] == ' ') --b;
    out.add(v, a, Tok::Text);
    if (a < b) {
        const std::string_view val = s.substr(a, b - a);
        const Tok t = (val[0] == '"' || val[0] == '\'') ? Tok::String
                      : (isDigitC(val[0]) || (val[0] == '-' && val.size() > 1 && isDigitC(val[1]))) ? Tok::Number
                      : inList(kYamlTypes, val)                                                      ? Tok::Type
                                                                                                     : Tok::Text;
        out.add(a, b, t);
    }
    out.add(b, vend, Tok::Text);
    if (hash != std::string_view::npos) out.add(hash, s.size(), Tok::Comment);
}

void csv(std::string_view s, Out &out)
{
    size_t start = 0;
    int col = 0;
    bool quoted = false;
    for (size_t k = 0; k <= s.size(); ++k) {
        if (k < s.size() && s[k] == '"') quoted = !quoted;
        if (k == s.size() || (s[k] == ',' && !quoted)) {
            out.add(start, k, (col & 1) ? Tok::Column : Tok::Text);
            if (k < s.size()) out.add(k, k + 1, Tok::Punct);
            start = k + 1;
            ++col;
        }
    }
}

void markdown(std::string_view s, SynState &st, Out &out)
{
    MdState md;
    if (st.v != 0) {
        md.fence = (st.v & 0x80) ? '~' : '`';
        md.fenceLen = st.v & 0x7F;
    }
    const LineInfo info = classify(s, md);
    st.v = md.fence == 0 ? 0 : (uint8_t)((md.fence == '~' ? 0x80 : 0) | (md.fenceLen & 0x7F));
    switch (info.block) {
        case Block::Fence:
        case Block::Code: out.add(0, s.size(), Tok::String); return;
        case Block::Rule: out.add(0, s.size(), Tok::Punct); return;
        default: break;
    }
    if (info.heading()) {
        out.add(0, s.size(), Tok::Key);
        return;
    }
    out.add(0, info.prefix, Tok::Section);
    Vec<Span> sp;
    spans(s, info, sp);
    for (const Span &r : sp) {
        if (r.end <= info.prefix) continue;
        const size_t a = r.start < info.prefix ? info.prefix : r.start;
        Tok t = Tok::Text;
        if (r.style & kHidden) t = Tok::Comment;
        else if (r.style & kCode) t = Tok::String;
        else if (r.style & kMarkup) t = Tok::Punct;
        else if (r.style & (kLink | kWiki)) t = Tok::Type;
        else if (r.style & (kBold | kItalic | kStrike)) t = Tok::Keyword;
        out.add(a, r.end, t);
    }
}

constexpr Spec kC{kCKeywords, kCTypes, "//", true, true, false, false, false, false};
constexpr Spec kPy{kPyKeywords, kPyTypes, "#", false, false, true, true, false, false};
constexpr Spec kJs{kJsKeywords, kJsTypes, "//", true, false, false, true, true, false};
constexpr Spec kSh{kShKeywords, nullptr, "#", false, false, false, false, false, true};

}  // namespace

void tokenize(Lang lang, std::string_view line, SynState &st, Vec<Run> &out)
{
    Out o(out);
    if (line.empty()) return;
    if (line.size() > 0xFFFF) {
        o.add(0, 0xFFFF, Tok::Text);
        return;
    }
    switch (lang) {
        case Lang::C: code(kC, line, st, o); break;
        case Lang::Python: code(kPy, line, st, o); break;
        case Lang::Js: code(kJs, line, st, o); break;
        case Lang::Shell: code(kSh, line, st, o); break;
        case Lang::Ini: ini(line, o); break;
        case Lang::Yaml: yaml(line, o); break;
        case Lang::Csv: csv(line, o); break;
        case Lang::Markdown: markdown(line, st, o); break;
        case Lang::Plain: o.add(0, line.size(), Tok::Text); break;
    }
}

}  // namespace hb::word
