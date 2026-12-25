// The Calc tape (docs/apps/calc.md R8-R10, §6).

#include <cmath>
#include <cstring>
#include <string>

#include "hb_calc_tape.h"
#include "harness.h"

using namespace hb::calc;

static std::string s(const Text &t) { return std::string(t.data(), t.size()); }

TEST(calc_tape_repeat_and_ans)
{
    Tape t;
    CHECK(!t.haveAns());
    CHECK(strcmp(t.evaluate("ans*2").error, "no answer yet") == 0);
    CHECK_EQ(s(t.repeat()), std::string());
    CHECK(t.enter(" 12.5*4 ", 1).ok);
    CHECK_EQ(s(t[0].expr), std::string("12.5*4"));
    CHECK_EQ(t.ans(), 50.0);
    CHECK(t.enter("ans * 1.18", 2).ok);
    CHECK_EQ(t.ans(), 59.0);
    CHECK_EQ(s(t.repeat()), std::string("ans * 1.18"));
    CHECK(t.enter("200+10%", 3).ok);
    CHECK_EQ(s(t.repeat()), std::string("ans + 10%"));
    CHECK(t.enter(s(t.repeat()), 4).ok);
    CHECK(std::fabs(t.ans() - 242) < 1e-9);
    CHECK_EQ(s(t.repeat()), std::string("ans + 10%"));
    CHECK(t.enter("17 mod 5", 5).ok);
    CHECK_EQ(s(t.repeat()), std::string("ans mod 5"));
    CHECK(t.enter("sqrt(2)", 6).ok);
    CHECK_EQ(s(t.repeat()), std::string());
    const size_t n = t.size();
    CHECK(!t.enter("1/0", 7).ok);  // nothing goes on the tape
    CHECK_EQ(t.size(), n);
    CHECK(startsFromAns('*'));
    CHECK(startsFromAns('-'));
    CHECK(!startsFromAns('5'));
    CHECK(!startsFromAns('('));
    CHECK(!startsFromAns(0));
}

TEST(calc_tape_memories)
{
    Tape t;
    CHECK(strcmp(t.evaluate("m").error, "M is empty") == 0);
    CHECK(strcmp(t.evaluate("m3+1").error, "m3 is empty") == 0);
    CHECK(strcmp(t.evaluate("mx").error, "unknown name: mx") == 0);
    CHECK(t.addToM(5));
    CHECK(t.addToM(-2));
    t.store(3, 7);
    CHECK_EQ(t.evaluate("m*m3").value, 21.0);
    CHECK_EQ(t.evaluate("M3").value, 7.0);
    CHECK(!t.addToM(INFINITY));
    CHECK_EQ(t.memory(kM), 3.0);
    t.forget(kM);
    CHECK(!t.haveMemory(kM));
    CHECK(t.haveMemory(3));
}

TEST(calc_tape_keep_200)
{
    Tape t;
    for (int i = 0; i < 205; ++i) CHECK(t.enter(std::to_string(i), i).ok);
    CHECK_EQ(t.size(), kKeep);
    CHECK_EQ(t[0].value, 5.0);
    CHECK_EQ(t[kKeep - 1].value, 204.0);
    t.clear();
    CHECK_EQ(t.size(), (size_t)0);
    CHECK_EQ(t.ans(), 204.0);  // the answer stays
}

TEST(calc_tape_file_roundtrip)
{
    Tape t;
    t.enter("1/3", 1798000000);
    t.enter("ans*3e200", 1798000001);
    t.store(3, 0.1);
    t.addToM(59);
    t.degrees = false;
    t.keypad = false;
    const auto text = t.toJson();
    CHECK(text != nullptr);
    Tape u;
    CHECK(u.fromJson(text.get(), strlen(text.get())) == Tape::Load::Ok);
    CHECK_EQ(u.size(), (size_t)2);
    CHECK_EQ(u[0].value, 1.0 / 3);  // to the last bit
    CHECK_EQ(u[1].utc, (int64_t)1798000001);
    CHECK_EQ(s(u[1].expr), std::string("ans*3e200"));
    CHECK_EQ(u.ans(), t.ans());
    CHECK_EQ(u.memory(3), 0.1);
    CHECK_EQ(u.memory(kM), 59.0);
    CHECK(!u.haveMemory(0));
    CHECK(!u.degrees);
    CHECK(!u.keypad);
}

TEST(calc_tape_file_damaged_or_newer)
{
    Tape t;
    t.enter("5", 1);
    const auto load = [&](const char *x) { return t.fromJson(x, strlen(x)); };
    CHECK(load("{\"schema\":1,\"sums\":[") == Tape::Load::Damaged);
    CHECK(load("[]") == Tape::Load::Damaged);
    CHECK(load("{}") == Tape::Load::Damaged);
    CHECK(load("{\"schema\":2}") == Tape::Load::Newer);
    CHECK_EQ(t.size(), (size_t)1);  // untouched
    CHECK(load("{\"schema\":1,\"sums\":[{\"expr\":\"1\"},{\"expr\":\"2\",\"value\":2},7]}") == Tape::Load::Ok);
    CHECK_EQ(t.size(), (size_t)1);  // the one row that is whole
    CHECK(t.degrees);
    CHECK(!t.haveAns());
}

TEST(calc_toggle_sign)
{
    const auto f = [](const char *x) { return s(toggleSign(x)); };
    CHECK_EQ(f(""), std::string("-"));
    CHECK_EQ(f("-"), std::string(""));
    CHECK_EQ(f("5"), std::string("-5"));
    CHECK_EQ(f("-5"), std::string("5"));
    CHECK_EQ(f("5*3"), std::string("5*-3"));
    CHECK_EQ(f("5*-3"), std::string("5*3"));
    CHECK_EQ(f("5-3"), std::string("5--3"));
    CHECK_EQ(f("5--3"), std::string("5-3"));
    CHECK_EQ(f("5+"), std::string("5+-"));
    CHECK_EQ(f("5+-"), std::string("5+"));
    CHECK_EQ(f("2*(3+4)"), std::string("2*-(3+4)"));
    CHECK_EQ(f("2*sin(30)"), std::string("2*-sin(30)"));
    CHECK_EQ(f("200+10%"), std::string("200+-10%"));
    CHECK_EQ(f("ans"), std::string("-ans"));
    CHECK_EQ(f("(5"), std::string("(-5"));
    CHECK_EQ(f(")"), std::string("-)"));  // not a sum: only no crash
}

TEST(calc_value_after_a_number)
{
    CHECK(!needsTimesBefore(""));
    CHECK(!needsTimesBefore("5+"));
    CHECK(!needsTimesBefore("sin("));
    CHECK(!needsTimesBefore("7 mod "));
    CHECK(!needsTimesBefore("15% of "));
    CHECK(needsTimesBefore("5"));
    CHECK(needsTimesBefore("(1+2)"));
    CHECK(needsTimesBefore("pi "));
    CHECK(needsTimesBefore("10%"));
}
