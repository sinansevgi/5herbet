#include "hb_clipboard.h"

#include "hb_json.h"

namespace hb::clipboard {

static hb::json::Vec<char> s_text;

void set(std::string_view text) { s_text.assign(text.begin(), text.end()); }

std::string_view get() { return {s_text.data(), s_text.size()}; }

}  // namespace hb::clipboard
