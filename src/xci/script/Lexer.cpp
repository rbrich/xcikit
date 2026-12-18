// Lexer.cpp created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Lexer.h"
#include "Error.h"
#include <xci/core/parser/unescape_rules.h>
#include <tao/pegtl.hpp>
#ifndef NDEBUG
#include <tao/pegtl/debug/analyze.hpp>
#endif

#include <limits>

namespace xci::script::lexer {

namespace {

using namespace tao::pegtl;
using namespace xci::core::parser::unescape;
using Kind = Token::Kind;

// Spaces and comments
struct LineComment: seq< two<'/'>, until<eolf> > {};
struct BlockComment: if_must< string<'/', '*'>, until< string<'*', '/'>, any > > {};
struct EscapedNewline: seq< one<'\\'>, eol> {};
struct Newline: sor<eol, LineComment> {};
struct Space: sor<space, EscapedNewline, BlockComment> {};

// Basic tokens
//                 (underscore* lower identifier_other* | underscore+ digit+)
struct Identifier: sor< seq<star<one<'_'>>, lower, star<identifier_other>>,
                        seq<plus<one<'_'>>, plus<digit>> > {};
struct TypeName: seq< upper, star< identifier_other > > {};

// Literals
template<class D> struct UPlus: seq< D, star<opt<one<'_'>>, D> > {};  // one or more digits D interleaved by underscores ('_')
struct Sign: one<'-','+'> {};
struct BinDigit : one< '0', '1' > {};
struct BinNum: seq<one<'b'>, UPlus<BinDigit>> {};
struct OctNum: if_must<one<'o'>, UPlus<odigit>> {};
struct DecNumFrac: seq< one<'.'>, opt<UPlus<digit>> > {};
struct DecNumExp: seq< one<'e'>, opt<Sign>, must<UPlus<digit>> > {};
struct DecNum: seq< UPlus<digit>, opt<DecNumFrac>, opt<DecNumExp> > {};
struct HexNum: if_must<one<'x'>, UPlus<xdigit>> {};
struct ZeroPrefixNum: seq< one<'0'>, sor<HexNum, OctNum, BinNum, DecNum> > {};
struct NumSuffix: sor<
        seq<one<'u'>, sor<one<'h', 'd', 'l', 'q'>, opt<digit, opt<digit>, opt<digit>>>>,
        seq<one<'i'>, seq<digit, opt<digit>, opt<digit>>>,
        seq<one<'f'>, opt<digit, opt<digit>, opt<digit>>>,
        one<'b', 'c', 'h', 'd', 'l', 'q'> > {};
// Leading signs are operators. Exponent signs belong to the number.
struct Number: seq< sor<ZeroPrefixNum, DecNum>, opt<opt<one<'_'>>, NumSuffix> > {};

struct Char: if_must< one<'\''>, StringChUni, one<'\''> > {};
struct StringContent: until< one<'"'>, StringChUni > {};
struct String: if_must< one<'"'>, StringContent > {};
struct EscapedQuotes: seq<one<'\\'>, three<'"'>, star<one<'"'>>> {};
struct RawStringCh: any {};
struct RawStringContent: until<three<'"'>, sor<EscapedQuotes, RawStringCh>> {};
struct RawString : if_must< three<'"'>, RawStringContent > {};
struct Byte: if_must< seq< one<'b'>, one<'\''> >, StringCh, one<'\''> > {};
struct BytesContent: until< one<'"'>, StringCh > {};
struct Bytes: if_must< seq< one<'b'>, one<'"'> >, BytesContent > {};
struct RawBytes: seq< one<'b'>, RawString > {};

template<Kind K, class Rule>
struct Emit: Rule {};

// Match byte literals before identifiers, raw strings before strings,
// and multi-character operators before their single-character prefixes.
struct Lexeme: sor<
        Emit<Kind::RawBytes, RawBytes>, Emit<Kind::Bytes, Bytes>, Emit<Kind::Byte, Byte>,
        Emit<Kind::RawString, RawString>, Emit<Kind::String, String>, Emit<Kind::Char, Char>,
        Emit<Kind::Number, Number>,
        Emit<Kind::Fun, TAO_PEGTL_KEYWORD("fun")>,
        Emit<Kind::Class, TAO_PEGTL_KEYWORD("class")>,
        Emit<Kind::Instance, TAO_PEGTL_KEYWORD("instance")>,
        Emit<Kind::Type, TAO_PEGTL_KEYWORD("type")>,
        Emit<Kind::Decl, TAO_PEGTL_KEYWORD("decl")>,
        Emit<Kind::With, TAO_PEGTL_KEYWORD("with")>,
        Emit<Kind::If, TAO_PEGTL_KEYWORD("if")>,
        Emit<Kind::Then, TAO_PEGTL_KEYWORD("then")>,
        Emit<Kind::Else, TAO_PEGTL_KEYWORD("else")>,
        Emit<Kind::Match, TAO_PEGTL_KEYWORD("match")>,
        Emit<Kind::True, TAO_PEGTL_KEYWORD("true")>,
        Emit<Kind::False, TAO_PEGTL_KEYWORD("false")>,
        Emit<Kind::Void, TAO_PEGTL_KEYWORD("void")>,
        Emit<Kind::Identifier, Identifier>, Emit<Kind::TypeName, TypeName>,
        Emit<Kind::Arrow, string<'-', '>'>>,
        Emit<Kind::Equal, string<'=', '='>>,
        Emit<Kind::NotEqual, string<'!', '='>>,
        Emit<Kind::LessEqual, string<'<', '='>>,
        Emit<Kind::GreaterEqual, string<'>', '='>>,
        Emit<Kind::ShiftLeft, string<'<', '<'>>,
        Emit<Kind::ShiftRight, string<'>', '>'>>,
        Emit<Kind::LogicalAnd, string<'&', '&'>>,
        Emit<Kind::LogicalOr, string<'|', '|'>>,
        Emit<Kind::Power, string<'*', '*'>>,
        Emit<Kind::Assign, one<'='>>,
        Emit<Kind::Less, one<'<'>>,
        Emit<Kind::Greater, one<'>'>>,
        Emit<Kind::Ampersand, one<'&'>>,
        Emit<Kind::Pipe, one<'|'>>,
        Emit<Kind::Caret, one<'^'>>,
        Emit<Kind::Plus, one<'+'>>,
        Emit<Kind::Minus, one<'-'>>,
        Emit<Kind::Star, one<'*'>>,
        Emit<Kind::Slash, one<'/'>>,
        Emit<Kind::Percent, one<'%'>>,
        Emit<Kind::Bang, one<'!'>>,
        Emit<Kind::Tilde, one<'~'>>,
        Emit<Kind::LParen, one<'('>>,
        Emit<Kind::RParen, one<')'>>,
        Emit<Kind::LBracket, one<'['>>,
        Emit<Kind::RBracket, one<']'>>,
        Emit<Kind::LBrace, one<'{'>>,
        Emit<Kind::RBrace, one<'}'>>,
        Emit<Kind::Comma, one<','>>,
        Emit<Kind::Dot, one<'.'>>,
        Emit<Kind::Colon, one<':'>>,
        Emit<Kind::Semicolon, one<';'>>,
        // Preserve unknown bytes for context-specific parser diagnostics.
        Emit<Kind::Invalid, any> > {};

struct Module: until<eof, sor<Newline, Space, Lexeme>> {};

struct State {
    const char* begin;
    std::vector<Token> tokens;
    uint8_t flags = 0;
};

template<class Rule>
struct Action: nothing<Rule> {};

template<>
struct Action<Space> {
    static void apply0(State& state) { state.flags |= Token::LeadingSpace; }
};

template<>
struct Action<Newline> {
    static void apply0(State& state) { state.flags |= Token::LeadingNewline; }
};

template<Kind K, class Rule>
struct Action<Emit<K, Rule>> {
    template<class Input>
    static void apply(const Input& in, State& state) {
        if (in.size() > std::numeric_limits<uint16_t>::max())
            throw tao::pegtl::parse_error("token too long", in.current_position());
        state.tokens.push_back(Token{
            .offset = uint32_t(in.begin() - state.begin),
            .length = uint16_t(in.size()),
            .kind = K,
            .flags = state.flags,
        });
        state.flags = 0;
    }
};

template<class Rule>
struct Control: normal<Rule> {
    static const char* errmsg;

