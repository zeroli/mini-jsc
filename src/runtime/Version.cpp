// 版本信息：保证 mjsc 静态库从第一步起就至少有一个编译单元。
#include "runtime/Version.h"

namespace JSC {
const char* engineVersion() { return "mini-jsc 0.1"; }
}
