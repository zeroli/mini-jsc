#include "TestHarness.h"

#include <cstring>

// 用法：mjsc_tests [名字子串过滤]
int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0;
    for (auto& t : mt::registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        int before = mt::failures();
        t.fn();
        ++run;
        std::printf("%s %s\n", mt::failures() == before ? "[ OK ]" : "[FAIL]", t.name);
    }
    std::printf("%d tests, %d failures\n", run, mt::failures());
    return mt::failures() ? 1 : 0;
}
