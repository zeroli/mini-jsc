#include "TestHarness.h"
#include "parser/Parser.h"

using namespace JSC;

static std::string P(const char* src) {
    auto f = parse(src);
    std::string s;
    for (auto& n : f->body) s += (s.empty() ? "" : " ") + dumpAST(n.get());
    return s;
}

TEST(parser_precedence) {
    CHECK_EQ(P("1 + 2 * 3 - 4;"), std::string("(- (+ 1 (* 2 3)) 4)"));
    CHECK_EQ(P("a = b = c || d && e;"), std::string("(= a (= b (|| c (&& d e))))"));
    CHECK_EQ(P("-x * !y"), std::string("(* (- x) (! y))"));
    CHECK_EQ(P("a < b == c"), std::string("(== (< a b) c)"));
    CHECK_EQ(P("x ? 1 : 2"), std::string("(? x 1 2)"));
}

TEST(parser_member_call_new) {
    CHECK_EQ(P("a.b[c](1, 2).d"), std::string("(. (call ([] (. a b) c) 1 2) d)"));
    CHECK_EQ(P("new Foo.Bar(1)"), std::string("(new (. Foo Bar) 1)"));
    CHECK_EQ(P("i++; --j"), std::string("(post++ i) (pre-- j)"));
    CHECK_EQ(P("x += {a: 1, 'b': [1, 2]}"), std::string("(+= x (object (a 1) (b (array 1 2))))"));
}

TEST(parser_statements_and_asi) {
    CHECK_EQ(P("var a = 1, b\nif (a) b = 2; else { b = 3 }"),
             std::string("(var (a 1) (b _)) (if a (= b 2) (block (= b 3)))"));
    CHECK_EQ(P("for (var i = 0; i < 3; i++) continue;"),
             std::string("(for (var (i 0)) (< i 3) (post++ i) (continue))"));
    CHECK_EQ(P("try { throw 1 } catch (e) { } finally { }"),
             std::string("(try (block (throw 1)) e (block) (block))"));
}

TEST(parser_functions_and_hoisting) {
    auto f = parse("var x; function g(a, b) { var y; return a\n+ b } var h = function() {};");
    CHECK_EQ(f->vars.size(), size_t(3));  // x, g, h
    CHECK_EQ(f->functions.size(), size_t(1));
    auto& g = f->functions[0];
    CHECK_EQ(g->params.size(), size_t(2));
    CHECK_EQ(g->vars.size(), size_t(1));
    // return 后换行仍然继续解析 a + b（因为 a 与 return 在同一行）
    CHECK_EQ(dumpAST(*g), std::string("(function g (a b) (var (y _)) (return (+ a b)))"));
}

TEST(parser_syntax_errors) {
    const char* bad[] = {"1 = 2", "var", "if (x", "a b", "try {}", "f(1,"};
    for (auto s : bad) {
        bool threw = false;
        try { parse(s); } catch (SyntaxError&) { threw = true; }
        CHECK(threw);
    }
}
