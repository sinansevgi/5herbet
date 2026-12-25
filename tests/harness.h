#pragma once

// A tiny test harness — no external framework.
//
//   TEST(group_name) { CHECK(x == 1); CHECK_EQ(a, b); }
//
// Tests register themselves at static-init time; tests/main.cpp runs those
// whose name contains the filter given on the command line. A failing CHECK
// records the failure and the test carries on, so one run shows every miss.

#include <cstdio>
#include <sstream>
#include <string>

namespace hbtest {

using TestFn = void (*)();

struct Registrar {
    Registrar(const char *name, TestFn fn);
};

// Records a failure against the running test.
void fail(const char *file, int line, const std::string &what);

template <typename A, typename B>
void checkEq(const A &a, const B &b, const char *aText, const char *bText, const char *file,
             int line)
{
    if (a == b) return;
    std::ostringstream os;
    os << aText << " == " << bText << "\n      left:  " << a << "\n      right: " << b;
    fail(file, line, os.str());
}

}  // namespace hbtest

#define HB_CAT2(a, b) a##b
#define HB_CAT(a, b) HB_CAT2(a, b)

#define TEST(name)                                                         \
    static void HB_CAT(test_, name)();                                     \
    static ::hbtest::Registrar HB_CAT(reg_, name)(#name, &HB_CAT(test_, name)); \
    static void HB_CAT(test_, name)()

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) ::hbtest::fail(__FILE__, __LINE__, #cond);      \
    } while (0)

#define CHECK_EQ(a, b) ::hbtest::checkEq((a), (b), #a, #b, __FILE__, __LINE__)
