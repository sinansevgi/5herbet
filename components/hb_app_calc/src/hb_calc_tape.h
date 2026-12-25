#pragma once

// The tape: the sums worked out, the memories, the last answer, and their
// file (docs/apps/calc.md §6, §7). Pure (tests/ builds it). Not thread-safe:
// the app keeps it under its mutex.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_expr.h"
#include "hb_json.h"

namespace hb::calc {

// Text in PSRAM on the device (it grows with the user's data).
using Text = std::basic_string<char, std::char_traits<char>, hb::json::Allocator<char>>;

constexpr size_t kKeep = 200;  // R10
constexpr int kStores = 10;    // m0-m9
constexpr int kM = kStores;    // the one M's index among the memories
constexpr int kSchema = 1;

struct Sum {
    Text expr;
    double value = 0;
    int64_t utc = 0;
};

class Tape {
public:
    // Works `text` out with ans, m and m0-m9; changes nothing.
    hb::expr::Result evaluate(std::string_view text) const;
    // The same, and on success the sum goes on the tape and becomes ans.
    hb::expr::Result enter(std::string_view text, int64_t utc);
    // What Enter on an empty line does again: "ans * 1.18"; empty when the
    // last sum has no last operation (R8).
    Text repeat() const;

    size_t size() const { return sums_.size(); }
    const Sum &operator[](size_t i) const { return sums_[i]; }  // 0 = oldest
    void clear();  // the sums; ans and the memories stay

    bool haveAns() const { return haveAns_; }
    double ans() const { return ans_; }

    bool haveMemory(int i) const { return i >= 0 && i <= kM && (memSet_ >> i & 1); }
    double memory(int i) const { return haveMemory(i) ? mem_[i] : 0; }
    void store(int i, double v);
    void forget(int i);
    bool addToM(double v);  // M+ (M- with -v); false when the sum is too large

    bool degrees = true;
    bool keypad = true;

    enum class Load { Ok, Damaged, Newer };
    // Replaces everything; on Damaged or Newer the tape stays as it was.
    Load fromJson(const char *text, size_t len);
    hb::json::Text toJson() const;

private:
    static bool resolve(std::string_view name, double *v, char *err, size_t n, void *ctx);
    hb::json::Vec<Sum> sums_;
    double ans_ = 0;
    bool haveAns_ = false;
    double mem_[kStores + 1] = {};
    uint16_t memSet_ = 0;
};

// Typing on an empty line: an operator carries on from the last answer (R9),
// so "ans" goes before it. True for + - * / \ ^ % ! when there is an answer.
bool startsFromAns(char c);

// The +/- key: turns the sign of the last number, name or bracket of `head`
// (the line up to the cursor); with none there, puts or takes a minus.
Text toggleSign(std::string_view head);

// Putting a value in after a number, name or closing bracket needs a sign
// between, or "5" and "19" would read 519.
bool needsTimesBefore(std::string_view head);

}  // namespace hb::calc
