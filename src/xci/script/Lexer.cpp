// Lexer.cpp created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Lexer.h"
#include "Error.h"
#include "TypeInfo.h"
#include <xci/core/parser/raw_string.h>
#include <xci/core/parser/unescape_rules.h>

#include <tao/pegtl.hpp>

#ifndef NDEBUG
#include <tao/pegtl/debug/analyze.hpp>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <sstream>
#include <utility>

namespace xci::script {

namespace lexer {
namespace {

using namespace tao::pegtl;
using namespace xci::core::parser::unescape;
using ValueType = xci::script::Type;
using Kind = Token::Kind;

// Spaces and comments
struct LineComment: seq< two<'/'>, until<eolf> > {};
struct BlockComment: if_must< string<'/', '*'>, until< string<'*', '/'>, any > > {};
struct EscapedNewline: seq< one<'\\'>, eol> {};
struct Newline: eol {};
struct Space: space {};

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
struct DecNumMantissa: seq< UPlus<digit>, opt<DecNumFrac> > {};
struct DecNumExpPrefix: seq< one<'e'>, opt<Sign> > {};
struct DecNumExp: seq< DecNumExpPrefix, must<UPlus<digit>> > {};
struct DecNum: seq< DecNumMantissa, opt<DecNumExp> > {};
struct HexNum: if_must<one<'x'>, UPlus<xdigit>> {};
struct ZeroPrefixNum: seq< one<'0'>, sor<HexNum, OctNum, BinNum, DecNum> > {};
struct FloatSuffix: seq<one<'f'>, opt<digit, opt<digit>, opt<digit>>> {};
struct NumSuffix: sor<
        seq<one<'u'>, sor<one<'h', 'd', 'l', 'q'>, opt<digit, opt<digit>, opt<digit>>>>,
        seq<one<'i'>, seq<digit, opt<digit>, opt<digit>>>,
        FloatSuffix,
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
// Always emit '>' separately so it can close type arguments before an operator.
struct Lexeme: sor<
        Emit<Kind::RawBytes, RawBytes>, Emit<Kind::Bytes, Bytes>, Emit<Kind::Byte, Byte>,
        Emit<Kind::RawString, RawString>, Emit<Kind::String, String>, Emit<Kind::Char, Char>,
        Number,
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
        Emit<Kind::ShiftLeft, string<'<', '<'>>,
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

struct Item: sor<Newline, Space, EscapedNewline, LineComment, BlockComment, Lexeme> {};
struct Module: until<eof, Item> {};

// Recover at the start of the failed token. Keep brackets inside unfinished
// literals and comments out of the REPL's bracket matching.
template<char Quote>
struct InvalidQuoted: seq<one<Quote>, until<sor<one<Quote>, at<eolf>>,
        sor<seq<one<'\\'>, not_at<eolf>, any>, any>>> {};
struct InvalidLiteral: sor<
        seq<opt<one<'b'>>, sor<seq<three<'"'>, until<eof>>, InvalidQuoted<'"'>, InvalidQuoted<'\''>>>,
        seq<DecNumMantissa, DecNumExpPrefix, star<identifier_other>>,
        seq<digit, star<identifier_other>>, any> {};
struct HighlightModule: until<eof, sor<try_catch_return_false<Item>,
        Emit<Kind::Comment, seq<string<'/', '*'>, until<eof>>>,
        Emit<Kind::Invalid, InvalidLiteral>>> {};

struct NumberHelper {
    uint8_t suffix_length = 0;
    uint8_t bits = 64;
    enum : uint8_t { Signed, Unsigned, Float } type = Signed;
    Kind kind() const noexcept { return is_float() ? Kind::Float : Kind::Integer; }
    bool is_float() const noexcept { return type == Float; }
    bool is_unsigned() const noexcept { return type == Unsigned; }
};

struct State {
    const char* begin;
    std::vector<Token>& tokens;
    std::vector<Lexer::Literal>& literals;
    std::string str;
    NumberHelper number;
    uint8_t flags = 0;
};

template<class Rule>
struct Action: nothing<Rule> {};

template<uint8_t Flag>
struct Gap {
    template<class S>
    static void apply0(S& state) {
        state.flags |= Flag;
    }
};

template<> struct Action<Space>: Gap<Token::LeadingSpace> {};
template<> struct Action<Newline>: Gap<Token::LeadingNewline> {};
template<> struct Action<BlockComment>: Gap<Token::LeadingSpace> {};
template<> struct Action<EscapedNewline>: Gap<Token::LeadingSpace> {};
template<> struct Action<LineComment>: Gap<Token::LeadingNewline> {};

template<>
struct Action<DecNumFrac> {
    template<class S>
    static void apply0(S& state) { state.number.type = NumberHelper::Float; }
};

template<> struct Action<DecNumExp>: Action<DecNumFrac> {};
template<> struct Action<FloatSuffix>: Action<DecNumFrac> {};


template<>
struct Action<NumSuffix> {
    template<typename Input>
    static void apply(const Input &in, State& state) {
        auto& n = state.number;
        std::string_view sv = in.string_view();
        n.suffix_length = uint8_t(sv.size());
        char suffix = sv.front();
        sv.remove_prefix(1);
        if (strchr("uibchd", suffix) != nullptr) {
            if (n.is_float())
                throw tao::pegtl::parse_error("Integer suffix on float literal", in.current_position());
            assert(n.type == NumberHelper::Signed);
        }
        if (suffix == 'u') {
            n.type = NumberHelper::Unsigned;
            if (!sv.empty() && !isdigit((int)(unsigned char)sv.front())) {
                suffix = sv.front();
                sv.remove_prefix(1);
            }
        }
        switch (suffix) {
            case 'u':
            case 'i':
                std::from_chars(sv.data(), sv.data() + sv.size(), n.bits);
                if (n.bits != 8 && n.bits != 16 && n.bits != 32 && n.bits != 64 && n.bits != 128)
                    throw tao::pegtl::parse_error("Invalid bit length of integer literal", in.current_position());
                break;
            case 'b':
                n.type = NumberHelper::Unsigned;
                [[ fallthrough ]];
            case 'c':
                n.bits = 8;
                break;
            case 'h':
                n.bits = 16;
                break;
            case 'd':
                n.bits = 32;
                break;
            case 'l':
                n.bits = 64;
                break;
            case 'q':
                n.bits = 128;
                break;
            case 'f':
                if (!sv.empty()) {
                    std::from_chars(sv.data(), sv.data() + sv.size(), n.bits);
                    if (n.bits != 32 && n.bits != 64 && n.bits != 128)
                        throw tao::pegtl::parse_error("Invalid bit length of float literal", in.current_position());
                } else {
                    n.bits = 32;
                }
                break;
        }
    }
};


/// Parse an integer consisting only of digits valid in the base.
/// \param digits      The digits, without base prefix.
/// \param base        Number base, up to 16.
/// \param[out] value  The parsed value. Unspecified on failure.
/// \return False if the number does not fit in T.
template<class T>
bool parse_integer(std::string_view digits, unsigned base, T& value)
{
    constexpr T max = std::numeric_limits<T>::max();
    value = 0;
    for (const char c : digits) {
        const unsigned digit = c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
        assert(digit < base);
        if (value > (max - digit) / base)
            return false;
        value = value * base + digit;
    }
    return true;
}


template<class Input>
Lexer::Literal decode_number(const Input& in, uint32_t offset, const NumberHelper& n)
{
    auto s = in.string();
    if (n.suffix_length != 0)
        s.erase(s.size() - n.suffix_length);
    std::erase(s, '_');

    if (n.is_float()) {
        if (n.bits == 128) {
            float128 value = 0;
            const auto ec = compat::float128_from_string(s, value);
            if (ec == std::errc::result_out_of_range)
                throw tao::pegtl::parse_error("Float literal out of range", in.current_position());
            if (ec != std::errc{})
                throw tao::pegtl::parse_error("Float not fully parsed.", in.current_position());
            return {offset, ValueType::Float128, value};
        }
        std::istringstream is(s);
        double value = 0;
        is >> value;
        if (!is.eof()) {
            throw tao::pegtl::parse_error("Float not fully parsed.", in.current_position());
        }
        // On overflow, the stream fails and gives either max or infinity, depending on
        // the standard library. It may fail also for subnormal values, which are fine.
        if ((is.fail() && value >= std::numeric_limits<double>::max())
        || (n.bits == 32 && std::isinf(static_cast<float>(value))))
            throw tao::pegtl::parse_error("Float literal out of range", in.current_position());
        const auto type = n.bits == 32 ? ValueType::Float32 : ValueType::Float64;
        return {offset, type, value};
    }

    std::string_view sv = s;

    unsigned base = 10;
    if (sv.size() > 2 && sv[0] == '0') {
        switch (sv[1]) {
            case 'b': base = 2; sv.remove_prefix(2); break;
            case 'o': base = 8; sv.remove_prefix(2); break;
            case 'x': base = 16; sv.remove_prefix(2); break;
        }
    }

    // The parser checks the exact range, which depends on the sign.
    if (n.bits == 128) {
        uint128 val = 0;
        if (!parse_integer(sv, base, val))
            throw tao::pegtl::parse_error("Integer literal out of range", in.current_position());
        return {offset, n.is_unsigned() ? ValueType::UInt128 : ValueType::Int128, val};
    }

    uint64_t val = 0;
    if (!parse_integer(sv, base, val))
        throw tao::pegtl::parse_error("Integer literal out of range", in.current_position());

    ValueType type;
    switch (n.bits) {
        case 8: type = n.is_unsigned() ? ValueType::UInt8 : ValueType::Int8; break;
        case 16: type = n.is_unsigned() ? ValueType::UInt16 : ValueType::Int16; break;
        case 32: type = n.is_unsigned() ? ValueType::UInt32 : ValueType::Int32; break;
        case 64: type = n.is_unsigned() ? ValueType::UInt64 : ValueType::Int64; break;
        default: std::abort();  // validated by NumSuffix
    }
    return {offset, type, val};
}


template<class Append>
struct AppendString {
    template<class Input>
    static void apply(const Input& in, State& state) {
        Append::apply(in, state.str);
    }
};

template<> struct Action<StringChOther>: AppendString<StringAppendChar> {};
template<> struct Action<StringChEscSingle>: AppendString<StringAppendEscSingle> {};
template<> struct Action<StringChEscHex>: AppendString<StringAppendEscHex> {};
template<> struct Action<StringChEscOct>: AppendString<StringAppendEscOct> {};
template<> struct Action<StringChEscUni>: AppendString<StringAppendEscUni> {};
template<> struct Action<RawStringCh>: AppendString<StringAppendChar> {};

template<>
struct Action<EscapedQuotes> {
    template<typename Input>
    static void apply(const Input& in, State& state) {
        assert(in.size() >= 4);
        state.str.append(in.begin() + 1, in.end());
    }
};


template<class Input>
Token make_token(const Input& in, State& state, Kind kind)
{
    if (in.size() > std::numeric_limits<uint16_t>::max())
        throw tao::pegtl::parse_error("token too long", in.current_position());
    return {
        .offset = uint32_t(in.begin() - state.begin),
        .length = uint16_t(in.size()),
        .kind = kind,
        .flags = std::exchange(state.flags, 0)
    };
}


template<>
struct Action<Number> {
    template<class Input>
    static void apply(const Input& in, State& state) {
        const auto token = make_token(in, state, state.number.kind());
        state.literals.push_back(decode_number(in, token.offset, state.number));
        state.tokens.push_back(token);
        state.number = {};
    }
};


template<Kind K, class Rule>
struct Action<Emit<K, Rule>> {
    template<class Input>
    static void apply(const Input& in, State& state) {
        const auto token = make_token(in, state, K);
        if constexpr (K == Kind::Char || K == Kind::Byte || K == Kind::String ||
                      K == Kind::Bytes || K == Kind::RawString || K == Kind::RawBytes) {
            constexpr auto type = K == Kind::Char ? ValueType::Char :
                                  K == Kind::Byte ? ValueType::Byte :
                                  K == Kind::Bytes || K == Kind::RawBytes ? ValueType::List : ValueType::String;
            auto str = std::exchange(state.str, {});
            if constexpr (K == Kind::RawString || K == Kind::RawBytes)
                str = core::parser::strip_raw_string(std::move(str));
            state.literals.push_back({token.offset, type, std::move(str)});
        }
        state.tokens.push_back(token);
    }
};

// Highlighting runs the same lexical rules with lightweight actions. It needs
// the spelling and numeric category, but no conversions or range checks.
struct HighlightState {
    const char* begin;
    std::vector<Token> tokens;
    NumberHelper number;
    uint8_t flags = 0;

