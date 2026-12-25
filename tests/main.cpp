// Host test runner: `hbtests [filter]` runs every test whose name contains
// the filter. Exit status is non-zero if any check failed or nothing ran.

#include <cstring>
#include <vector>

#include "harness.h"

namespace hbtest {

struct Entry {
    const char *name;
    TestFn fn;
};

static std::vector<Entry> &registry()
{
    static std::vector<Entry> tests;
    return tests;
}

static int failures = 0;
static const char *current = nullptr;

Registrar::Registrar(const char *name, TestFn fn) { registry().push_back({name, fn}); }

void fail(const char *file, int line, const std::string &what)
{
    ++failures;
    std::printf("  FAIL %s  %s:%d\n      %s\n", current, file, line, what.c_str());
}

}  // namespace hbtest

int main(int argc, char **argv)
{
    const char *filter = argc > 1 ? argv[1] : "";
    int ran = 0;
    int failedTests = 0;
    for (const auto &t : hbtest::registry()) {
        if (std::strstr(t.name, filter) == nullptr) continue;
        hbtest::current = t.name;
        int before = hbtest::failures;
        t.fn();
        ++ran;
        if (hbtest::failures != before) ++failedTests;
    }
    if (ran == 0) {
        std::printf("no tests match \"%s\"\n", filter);
        return 1;
    }
    std::printf("%d test%s, %d failed\n", ran, ran == 1 ? "" : "s", failedTests);
    return failedTests == 0 ? 0 : 1;
}
