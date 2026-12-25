// Pure: no ESP-IDF (tests/ compiles this file on the host).
// The sheet's files (docs/apps/sheet.md §6, R7).

#include <cstdio>
#include <cstring>

#include "hb_sheet.h"

namespace hb::sheet {

namespace {

constexpr const char *kFormats[] = {"general", "two", "thousands", "percent", "date"};

char separatorOf(std::string_view csv)
{
    int comma = 0, semi = 0, tab = 0;
    bool quoted = false;
    for (const char c : csv) {
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if (c == '\n') break;
        comma += c == ',';
        semi += c == ';';
        tab += c == '\t';
    }
    return semi > comma && semi >= tab ? ';' : tab > comma ? '\t' : ',';
}

bool goodUtf8(std::string_view s)
{
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

// A field as a cell's input. A leading '+' stays text here (a phone number);
// only typing makes a formula of it.
Text fieldInput(const Text &f, char sep)
{
    if (f.size() > 1 && f[0] == '=') return canonical(f, false);
    if (sep == ';' && f.find('.') == Text::npos) {  // 12,5 beside ';'
        Text n = f;
        if (const size_t c = n.find(','); c != Text::npos) n[c] = '.';
        double v;
        if (parseNumber(n, &v)) return n;
    }
    return f;
}

}  // namespace

LoadInfo Sheet::loadCsv(std::string_view csv)
{
    clear();
    LoadInfo info;
    if (csv.substr(0, 3) == "\xEF\xBB\xBF") csv.remove_prefix(3);
    info.badUtf8 = !goodUtf8(csv);
    info.separator = separatorOf(csv);
    int row = 0, col = 0;
    Text field;
    bool quoted = false, was = false;  // `was`: the field had quotes
    auto endField = [&] {
        if (!field.empty()) {
            Text in = was && field[0] != '=' ? field : fieldInput(field, info.separator);
            if (!valid(row, col) || in.size() > kMaxInput) info.cut = true;
            else put(key(row, col), in, Format::General);
        }
        field.clear();
        was = false;
        ++col;
    };
    for (size_t i = 0; i < csv.size(); ++i) {
        const char c = csv[i];
        if (quoted) {
            if (c != '"') field += c;
            else if (i + 1 < csv.size() && csv[i + 1] == '"') field += '"', ++i;
            else quoted = false;
        } else if (c == '"' && field.empty() && !was) {
            quoted = was = true;
        } else if (c == info.separator) {
            endField();
        } else if (c == '\n') {
            endField();
            ++row;
            col = 0;
        } else if (c != '\r') {
            field += c;
        }
    }
    if (!field.empty() || was) endField();
    recalc();
    return info;
}

Text Sheet::toCsv() const
{
    Text out;
    const int rows = usedRows(), cols = usedCols();
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            if (col > 0) out += ',';
            const std::string_view in = input(row, col);
            if (in.empty()) continue;
            if (in.find_first_of(",\";\t\r\n") == std::string_view::npos && in.front() != ' ' && in.back() != ' ') {
                out.append(in.data(), in.size());
                continue;
            }
            out += '"';
            for (const char c : in) {
                if (c == '"') out += '"';
                out += c;
            }
            out += '"';
        }
        out += "\r\n";
    }
    return out;
}

bool Sheet::sideNeeded() const
{
    if (frozenRow || frozenCol) return true;
    for (const int16_t w : widths_)
        if (w != kWidth) return true;
    for (int k = 0; k < kRows * kCols; ++k)
        if (cells_[k] != nullptr && cells_[k]->format != Format::General) return true;
    return false;
}

hb::json::Text Sheet::toSide() const
{
    hb::json::Doc doc(cJSON_CreateObject());
    if (!doc) return nullptr;
    hb::json::setNum(doc.get(), "schema", kSchema);
    hb::json::setBool(doc.get(), "freezeRow", frozenRow);
    hb::json::setBool(doc.get(), "freezeColumn", frozenCol);
    cJSON *widths = cJSON_AddObjectToObject(doc.get(), "widths");
    for (int c = 0; c < kCols; ++c) {
        const char name[2] = {(char)('A' + c), 0};
        if (widths_[c] != kWidth) hb::json::setNum(widths, name, widths_[c]);
    }
    // Runs down each column: {"cells": "B1:B9", "format": "two"}.
    cJSON *formats = cJSON_AddArrayToObject(doc.get(), "formats");
    for (int c = 0; c < kCols; ++c) {
        for (int r = 0; r < kRows;) {
            const Cell *x = at(r, c);
            if (x == nullptr || x->format == Format::General) {
                ++r;
                continue;
            }
            int e = r;
            while (e + 1 < kRows && at(e + 1, c) != nullptr && at(e + 1, c)->format == x->format) ++e;
            char a[12], b[12], cells[28];
            posName({r, c}, a, sizeof a);
            posName({e, c}, b, sizeof b);
            snprintf(cells, sizeof cells, "%s:%s", a, b);
            cJSON *f = cJSON_CreateObject();
            hb::json::setStr(f, "cells", cells);
            hb::json::setStr(f, "format", kFormats[(int)x->format]);
            cJSON_AddItemToArray(formats, f);
            r = e + 1;
        }
    }
    return hb::json::print(doc.get());
}

bool Sheet::loadSide(std::string_view json)
{
    const hb::json::Doc doc = hb::json::parse(json.data(), json.size());
    if (!doc || hb::json::schema(doc.get()) != kSchema) return false;
    frozenRow = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(doc.get(), "freezeRow"));
    frozenCol = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(doc.get(), "freezeColumn"));
    const cJSON *widths = cJSON_GetObjectItemCaseSensitive(doc.get(), "widths");
    for (int c = 0; c < kCols; ++c) {
        const char name[2] = {(char)('A' + c), 0};
        const int64_t w = hb::json::num(widths, name, kWidth);
        widths_[c] = (int16_t)(w < kWidthMin ? kWidthMin : w > kWidthMax ? kWidthMax : w);
    }
    const cJSON *f = nullptr;
    cJSON_ArrayForEach(f, hb::json::array(doc.get(), "formats"))
    {
        const std::string_view cells = hb::json::str(f, "cells", "");
        const char *name = hb::json::str(f, "format", "");
        const size_t colon = cells.find(':');
        Pos a, b;
        if (colon == std::string_view::npos || !parsePos(cells.substr(0, colon), &a) || !parsePos(cells.substr(colon + 1), &b))
            continue;
        for (int i = 1; i < (int)Format::Count; ++i) {
            if (strcmp(name, kFormats[i]) != 0) continue;
            const Range r = between(a, b);
            for (int row = r.a.row; row <= r.b.row; ++row)
                for (int col = r.a.col; col <= r.b.col; ++col) put(key(row, col), Text(input(row, col)), (Format)i);
        }
    }
    recalc();
    return true;
}

}  // namespace hb::sheet
