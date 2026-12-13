#include "runtime/JSValue.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace JSC {

std::string numberToString(double d) {
    if (std::isnan(d)) return "NaN";
    if (std::isinf(d)) return d > 0 ? "Infinity" : "-Infinity";
    if (d == 0) return "0";  // -0 也打印成 "0"
    if (std::fabs(d) < 1e21 && d == std::floor(d)) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.0f", d);
        return buf;
    }
    // 依次尝试 1..17 位有效数字，找到第一个能精确往返的表示
    char buf[40];
    for (int p = 1; p <= 17; ++p) {
        std::snprintf(buf, sizeof buf, "%.*g", p, d);
        if (std::strtod(buf, nullptr) == d) break;
    }
    return buf;
}

}  // namespace JSC
