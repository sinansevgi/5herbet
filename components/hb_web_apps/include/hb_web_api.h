#pragma once

// Web desk's requests and answers as JSON (docs/apps/web-apps.md §6, §7).
// Pure: no ESP-IDF beyond cJSON, no files; host-tested (tests/test_web_api.cpp).
//
// ...FromJson lays the fields that are there over `d`, which holds the record
// as it is (or a new one's defaults): what the page does not know stays. It
// returns null, or a sentence for the user — then `d` is not to be used.

#include "hb_agenda_query.h"
#include "hb_draft.h"
#include "hb_json.h"
#include "hb_sheet.h"

namespace hb::webapi {

const char *entryFromJson(const cJSON *j, hb::time::EntryDraft *d);
const char *todoFromJson(const cJSON *j, hb::time::TodoDraft *d);
const char *habitFromJson(const cJSON *j, hb::time::HabitDraft *d);
const char *noteFromJson(const cJSON *j, hb::time::NoteDraft *d);

// New objects; the caller owns them.
cJSON *toJson(const hb::time::EntryDraft &d);
cJSON *toJson(const hb::time::TodoDraft &d);
cJSON *toJson(const hb::time::HabitDraft &d);
cJSON *toJson(const hb::time::NoteDraft &d);
cJSON *toJson(const hb::time::AgendaRow &r);
// The preset names and which of them each kind of record offers.
cJSON *presets();

constexpr int kMaxDays = 42;
// "from" and "to" of a days request: valid, in order, at most kMaxDays.
bool dayRange(const char *from, const char *to, hb::time::LocalDate *a, hb::time::LocalDate *b);

// {"rows", "cols", "cells": [[row, col, input, shown, isNumber], …], "widths"}.
// `comma`: decimals are shown and typed with one (International).
cJSON *sheetToJson(const hb::sheet::Sheet &s, bool comma);
// [[row, col, input], …] into the sheet, all or none of them.
const char *cellsFromJson(const cJSON *cells, hb::sheet::Sheet *s, bool comma);

// UTF-8 as it should be, no control characters (`lines`: newline and tab are
// fine), shorter than `size` bytes.
bool cleanText(const char *s, size_t size, bool lines);

}  // namespace hb::webapi
