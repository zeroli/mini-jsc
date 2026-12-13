// 极简单元测试框架：TEST 宏自动注册，CHECK/CHECK_EQ 失败时记录但不终止。
#pragma once
#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace mt {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

inline int& failures() {
    static int f = 0;
    return f;
}

struct Registrar {
    Registrar(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};

template <class A, class B>
void checkEq(const A& a, const B& b, const char* ea, const char* eb, const char* file, int line) {
    if (!(a == b)) {
        std::ostringstream os;
        os << a << " vs " << b;
        std::printf("  FAIL %s:%d: %s == %s (%s)\n", file, line, ea, eb, os.str().c_str());
        ++failures();
    }
}

}  // namespace mt

#define MT_CAT2(a, b) a##b
#define MT_CAT(a, b) MT_CAT2(a, b)
#define TEST(name)                                                           \
    static void name();                                                      \
    static mt::Registrar MT_CAT(reg_, name)(#name, name);                    \
    static void name()
#define CHECK(c)                                                             \
    do {                                                                     \
        if (!(c)) {                                                          \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            ++mt::failures();                                                \
        }                                                                    \
    } while (0)
#define CHECK_EQ(a, b) mt::checkEq((a), (b), #a, #b, __FILE__, __LINE__)
