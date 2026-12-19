// testing.h created on 2026-12-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TESTING_H
#define XCI_SCRIPT_TESTING_H

#include <xci/script/Error.h>
#include <xci/script/dump.h>

#include <catch2/matchers/catch_matchers.hpp>

#include <sstream>
#include <string>

using namespace xci::script;  // NOLINT(*-global-names-in-headers)


/// Dump a script object to a string.
/// \param value Object to stream.
template <typename T>
inline std::string dump_to_string(const T& value)
{
    std::ostringstream os;
    os << value;
    return os.str();
}


class MatchScriptError : public Catch::Matchers::MatcherBase<ScriptError> {
    ErrorCode m_code;
    std::string m_msg;
    std::string m_filepos;
    std::string m_detail;
public:
    explicit MatchScriptError(ErrorCode code, std::string msg={}, std::string filepos={}, std::string detail={})
            : m_code(code), m_msg(std::move(msg)), m_filepos(std::move(filepos)), m_detail(std::move(detail)) {}

    bool match(const ScriptError& exc) const override {
        return exc.code() == m_code &&
               (m_msg.empty() || m_msg == exc.msg()) &&
               (m_filepos.empty() || exc.file().ends_with(m_filepos)) &&
               (m_detail.empty() || m_detail == exc.detail());
    }

protected:
    std::string describe() const override {
        std::ostringstream ss;
        ss << "\ncode equals " << m_code;
        if (!m_msg.empty())
           ss << "\nmsg equals \"" << m_msg << '"';
        if (!m_filepos.empty())
           ss << "\nfilepos equals \"" << m_filepos << '"';
        if (!m_detail.empty())
            ss << "\ndetail equals \"" << m_detail << '"';
        return ss.str();
    }
};


// Emulates CHECK_THROWS_AS, but checks ErrorCode inside ScriptError, instead of exception type
#define CHECK_THROWS_EC(expr, code, ...) \
    CHECK_THROWS_MATCHES((expr), ScriptError, MatchScriptError(ErrorCode::code, ##__VA_ARGS__))


#endif // include guard
