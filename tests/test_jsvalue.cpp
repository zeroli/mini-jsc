#include "TestHarness.h"
#include "runtime/JSValue.h"

using namespace JSC;

TEST(jsvalue_special_constants_match_jsc) {
    CHECK_EQ(JSValue::undefined().bits(), 0x0aull);
    CHECK_EQ(JSValue::null().bits(), 0x02ull);
    CHECK_EQ(JSValue::boolean(true).bits(), 0x07ull);
    CHECK_EQ(JSValue::boolean(false).bits(), 0x06ull);
    CHECK(JSValue::undefined().isUndefinedOrNull());
    CHECK(JSValue::null().isUndefinedOrNull());
    CHECK(!JSValue::undefined().isCell());
    CHECK(JSValue::boolean(false).isBoolean());
}

TEST(jsvalue_int32_and_double) {
    JSValue i = JSValue::int32(-5);
    CHECK(i.isInt32() && i.isNumber());
    CHECK_EQ(i.asInt32(), -5);
    CHECK_EQ(i.bits(), 0xfffe0000fffffffbull);
    JSValue d = JSValue::number(1.5);
    CHECK(d.isDouble() && !d.isInt32() && !d.isCell());
    CHECK_EQ(d.asDouble(), 1.5);
    CHECK(JSValue::number(3.0).isInt32());
    CHECK(JSValue::number(-0.0).isDouble());  // -0 不能编码成 int32
    JSValue nan = JSValue::number(std::nan(""));
    CHECK(nan.isDouble() && std::isnan(nan.asDouble()));
}

TEST(jsvalue_cell_pointer) {
    alignas(16) static char fake[16];
    JSValue c = JSValue::cell(reinterpret_cast<JSCell*>(fake));
    CHECK(c.isCell() && !c.isNumber());
    CHECK(c.asCell() == reinterpret_cast<JSCell*>(fake));
}

TEST(number_to_string) {
    CHECK_EQ(numberToString(42), std::string("42"));
    CHECK_EQ(numberToString(0.1), std::string("0.1"));
    CHECK_EQ(numberToString(1.0 / 3), std::string("0.3333333333333333"));
    CHECK_EQ(numberToString(-0.0), std::string("0"));
    CHECK_EQ(numberToString(1.0 / 0), std::string("Infinity"));
}
