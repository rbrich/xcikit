// test_lexer.cpp created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <xci/script/Lexer.h>
#include <xci/script/TypeInfo.h>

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
    Lexer lexer{{src_man, src_man.add_source("<input>", text)}};
    const auto tokens = lexer.tokenize();
    const std::vector<ExpectedToken> actual(tokens.begin(), tokens.end());
    REQUIRE(actual == expected);
    return {tokens.begin(), tokens.end()};
}


#ifndef NDEBUG
TEST_CASE( "Analyze lexer grammar", "[script][lexer]" )
{
    REQUIRE(Lexer::analyze_grammar() == 0);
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
            {Identifier, sp}, Minus, Integer, Plus, Float, {Equal, sp},
            {Integer, sp}, {Power, sp}, {Integer, sp}, {NotEqual, sp}, {Invalid, sp},
        });
    }

    SECTION("Closing angle brackets remain separate from operators") {
        lex(">= >> >== >>= >>> <= <<", {
            Greater, Assign, {Greater, sp}, Greater, {Greater, sp}, Equal,
            {Greater, sp}, Greater, Assign, {Greater, sp}, Greater, Greater,
            {LessEqual, sp}, {ShiftLeft, sp},
        });
    }

    SECTION("Whitespace and statement separators") {
        lex("", {});
        lex(" /* comment */ // end", {});
        lex("a/*\n*/b\\\nc// comment\r\nd\n e;", {
            Identifier, {Identifier, sp}, {Identifier, sp},
            {Identifier, nl}, {Identifier, sp | nl}, Semicolon,
        });
    }

    SECTION("Compiler and highlighter agree on numeric kinds") {
        const std::string text = "0x1ef 0b10 1_000 42u8 3. 1.25 1e-2 2f 3_f32 4.5e+2f64 7";
        const auto tokens = lex(text, {
            Integer, {Integer, sp}, {Integer, sp}, {Integer, sp}, {Float, sp}, {Float, sp},
            {Float, sp}, {Float, sp}, {Float, sp}, {Float, sp}, {Integer, sp},
        });
        const auto highlighted = Lexer::tokenize_for_highlighting(text);
        REQUIRE(highlighted.size() == tokens.size());
        for (size_t i = 0; i < tokens.size(); ++i)
            CHECK(ExpectedToken(highlighted[i]) == ExpectedToken(tokens[i]));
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

    SECTION("Token length must fit in 16 bits") {
        const auto tokens = lex(std::string(65535, 'a'), {Identifier});
        CHECK(tokens.front().length == 65535);
        CHECK_THROWS_EC(lex(std::string(65536, 'a'), {}), ParseError, "token too long", "<input>:1:1");
    }
}


TEST_CASE( "Decoded literals by source offset", "[script][lexer]" )
{
    SourceManager sources;
    const std::string text = R"(name -9223372036854775808 +1.25e-2f32 "a\n\u{159}" 0xFF_u8 b'\x42' b"\0x" b"""raw""")";
    Lexer lexer{{sources, sources.add_source("<input>", text)}};
    const auto tokens = lexer.tokenize();
    REQUIRE(tokens.size() == 10);

    // Parser backtracking can revisit literals in any order.
    const auto& str = lexer.literal(tokens[5].offset);
    CHECK(str.type == Type::String);
    CHECK(std::get<std::string>(str.content) == "a\nř");
    CHECK(std::get<std::string>(lexer.literal(tokens[9].offset).content) == "raw");
    CHECK(std::get<std::string>(lexer.literal(tokens[8].offset).content) == std::string("\0x", 2));
    CHECK(std::get<std::string>(lexer.literal(tokens[7].offset).content) == "B");

    const auto& integer = lexer.literal(tokens[2].offset);
    CHECK(integer.offset == text.find("922"));
    CHECK(integer.type == Type::Int64);
    CHECK(std::get<uint64_t>(integer.content) == (uint64_t(1) << 63));
    const auto& decimal = lexer.literal(tokens[4].offset);
    CHECK(decimal.type == Type::Float32);
    CHECK(std::get<double>(decimal.content) == 0.0125);
    const auto& byte = lexer.literal(tokens[6].offset);
    CHECK(byte.type == Type::UInt8);
    CHECK(std::get<uint64_t>(byte.content) == 255);
    CHECK(&lexer.literal(str.offset) == &str);

    const auto again = lexer.tokenize();
    REQUIRE(again.size() == 10);
    CHECK(std::get<std::string>(lexer.literal(again[5].offset).content) == "a\nř");
}
