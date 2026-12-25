// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_calc_tape.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hb::calc {

bool Tape::resolve(std::string_view name, double *v, char *err, size_t n, void *ctx)
{
    const Tape &t = *static_cast<const Tape *>(ctx);
    char low[4] = {};
    if (name.empty() || name.size() > 3) return false;
    for (size_t i = 0; i < name.size(); ++i) low[i] = (char)tolower((unsigned char)name[i]);
    if (strcmp(low, "ans") == 0) {
        if (!t.haveAns_) snprintf(err, n, "no answer yet");
        *v = t.ans_;
        return t.haveAns_;
    }
    if (low[0] != 'm' || name.size() > 2 || (low[1] != 0 && !isdigit((unsigned char)low[1]))) return false;
    const int i = low[1] ? low[1] - '0' : kM;
    if (!t.haveMemory(i)) snprintf(err, n, i == kM ? "M is empty" : "m%d is empty", i);
    *v = t.memory(i);
    return t.haveMemory(i);
}

hb::expr::Result Tape::evaluate(std::string_view text) const
{
    hb::expr::Options o;
    o.degrees = degrees;
    o.resolve = resolve;
    o.ctx = const_cast<Tape *>(this);
    return hb::expr::evaluate(text, o);
}

hb::expr::Result Tape::enter(std::string_view text, int64_t utc)
{
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    const hb::expr::Result r = evaluate(text);
    if (!r.ok) return r;
    Sum s;
    s.expr.assign(text.data(), text.size());
    s.value = r.value;
    s.utc = utc;
    if (sums_.size() >= kKeep) sums_.erase(sums_.begin(), sums_.begin() + (long)(sums_.size() - kKeep + 1));
    sums_.push_back(std::move(s));
    ans_ = r.value;
    haveAns_ = true;
    return r;
}

Text Tape::repeat() const
{
    Text out;
    if (sums_.empty() || !haveAns_) return out;
    const Text &e = sums_.back().expr;
    const hb::expr::Result r = evaluate(std::string_view(e.data(), e.size()));
    if (!r.ok || r.lastOp == 0) return out;
    size_t at = r.rightAt;
    while (at < e.size() && e[at] == ' ') ++at;
    out = "ans ";
    if (r.lastOp == 'm') out += "mod";
    else out += r.lastOp;
    out += ' ';
    out.append(e, at, Text::npos);
    return out;
}

void Tape::clear() { sums_.clear(); }

void Tape::store(int i, double v)
{
    if (i < 0 || i > kM) return;
    mem_[i] = v;
    memSet_ = (uint16_t)(memSet_ | 1u << i);
}

void Tape::forget(int i)
{
    if (i < 0 || i > kM) return;
    mem_[i] = 0;
    memSet_ = (uint16_t)(memSet_ & ~(1u << i));
}

bool Tape::addToM(double v)
{
    const double s = memory(kM) + v;
    if (!std::isfinite(s)) return false;
    store(kM, s);
    return true;
}

// {"schema":1,"degrees":true,"keypad":true,"ans":59,"m":{"m":59,"m3":2},
//  "sums":[{"expr":"12.5*4","value":50,"utc":...}]}
Tape::Load Tape::fromJson(const char *text, size_t len)
{
    const hb::json::Doc doc = hb::json::parse(text, len);
    if (!doc || !cJSON_IsObject(doc.get())) return Load::Damaged;
    const int64_t schema = hb::json::schema(doc.get());
    if (schema > kSchema) return Load::Newer;
    if (schema < 1) return Load::Damaged;
    const auto flag = [&](const char *k) {
        return !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(doc.get(), k));  // on unless written false
    };
    const auto number = [](const cJSON *o, const char *k, double *v) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(o, k);
        if (!cJSON_IsNumber(n) || !std::isfinite(n->valuedouble)) return false;
        *v = n->valuedouble;
        return true;
    };
    Tape t;
    t.degrees = flag("degrees");
    t.keypad = flag("keypad");
    t.haveAns_ = number(doc.get(), "ans", &t.ans_);
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(doc.get(), "m");
    for (int i = 0; i <= kM; ++i) {
        char k[4] = "m";
        if (i < kM) k[1] = (char)('0' + i);
        double v;
        if (number(m, k, &v)) t.store(i, v);
    }
    const cJSON *a = hb::json::array(doc.get(), "sums");
    int skip = a ? cJSON_GetArraySize(a) - (int)kKeep : 0;
    const cJSON *e;
    if (a) cJSON_ArrayForEach(e, a)
    {
        if (skip-- > 0) continue;
        Sum s;
        const char *x = hb::json::str(e, "expr", "");
        if (x[0] == 0 || strlen(x) > hb::expr::kMaxLen || !number(e, "value", &s.value)) continue;
        s.expr = x;
        s.utc = hb::json::num(e, "utc", 0);
        t.sums_.push_back(std::move(s));
    }
    *this = std::move(t);
    return Load::Ok;
}