    template<class Input>
    static void raise(const Input& in, State&) {
        throw tao::pegtl::parse_error(errmsg, in.current_position());
    }
};

template<> const char* Control<until< string<'*', '/'>, any >>::errmsg = "unterminated comment";
template<> const char* Control<UPlus<digit>>::errmsg = "expected digit";
template<> const char* Control<UPlus<odigit>>::errmsg = "expected oct digit";
template<> const char* Control<xdigit>::errmsg = "expected hex digit";
template<> const char* Control<UPlus<xdigit>>::errmsg = "expected hex digit";
template<> const char* Control<rep_min_max<1,6,xdigit>>::errmsg = "expected hex digit";
template<> const char* Control<StringCh>::errmsg = "invalid char literal";
template<> const char* Control<StringChUni>::errmsg = "invalid char literal";
template<> const char* Control<StringChEscSpec>::errmsg = "invalid escape sequence";
template<> const char* Control<StringChUniEscSpec>::errmsg = "invalid escape sequence";
template<> const char* Control<one<'}'>>::errmsg = "expected `}`";
template<> const char* Control<one<'\''>>::errmsg = "expected `'`";
template<> const char* Control<StringContent>::errmsg = "unclosed string literal";
template<> const char* Control<BytesContent>::errmsg = "unclosed bytes literal";
template<> const char* Control<RawStringContent>::errmsg = "unclosed raw string literal";
template<class Rule> const char* Control<Rule>::errmsg = "invalid token";

} // namespace


std::vector<Token> tokenize(SourceRef src)
{
    const auto& source = src.source();
    if (source.size() > std::numeric_limits<uint32_t>::max())
        throw xci::script::parse_error("source too large");

    using Input = tao::pegtl::text_view_input<tao::pegtl::ascii::scan::lf_crlf, char, SourceRef>;
    Input in(src, source.data(), source.size());
    State state{source.data()};
    try {
        tao::pegtl::parse<Module, Action, Control>(in, state);
    } catch (const tao::pegtl::parse_error<Input::error_position_t>& e) {
        SourceLocation loc;
        loc.load(in, e.position_object());
        throw xci::script::parse_error(e.message(), loc);
    }
    return std::move(state.tokens);
}


#ifndef NDEBUG
size_t analyze_grammar()
{
    return tao::pegtl::analyze<Module>(1);
}
#endif


} // namespace xci::script::lexer
