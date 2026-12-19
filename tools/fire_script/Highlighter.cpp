// Highlighter.cpp created on 2021-03-03 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Highlighter.h"
#include <xci/script/Lexer.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace xci::script::tool {

namespace {

using K = Token::Kind;
using HighlightColor = Highlighter::HighlightColor;
using Color = Highlighter::Color;
using Mode = Highlighter::Mode;


bool valid_command(std::string_view name)
{
    static constexpr std::string_view commands[] = {
        "h", "help", "q", "quit", "d", "describe", "dm", "dump_module",
        "df", "dump_function", "di", "dump_info",
    };
    return std::ranges::find(commands, name) != std::end(commands);
}


HighlightColor token_color(const Token& token, std::string_view text)
{
    switch (token.kind) {
        case K::Identifier:
            if (text.starts_with('_') && text.find_first_not_of("0123456789", 1) == std::string_view::npos)
                return {Color::Magenta, Mode::Bold};  // special variable
            return {};
        case K::TypeName: {
            static constexpr std::string_view special_types[] = {
                "Void", "Bool", "Byte", "Char",
                "UInt", "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
                "Int", "Int8", "Int16", "Int32", "Int64", "Int128",
                "Float", "Float32", "Float64", "Float128",
                "String", "Bytes", "Module", "TypeIndex",
            };
            const bool special = std::ranges::find(special_types, text) != std::end(special_types);
            return {special ? Color::BrightYellow : Color::Yellow};  // builtin typename / ordinary typename
        }
        case K::If: case K::Then: case K::Else: case K::With: case K::Match:
            return {Color::Magenta};  // control keywords
        case K::Fun: case K::Class: case K::Instance: case K::Type: case K::Decl:
            return {Color::BrightMagenta};  // declaration keywords
        case K::True: case K::False: case K::Void:
            return {Color::BrightBlue};  // value keywords
        case K::Integer:
            return {Color::BrightCyan};  // integer literal
        case K::Float:
            return {Color::Cyan};  // float literal
        case K::Char: case K::Byte:
            return {Color::Green};  // char literal
        case K::String: case K::Bytes: case K::RawString: case K::RawBytes:
            return {Color::BrightGreen};  // string literal
        case K::Comment:
            return {Color::BrightBlack};  // comment
        case K::Invalid:
            // A bare underscore is also a special REPL variable.
            if (text == "_")
                return {Color::Magenta, Mode::Bold};  // special variable
            if (text.starts_with('b'))
                text.remove_prefix(1);
            if (text.starts_with('\''))
                return {Color::Green, Mode::Underline};  // partial char literal
            if (text.starts_with('"'))
                return {Color::BrightGreen, Mode::Underline};  // partial string literal
            return {Color::BrightRed, Mode::Bold};  // invalid expressions
        default:
            return {};
    }
}


} // namespace


void Highlighter::switch_color(const HighlightColor& from, const HighlightColor& to)
{
    if (from.mode != to.mode) {
        // reset all attributes, fg/bg needs to be set again (below)
        m_output += m_term.normal().seq();
        if (to.mode != Mode::Normal)
            m_output += m_term.mode(to.mode).seq();
    }
    if (from.fg != to.fg || from.mode != to.mode)
        m_output += m_term.fg(to.fg).seq();
    if (from.bg != to.bg || from.mode != to.mode)
        m_output += m_term.bg(to.bg).seq();
}


auto Highlighter::highlight(std::string_view input, unsigned cursor) -> HlResult
{
    // The REPL must accept incomplete input and arbitrary operator combinations
    // while editing. Only bracket pairing requires structure beyond the tokens.
    const auto tokens = Lexer::tokenize_for_highlighting(input);
    std::vector<HighlightColor> colors(tokens.size());
    std::vector<size_t> open;
    bool open_raw_string = false;
    bool first = true;
    size_t command_offset = std::string_view::npos;

    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        const auto text = input.substr(token.offset, token.length);
        auto& color = colors[i];
        color = token_color(token, text);
        if (token.kind == K::Comment)
            continue;
        if (first && token.kind == K::Dot)
            command_offset = token.offset + 1;
        first = false;
        if (token.offset == command_offset) {
            color = valid_command(text) ? HighlightColor{Color::BrightYellow, Mode::Bold}
                                        : HighlightColor{Color::BrightRed};
        }

        // highlight brackets
        K expected;
        switch (token.kind) {
            case K::Invalid:
                // Only raw strings can continue on the next line.
                if (text.starts_with(R"(""")") || text.starts_with(R"(b""")"))
                    open_raw_string = true;
                continue;
            case K::LParen: case K::LBracket: case K::LBrace:
                open.push_back(i);
                continue;
            case K::RParen: expected = K::LParen; break;
            case K::RBracket: expected = K::LBracket; break;
            case K::RBrace: expected = K::LBrace; break;
            default:
                continue;
        }

        // An unmatched closer cancels continuation. Ignore unclosed inner
        // brackets when closing an enclosing expression or block.
        while (!open.empty() && tokens[open.back()].kind != expected)
            open.pop_back();
        if (open.empty()) {
            color = {Color::BrightRed, token.kind == K::RBrace ? Mode::Bold : Mode::Normal};
            continue;
        }
        const auto left = open.back();
        open.pop_back();
        // Highlight the pair under the cursor, never its contents.
        if (cursor == tokens[left].offset || cursor == token.offset)
            colors[left] = color = {Color::White, Mode::Normal, Color::BrightBlack};
        else
            colors[left] = color = {Color::BrightWhite};
    }

    m_output.clear();
    HighlightColor current;
    size_t pos = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& token = tokens[i];
        // Copy whitespace and escaped newlines verbatim between tokens.
        if (pos < token.offset) {
            switch_color(current, {});
            current = {};
            m_output.append(input.substr(pos, token.offset - pos));
        }
        switch_color(current, colors[i]);
        current = colors[i];
        m_output.append(input.substr(token.offset, token.length));
        pos = size_t(token.offset) + token.length;
    }
    switch_color(current, {});
    m_output.append(input.substr(pos));
    return {std::move(m_output), !open.empty() || open_raw_string};
}


} // namespace xci::script::tool