hb::json::Text Tape::toJson() const
{
    const hb::json::Doc doc(cJSON_CreateObject());
    if (!doc) return nullptr;
    cJSON *o = doc.get();
    hb::json::setNum(o, "schema", kSchema);
    hb::json::setBool(o, "degrees", degrees);
    hb::json::setBool(o, "keypad", keypad);
    if (haveAns_) hb::json::setNum(o, "ans", ans_);
    cJSON *m = cJSON_AddObjectToObject(o, "m");
    for (int i = 0; m && i <= kM; ++i) {
        char k[4] = "m";
        if (i < kM) k[1] = (char)('0' + i);
        if (haveMemory(i)) hb::json::setNum(m, k, mem_[i]);
    }
    cJSON *a = cJSON_AddArrayToObject(o, "sums");
    for (const Sum &s : sums_) {
        cJSON *e = cJSON_CreateObject();
        if (!e || !a) {
            cJSON_Delete(e);
            return nullptr;  // out of memory: a short file must not replace the good one
        }
        hb::json::setStr(e, "expr", s.expr.c_str());
        hb::json::setNum(e, "value", s.value);
        hb::json::setNum(e, "utc", (double)s.utc);
        cJSON_AddItemToArray(a, e);
    }
    return hb::json::print(o);
}

bool startsFromAns(char c) { return c != 0 && strchr("+-*/\\^%!", c) != nullptr; }

static bool inOperand(char c) { return isalnum((unsigned char)c) || c == '.'; }

Text toggleSign(std::string_view head)
{
    size_t end = head.size();
    while (end > 0 && head[end - 1] == ' ') --end;
    size_t at = end;  // where the operand starts
    while (at > 0 && (head[at - 1] == '%' || head[at - 1] == '!')) --at;
    if (at > 0 && head[at - 1] == ')') {
        int depth = 0;
        while (at > 0) {
            --at;
            if (head[at] == ')') ++depth;
            else if (head[at] == '(' && --depth == 0) break;
        }
    }
    while (at > 0 && inOperand(head[at - 1])) --at;  // a number, a name, a function's name
    // A minus just before is the operand's own sign when nothing it could
    // subtract from comes before it.
    size_t b = at;
    while (b > 0 && head[b - 1] == ' ') --b;
    bool own = false;
    if (b > 0 && head[b - 1] == '-') {
        size_t p = b - 1;
        while (p > 0 && head[p - 1] == ' ') --p;
        own = p == 0 || strchr("+-*/\\^(", head[p - 1]) != nullptr;
    }
    Text out;
    if (own) {
        out.append(head.data(), b - 1);
        out.append(head.data() + at, head.size() - at);
    } else {
        out.append(head.data(), at);
        out += '-';
        out.append(head.data() + at, head.size() - at);
    }
    return out;
}

bool needsTimesBefore(std::string_view head)
{
    while (!head.empty() && head.back() == ' ') head.remove_suffix(1);
    if (head.empty()) return false;
    const char c = head.back();
    if (head.size() >= 3 && (head.substr(head.size() - 3) == "mod")) return false;
    if (head.size() >= 2 && (head.substr(head.size() - 2) == "of")) return false;
    return inOperand(c) || c == ')' || c == '!' || c == '%';
}

}  // namespace hb::calc
