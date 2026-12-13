#include "TestHarness.h"
#include "parser/Lexer.h"

using namespace JSC;

TEST(lexer_basic_tokens) {
    auto t = Lexer("var x = 0x10 + 1.5; // c\n x >>>= y").tokenize();
    CHECK(t[0].type == Tok::Var);
    CHECK(t[1].type == Tok::Identifier && t[1].text == "x");
    CHECK(t[2].type == Tok::Assign);
    CHECK(t[3].type == Tok::Number && t[3].number == 16);
    CHECK(t[5].number == 1.5);
    CHECK(t[7].newlineBefore && t[7].line == 2);
    CHECK(t[8].type == Tok::UShr);
}

TEST(lexer_strings_and_comments) {
    auto t = Lexer("/* a\nb */ 'he\\'llo\\n' === \"x\"").tokenize();
    CHECK(t[0].type == Tok::String && t[0].text == "he'llo\n");
    CHECK(t[0].newlineBefore);
    CHECK(t[1].type == Tok::StrictEq);
    CHECK(t[3].type == Tok::End);
}

TEST(lexer_errors) {
    bool threw = false;
    try { Lexer("'abc").tokenize(); } catch (SyntaxError&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { Lexer("a # b").tokenize(); } catch (SyntaxError&) { threw = true; }
    CHECK(threw);
}