    template<class Input>
    void emit(const Input& in, Kind kind) {
        auto offset = size_t(in.begin() - begin);
        auto remaining = in.size();
        // Long, unfinished strings and comments can exceed the compiler limit.
        while (remaining != 0) {
            const auto length = std::min<size_t>(remaining, std::numeric_limits<uint16_t>::max());
            tokens.push_back({uint32_t(offset), uint16_t(length), kind, flags});
            offset += length;
            remaining -= length;
        }
        // Recovery can emit Invalid after a partial fraction or exponent.
        number = {};
        flags = 0;
    }
};

template<class Rule>
struct HighlightAction: nothing<Rule> {};

template<Kind K>
struct HighlightToken {
    template<class Input>
    static void apply(const Input& in, HighlightState& state) { state.emit(in, K); }
};

template<Kind K, class Rule>
struct HighlightAction<Emit<K, Rule>>: HighlightToken<K> {};

template<> struct HighlightAction<Space>: Action<Space> {};
template<> struct HighlightAction<Newline>: Action<Newline> {};
template<> struct HighlightAction<EscapedNewline>: Action<EscapedNewline> {};
template<> struct HighlightAction<LineComment>: HighlightToken<Kind::Comment> {};
template<> struct HighlightAction<BlockComment>: HighlightToken<Kind::Comment> {};
template<> struct HighlightAction<DecNumFrac>: Action<DecNumFrac> {};
template<> struct HighlightAction<DecNumExp>: Action<DecNumExp> {};
template<> struct HighlightAction<FloatSuffix>: Action<FloatSuffix> {};
template<> struct HighlightAction<Number> {
    template<class Input>
    static void apply(const Input& in, HighlightState& state) { state.emit(in, state.number.kind()); }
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
} // namespace lexer


std::span<const Token> Lexer::tokenize()
{
    m_tokens.clear();
    m_literals.clear();
    const auto& source = m_source_ref.source();
    if (source.size() > std::numeric_limits<uint32_t>::max())
        throw xci::script::parse_error("source too large");

    using Input = tao::pegtl::text_view_input<tao::pegtl::ascii::scan::lf_crlf, char, SourceRef>;
    Input in(m_source_ref, source.data(), source.size());
    lexer::State state{source.data(), m_tokens, m_literals};
    try {
        tao::pegtl::parse<lexer::Module, lexer::Action, lexer::Control>(in, state);
    } catch (const tao::pegtl::parse_error<Input::error_position_t>& e) {
        SourceLocation loc{&m_source_ref.source_manager, m_source_ref.source_id, uint32_t(e.position_object().count)};
        throw xci::script::parse_error(e.message(), loc);
    }
    return m_tokens;
}


std::vector<Token> Lexer::tokenize_for_highlighting(std::string_view input)
{
    if (input.size() > std::numeric_limits<uint32_t>::max())
        return {};
    tao::pegtl::text_view_input<tao::pegtl::ascii::scan::lf_crlf> in(input);
    lexer::HighlightState state{input.data()};  // NOLINT(bugprone-suspicious-stringview-data-usage)
    tao::pegtl::parse<lexer::HighlightModule, lexer::HighlightAction>(in, state);
    return std::move(state.tokens);
}


const Lexer::Literal& Lexer::literal(uint32_t offset) const
{
    const auto it = std::ranges::lower_bound(m_literals, offset, {}, &Literal::offset);
    assert(it != m_literals.end() && it->offset == offset);
    return *it;
}


#ifndef NDEBUG
size_t Lexer::analyze_grammar()
{
    return tao::pegtl::analyze<lexer::Module>(1) + tao::pegtl::analyze<lexer::HighlightModule>(1);
}
#endif


} // namespace xci::script
