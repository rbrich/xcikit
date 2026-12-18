// test_lexer.cpp created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <xci/script/Lexer.h>

#include <catch2/catch_test_macros.hpp>
#include <magic_enum/magic_enum.hpp>
#include <ostream>

// Keep last! (contains global `using namespace xci::script`)
#include "testing.h"


struct ExpectedToken
{
    ExpectedToken(Token::Kind kind) : kind(kind) {}
    ExpectedToken(Token::Kind kind, uint8_t flags) : kind(kind), flags(flags) {}
    explicit ExpectedToken(Token token) : kind(token.kind), flags(token.flags) {}

    friend std::ostream& operator<<(std::ostream& out, const ExpectedToken& t) {
        out << magic_enum::enum_name(t.kind);
        if (t.flags) {
            out << '(';
            if (t.flags & Token::Flags::LeadingSpace)
                out << "<sp";
            if (t.flags & Token::Flags::LeadingNewline)
                out << "<nl";
            out << ')';
        }
        return out;
    }

    friend bool operator==(const ExpectedToken& lhs, const ExpectedToken& rhs) {
        return lhs.kind == rhs.kind && lhs.flags == rhs.flags;
    }

    Token::Kind kind;
    uint8_t flags = 0;
};


static std::vector<Token> lex(const std::string& text, std::vector<ExpectedToken> expected)
{
    CAPTURE(text);
    SourceManager src_man;
    auto tokens = lexer::tokenize({src_man, src_man.add_source("<input>", text)});
    const std::vector<ExpectedToken> actual(tokens.begin(), tokens.end());
    REQUIRE(actual == expected);
    return tokens;
}


#ifndef NDEBUG
TEST_CASE( "Analyze lexer grammar", "[script][lexer]" )
{
    REQUIRE(lexer::analyze_grammar() == 0);
}
#endif


TEST_CASE( "Lexer", "[script][lexer]" )
{
    using enum Token::Kind;
    constexpr auto sp = Token::Flags::LeadingSpace;
    constexpr auto nl = Token::Flags::LeadingNewline;

    SECTION("Keywords, operators and numbers") {
        lex("fun funny _1 Foo->Int a-1+2e-3 == 0xFF_u8 ** 0b10 != $", {
            Fun, {Identifier, sp}, {Identifier, sp}, {TypeName, sp}, Arrow, TypeName,
            {Identifier, sp}, Minus, Number, Plus, Number, {Equal, sp},
            {Number, sp}, {Power, sp}, {Number, sp}, {NotEqual, sp}, {Invalid, sp},
        });
    }

    SECTION("Literal source ranges are measured in bytes") {
        const std::string text = R"('ř' "a\n" b'x' b"abc" """raw""" b"""raw""")";
        const auto tokens = lex(text, {
            Char, {String, sp}, {Byte, sp}, {Bytes, sp}, {RawString, sp}, {RawBytes, sp},
        });
        size_t offset = 0;
        for (size_t i = 0; i < tokens.size(); ++i) {
            CHECK(tokens[i].offset == offset);
            offset += tokens[i].length;
            CHECK((offset == text.size() || text.at(offset) == ' '));
            ++offset;
        }
    }

    SECTION("Whitespace and statement separators") {
        lex("", {});
        lex(" /* comment */ // end", {});
        lex("a/*\n*/b\\\nc// comment\r\nd\n e;", {
            Identifier, {Identifier, sp}, {Identifier, sp},
            {Identifier, nl}, {Identifier, sp | nl}, Semicolon,
        });
    }

    SECTION("Token length must fit in 16 bits") {
        const auto tokens = lex(std::string(65535, 'a'), {Identifier});
        CHECK(tokens.front().length == 65535);
        CHECK_THROWS_EC(lex(std::string(65536, 'a'), {}), ParseError, "token too long", "<input>:1:1");
    }
}
