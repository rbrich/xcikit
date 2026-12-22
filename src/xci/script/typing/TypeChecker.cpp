// TypeChecker.cpp created on 2022-07-24 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "TypeChecker.h"
#include "aggregate.h"
#include <xci/script/Error.h>

#include <range/v3/view/zip.hpp>

#include <ranges>

namespace xci::script {

using ranges::views::zip;


MatchScore match_inst_types(std::span<const TypeInfo> candidate, std::span<const TypeInfo> expected)
{
    if (candidate.size() != expected.size())
        return MatchScore::mismatch();
    MatchScore score;
    for (size_t i = 0; i != expected.size(); ++i) {
        auto m = match_type(candidate[i], expected[i]);
        if (!m || m.is_coerce())
            return MatchScore::mismatch();
        score += m;
    }
    return score;
}


static MatchScore match_named(const TypeInfo& candidate, const TypeInfo& expected)
{
    if (candidate.name() != expected.name())
        return MatchScore::mismatch();
    return match_type(candidate.named_type(), expected.named_type());
}


static MatchScore match_function(const TypeInfo& candidate, const TypeInfo& expected)
{
    const auto& cnd_sig = candidate.signature();
    const auto& exp_sig = expected.signature();
    if (cnd_sig.nonlocals.size() != exp_sig.nonlocals.size())
        return MatchScore::mismatch();
    MatchScore res;
    for (auto&& [cnd, exp] : zip(cnd_sig.nonlocals, exp_sig.nonlocals)) {
        const auto m = match_type(cnd, exp);
        if (!m)
            return MatchScore::mismatch();
        res += m;
    }
    {
        // Parameter names bind locals. A callback receives its arguments in signature order.
        const auto m = match_parameters(cnd_sig.param_type, exp_sig.param_type);
        if (!m)
            return MatchScore::mismatch();
        res += m;
    }
    {
        const auto m = match_type(cnd_sig.return_type, exp_sig.return_type);
        if (!m)
            return MatchScore::mismatch();
        res += m;
    }
    return res;
}


static MatchScore match_aggregate(const TypeInfo& candidate, const TypeInfo& expected, const ast::Expression* expr)
{
    if (candidate.is_void() && expected.is_void())
        return MatchScore::exact();
    MatchScore score;
    const bool matched = visit_aggregate_fields(expected, candidate, expr,
            [&](const TypeInfo& dst, const TypeInfo& src, const ast::Expression* item) {
                const auto m = match_type(src, dst, item);
                // A stored struct has no field expressions to coerce to named types.
                if (!m || (candidate.is_struct() && !item && m.is_coerce()))
                    return false;
                score += m;
                return true;
            }, [&](const TypeInfo& field) {
                const bool available = can_default(field);
                // Keep the existing missing-key diagnostic for keyed and empty initializers.
                const auto* tuple = dynamic_cast<const ast::Tuple*>(expr);
                if (!available && !candidate.is_void() && !(tuple && tuple->items.empty()) &&
                        !dynamic_cast<const ast::StructInit*>(expr))
                    return false;
                score.add_default(available);
                return true;
            }, [] { return false; });
    return matched ? score : MatchScore::mismatch();
}


MatchScore match_type(const TypeInfo& candidate, const TypeInfo& expected, const ast::Expression* expr)
{
    if (candidate.is_struct_or_tuple() || candidate.is_list()) {
        if (const auto* cond = dynamic_cast<const ast::Condition*>(expr)) {
            return match_branches(*cond, [&](const ast::Expression* branch) {
                return match_type(candidate, expected, branch);
            });
        }
    }
    // A stored aggregate can retain literal flags on its children. Only the
    // tuple expression itself can initialize a nested struct by position.
    if (candidate.is_tuple() && expected.underlying().is_struct() && dynamic_cast<const ast::Tuple*>(expr)) {
        // Empty initialization ranks below a nonempty positional conversion.
        return MatchScore::coerce(candidate.is_void() ? 2 : 1)
                + match_aggregate(candidate, expected.underlying(), expr);
    }
    if (candidate.is_unknown() || expected.is_unknown())
        return MatchScore::generic();
    if (candidate.type() == expected.type()) {
        switch (candidate.type()) {
            case Type::List:
                return match_list_items(expr, [&](const ast::Expression* item) {
                    return match_type(candidate.elem_type(), expected.elem_type(), item);
                });
            case Type::Tuple:
            case Type::Struct: return match_aggregate(candidate, expected, expr);
            case Type::Function: return match_function(candidate, expected);
            case Type::Named: return match_named(candidate, expected);
            default:
                return MatchScore::exact();
        }
    }
    if (candidate.is_literal() && expected.is_named())
        return MatchScore::coerce() + match_type(candidate, expected.underlying(), expr);
    return MatchScore::mismatch();
}


size_t positional_value_count(const TypeInfo& candidate, const TypeInfo& expected)
{
    if (!expected.underlying().is_struct() || candidate.is_unknown() || candidate.is_struct())
        return 0;
    if (candidate.is_tuple())
        return expected.is_struct() && !candidate.is_literal() ? candidate.subtypes().size() : 0;
    if (expected.is_named() && (!candidate.is_literal() || candidate.is_named()))
        return 0;
    return 1;
}


MatchScore match_positional_value(const TypeInfo& candidate, const TypeInfo& expected)
{
    if (!expected.is_struct() || candidate.is_void() || candidate.is_struct() || candidate.is_unknown())
        return MatchScore::mismatch();
    const auto& fields = expected.subtypes();
    if (candidate.is_tuple()) {
        // Stored tuples can supply a contiguous prefix without converting its fields.
        if (candidate.subtypes().size() > fields.size())
            return MatchScore::mismatch();
        for (size_t i = 0; i < candidate.subtypes().size(); ++i) {
            if (!is_compatible(candidate.subtypes()[i], fields[i]))
                return MatchScore::mismatch();
        }
    }
    return MatchScore::coerce() + match_aggregate(candidate, expected, nullptr);
}


MatchScore match_parameters(const TypeInfo& candidate, const TypeInfo& expected)
{
    if (!candidate.is_struct_or_tuple() || !expected.is_struct_or_tuple())
        return match_type(candidate, expected);
    if (candidate.subtypes().size() != expected.subtypes().size())
        return MatchScore::mismatch();
    if (candidate.is_void())
        return MatchScore::exact();
    MatchScore score;
    for (auto&& [src, dst] : zip(candidate.subtypes(), expected.subtypes())) {
        const auto m = match_type(src, dst);
        if (!m)
            return m;
        score += m;
    }
    return score;
}


auto TypeChecker::resolve(const TypeInfo& inferred, const SourceLocation& loc) -> TypeInfo
{
    // Resolve aggregates against the declared type or cast target.
    const TypeInfo& ti = m_expected;
    const TypeInfo& underlying = ti.underlying();
    const auto mismatch = [&]() -> TypeInfo {
        if (ti.is_hint())
            return inferred;  // Let the enclosing cast convert the whole aggregate.
        throw definition_type_mismatch(ti, inferred, loc);
    };
    if (underlying.is_struct_or_tuple() && inferred.is_struct_or_tuple()) {
        if (underlying.is_tuple() && inferred.is_struct())
            return mismatch();
        if (!match_aggregate(inferred, underlying, nullptr))
            return mismatch();
        // Take concrete child types independently, retaining declared names and defaults.
        // Named types have a fixed layout. Anonymous structs can infer a stored prefix too.
        if (!ti.is_named() && ti.has_unknown()) {
            for (auto&& [field, src] : zip(m_expected.subtypes(), inferred.subtypes())) {
                if (field.is_unspecified() || (field.has_unknown() && !src.has_unknown()))
                    field.copy_from_no_key(src);
            }
        }
        return take_resolved_type();
    }
    // There is no single-item tuple. A single value supplies the first field.
    if (match_positional_value(inferred, underlying))
        return take_resolved_type();
    if (underlying.is_list() && inferred.is_list()) {
        if (!match_type(inferred.elem_type(), underlying.elem_type()))
            return mismatch();
        if (underlying.elem_type().has_unknown() && !inferred.elem_type().has_unknown())
            return inferred;
        return take_resolved_type();
    }
    // Otherwise keep the inferred type for a cast function, or enforce a required type.
    if (!ti || ti.is_hint())
        return inferred;
    if (!match_type(inferred, ti))
        throw definition_type_mismatch(ti, inferred, loc);
    return take_resolved_type();
}


}  // namespace xci::script
