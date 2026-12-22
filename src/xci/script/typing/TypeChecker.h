// TypeChecker.h created on 2022-07-24 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TYPE_CHECKER_H
#define XCI_SCRIPT_TYPE_CHECKER_H

#include <xci/script/TypeInfo.h>
#include <xci/script/Function.h>
#include <xci/script/Source.h>
#include <span>
#include <compare>
#include <tuple>

namespace xci::script {


namespace ast { struct Expression; }

class MatchScore {
public:
    MatchScore() = default;
    MatchScore(int8_t exact, int8_t coerce, int8_t generic)
            : m_exact(exact), m_coerce(coerce), m_generic(generic) {}
    explicit MatchScore(int8_t exact) : m_exact(exact) {}  // -1 => mismatch

    static MatchScore exact(int8_t n=1) { return MatchScore(n); }
    static MatchScore coerce(int8_t n=1) { return MatchScore(0, n, 0); }
    static MatchScore generic(int8_t n=1) { return MatchScore(0, 0, n); }
    static MatchScore mismatch() { return MatchScore(-1); }

    void add_exact() { ++m_exact; }
    void add_coerce() { ++m_coerce; }
    void add_generic() { ++m_generic; }

    /// Account for an omitted field when ranking overloads.
    /// \param available Whether the field can be initialized from defaults.
    void add_default(bool available) {
        ++m_defaults;
        m_missing |= !available;
    }

    bool is_exact() const { return m_exact >= 0 && (m_coerce + m_generic) == 0; }
    bool is_coerce() const { return m_coerce > 0; }
    bool is_generic() const { return m_generic > 0; }

    explicit operator bool() const { return m_exact != -1; }
    bool operator==(const MatchScore&) const = default;

    /// Prefer concrete matches, then more matching generic fields.
    /// Prefer viable candidates, breaking ties by fewer coercions and defaults.
    /// \param rhs Score of the competing overload.
    auto operator<=>(const MatchScore& rhs) const {
        const auto rank = [](const MatchScore& m) {
            return std::tuple{bool(m), !m.m_missing, m.m_exact, !m.is_generic(), m.m_generic, -m.m_coerce, -m.m_defaults};
        };
        return rank(*this) <=> rank(rhs);
    }

    MatchScore operator+(MatchScore rhs) {
        auto result = *this;
        result += rhs;
        return result;
    }

    void operator+=(MatchScore rhs) {
        m_defaults += rhs.m_defaults;
        m_missing |= rhs.m_missing;
        m_exact += rhs.m_exact;  // NOLINT
        m_coerce += rhs.m_coerce;  // NOLINT
        m_generic += rhs.m_generic;  // NOLINT
    }

    friend std::ostream& operator<<(std::ostream& os, MatchScore v) {
        if (!v)
            return os << "[ ]";
        os << '[' << int(v.m_exact);
        if (v.m_coerce != 0) os << ',' << int(v.m_coerce) << '~';
        if (v.m_generic != 0) os << ',' << int(v.m_generic) << '?';
        if (v.m_defaults != 0) os << ',' << v.m_defaults << "d";
        return os << ']';
    }

private:
    int m_defaults = 0;
    bool m_missing = false;  // retain a failed initializer for a precise missing-field diagnostic
    int8_t m_exact = 0;  // num parameters matched exactly (Int == Int)
    int8_t m_coerce = 0;  // num parameters that can coerce (Int32 => Int64)
    int8_t m_generic = 0;  // num parameters matched generically (T == T or T == Int or Num T == Int)
};

/// Match instance types
/// \param candidate    Candidate types (types of specific instance)
/// \param expected     Parameters expected by signature (resolved class types)
MatchScore match_inst_types(std::span<const TypeInfo> candidate, std::span<const TypeInfo> expected);

/// Match a single type
/// \param candidate    Candidate / inferred type
/// \param expected     Expected / specified type
/// \param expr Source expression when matching an initializer, otherwise nullptr
/// \returns MatchScore: mismatch/generic/exact or combination in case of complex types
/// Candidate may coerce to expected, when candidate is literal.
MatchScore match_type(const TypeInfo& candidate, const TypeInfo& expected, const ast::Expression* expr = nullptr);

/// Number of fields supplied by one value when the caller must complete a struct.
/// Tuple and keyed literals construct their own layout and return zero here.
/// \param candidate Source value type
/// \param expected Destination type
size_t positional_value_count(const TypeInfo& candidate, const TypeInfo& expected);

/// Match a single value or a nonempty tuple prefix to an anonymous struct.
/// \param candidate Source value type
/// \param expected Destination type
MatchScore match_positional_value(const TypeInfo& candidate, const TypeInfo& expected);

/// Match tuple to tuple
/// \param candidate    Candidate tuple type
/// \param expected     Expected tuple type
/// \returns Total match score of all fields, or mismatch
MatchScore match_tuple(const TypeInfo& candidate, const TypeInfo& expected);

/// Match tuple to specified Struct type, i.e. initialize struct with tuple literal
/// \param candidate    Tuple supplying a prefix of the fields
/// \param expected     Specified struct type
/// \param expr Source tuple expression for nested initializers
/// \returns Total match score of all fields, or mismatch
MatchScore match_tuple_to_struct(const TypeInfo& candidate, const TypeInfo& expected, const ast::Expression* expr = nullptr);


class TypeChecker {
public:
    /// Take ownership of the expected type for this expression.
    /// \param expected Required type, cast hint or unspecified type.
    explicit TypeChecker(TypeInfo&& expected) : m_expected(std::move(expected)) {}

    TypeInfo resolve(const TypeInfo& inferred, const SourceLocation& loc);

    void check_struct_item(NameId key, const TypeInfo& inferred, const SourceLocation& loc) const;

    /// Expected type supplied by the surrounding expression or an earlier pass.
    const TypeInfo& expected_type() const { return m_expected; }

    /// Take the matched type as a resolved value, discarding the cast context.
    TypeInfo take_resolved_type() {
        m_expected.set_hint(false);
        return std::move(m_expected);
    }

private:
    TypeInfo m_expected;
};


}  // namespace xci::script


template <> struct fmt::formatter<xci::script::MatchScore> : ostream_formatter {};

#endif  // include guard
