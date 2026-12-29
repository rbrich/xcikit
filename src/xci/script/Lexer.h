// Lexer.h created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_LEXER_H
#define XCI_SCRIPT_LEXER_H

#include "Source.h"
#include <xci/compat/float128.h>
#include <xci/compat/int128.h>
#include <span>
#include <variant>
#include <vector>
#include <cstdint>

namespace xci::script {


struct Token {
    enum Flags : uint8_t {
        LeadingSpace   = 1 << 0,
        LeadingNewline = 1 << 1,
    };

    enum class Kind : uint8_t {
        Invalid,
        // identifiers
        Identifier, TypeName,
        // literals
        Integer, Float, Char, String, RawString, Byte, Bytes, RawBytes,
        // keywords
        Fun, Class, Instance, Type, Decl, With, If, Then, Else, Match, True, False, Void,
        // operators, symbols
        Arrow, Assign, Equal, NotEqual, Less, Greater, LessEqual,
        ShiftLeft, LogicalAnd, LogicalOr, Ampersand, Pipe, Caret,
        Plus, Minus, Star, Power, Slash, Percent, Bang, Tilde,
        // paired punctuation  marks
        LParen, RParen, LBracket, RBracket, LBrace, RBrace,
        // separators / special binary operators
        Comma, Dot, Colon, Semicolon,
        Comment,  // highlighting only
    };

    uint32_t offset;    // maximum file size is 4 GB
    uint16_t length;    // maximum token length is 64 kB
    Kind kind;          // at most 256 token kinds
    uint8_t flags;      // at most 8 flags

    bool has_leading_space() const { return flags & LeadingSpace; }
    bool has_leading_newline() const { return flags & LeadingNewline; }
};

// It is the smallest possible token.
static_assert(sizeof(Token) == 8);


enum class Type : uint8_t;


class Lexer {
public:
    struct Literal {
        uint32_t offset;
        Type type;
        // The parser applies any leading sign to the magnitude.
        // The 128-bit alternatives are used only for 128-bit literal types.
        std::variant<uint64_t, double, uint128, float128, std::string> content;
    };

    /// Create a lexer for a single source.
    /// \param src Source to tokenize.
    explicit Lexer(SourceRef src) : m_source_ref(src) {}

    /// Tokenize the source, recording whitespace and comments as leading flags.
    /// The returned span is valid until the next tokenize() call or destruction.
    std::span<const Token> tokenize();

    /// Tokenize incomplete input without decoding literals. Retain comments and
    /// return Invalid tokens for malformed or unfinished literals.
    /// \param input Source text being edited.
    static std::vector<Token> tokenize_for_highlighting(std::string_view input);

    /// Look up a decoded literal in the current token stream.
    /// \param offset Byte offset of the literal token, excluding any leading sign.
    const Literal& literal(uint32_t offset) const;

#ifndef NDEBUG
    /// Check that the grammar is built correctly.
    /// This is useful only during development.
    /// \returns 0 if grammar is OK
    static size_t analyze_grammar();
#endif

private:
    SourceRef m_source_ref;
    std::vector<Token> m_tokens;
    std::vector<Literal> m_literals;  // sorted by offset in emission order
};


} // namespace xci::script

#endif // include guard
