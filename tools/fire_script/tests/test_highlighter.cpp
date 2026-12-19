#include "../Highlighter.h"
#include <xci/script/Lexer.h>

#include <catch2/catch_test_macros.hpp>

using xci::core::TermCtl;
using xci::script::Lexer;
using xci::script::Token;
using xci::script::tool::Highlighter;


TEST_CASE("Highlighting incomplete input", "[script][highlighter]")
{
    TermCtl term(1, TermCtl::IsTty::Never);
    Highlighter highlighter(term);
    auto check = [&](std::string_view input, bool open) {
        CAPTURE(input);
        const auto result = highlighter.highlight(input, 0);
        CHECK(result.highlighted_input == input);
        CHECK(result.is_open == open);
    };
    check("", false);
    check("{ [1, (2)]", true);
    check("{ [1, (2)] }", false);
    check("(]", false);
    check(") [", true);
    check("1 + / 2", false);
    check("/* ( */ // [\n()", false);
    check("/* unfinished [", false);
    check(R"("unfinished [)", false);
    check(R"(b"unfinished [)", false);
    check(R"('()", false);
    check(R"("""unfinished [)", true);
    check(R"(b"""unfinished [)", true);
    check(R"("""([)]""")", false);
    check(R"("\z(" [)", true);
    check(R"("unfinished [)" "\n()", false);
    check(R"(b"""abc""" ( )", true);
    check(std::string("/*") + std::string(70000, '('), false);
    check("0x [", true);
    check("1e+ (", true);
    check("0o9 /* ] */", false);
    check(".df name", false);
    check("ř @ fun\n", false);
}


TEST_CASE("Highlight token spans", "[script][highlighter]")
{
    using K = Token::Kind;
    const std::string_view input = R"(0x /* ( */ 1e-2 42 3f32 "oops[)";
    const auto tokens = Lexer::tokenize_for_highlighting(input);
    REQUIRE(tokens.size() == 6);
    CHECK(tokens[0].kind == K::Invalid);
    CHECK(tokens[0].length == 2);
    CHECK(tokens[1].kind == K::Comment);
    CHECK(tokens[2].kind == K::Float);
    CHECK(tokens[3].kind == K::Integer);
    CHECK(tokens[4].kind == K::Float);
    CHECK(tokens[5].kind == K::Invalid);
    CHECK(input.substr(tokens[5].offset, tokens[5].length) == R"("oops[)");

    for (const std::string_view literal : {"1.2e", "1.2e+", "1.2e-", "1.e", "1_000.2_5e+", "1e-"}) {
        CAPTURE(literal);
        const auto text = std::string(literal) + " 42";
        const auto recovered = Lexer::tokenize_for_highlighting(text);
        REQUIRE(recovered.size() == 2);
        CHECK(recovered[0].kind == K::Invalid);
        CHECK(recovered[0].offset == 0);
        CHECK(recovered[0].length == literal.size());
        CHECK(recovered[1].kind == K::Integer);
        CHECK(recovered[1].offset == literal.size() + 1);
        CHECK(recovered[1].length == 2);
    }
}


TEST_CASE("Highlight matching brackets under the cursor", "[script][highlighter]")
{
    TermCtl term(1, TermCtl::IsTty::Always);
    REQUIRE(term.is_tty());
    Highlighter highlighter(term);
    const auto highlight = [&](unsigned cursor) {
        return highlighter.highlight(R"((["("]))", cursor).highlighted_input;
    };
    CHECK(highlight(0) == highlight(6));
    CHECK(highlight(1) == highlight(5));
    CHECK(highlight(0) != highlight(1));
    CHECK(highlight(3) == highlight(7));
    CHECK(highlight(0) != highlight(7));
}


TEST_CASE("Highlight REPL commands and type names", "[script][highlighter]")
{
    using Color = TermCtl::Color;
    TermCtl term(1, TermCtl::IsTty::Always);
    REQUIRE(term.is_tty());
    Highlighter highlighter(term);
    const auto highlight = [&](std::string_view input) {
        return highlighter.highlight(input, input.size()).highlighted_input;
    };
    CHECK(highlight(".help").find(term.fg(Color::BrightYellow).seq()) != std::string::npos);
    CHECK(highlight(".bogus").find(term.fg(Color::BrightRed).seq()) != std::string::npos);
    CHECK(highlight("x.help") == "x.help");
    for (const auto* name : {"Void", "Bool", "Byte", "Char", "UInt", "Int", "Int32", "Int64",
                             "Float", "Float32", "Float64", "String"}) {
        CAPTURE(name);
        CHECK(highlight(name).starts_with(term.fg(Color::BrightYellow).seq()));
    }
    for (const auto* name : {"Custom", "Int32Pair", "StringView"}) {
        CAPTURE(name);
        CHECK(highlight(name).starts_with(term.fg(Color::Yellow).seq()));
    }
    CHECK(highlight("void").starts_with(term.fg(Color::BrightBlue).seq()));
    CHECK(highlight(R"("partial)").find(term.mode(TermCtl::Mode::Underline).seq()) != std::string::npos);
}
