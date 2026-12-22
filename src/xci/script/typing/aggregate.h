// aggregate.h created on 2026-12-22 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AGGREGATE_H
#define XCI_SCRIPT_AGGREGATE_H

#include <xci/script/ast/AST.h>
#include <algorithm>

namespace xci::script {

/// Check every branch receiving the same expected type, scoring the common type once.
/// \param cond Conditional argument
/// \param match Checks one branch and returns its match score or success flag
template<class Match>
auto match_branches(const ast::Condition& cond, Match match)
{
    auto result = match(cond.else_expr.get());
    for (const auto& [condition, branch] : cond.if_then_expr) {
        if (!result)
            break;
        result = std::min(result, match(branch.get()));
    }
    return result;
}


/// Check the shared element type against each initializer, scoring the type once.
/// \param expr List literal or existing list value
/// \param match Checks one element, or the element type alone given nullptr
template<class Match>
auto match_list_items(const ast::Expression* expr, Match match)
{
    const auto* list = dynamic_cast<const ast::List*>(expr);
    if (!list || list->items.empty())
        return match(nullptr);
    auto result = match(list->items.front().get());
    for (size_t i = 1; result && i < list->items.size(); ++i)
        result = std::min(result, match(list->items[i].get()));
    return result;
}


/// Check whether the compiler can emit a default, including nested fields.
/// \param field Field omitted by the initializer
inline bool can_default(const TypeInfo& field)
{
    if (field.default_value() || field.default_initializer() || field.is_void())
        return true;
    const auto& type = field.underlying();
    return type.is_struct() && std::ranges::all_of(type.subtypes(), can_default);
}


/// Map positional items to destination fields. Only structs allow an omitted suffix.
/// \param expected Destination layout, possibly unknown during inference
/// \param count Number of supplied items
inline const TypeInfo::Subtypes* positional_fields(const TypeInfo& expected, size_t count)
{
    if (!expected.is_struct_or_tuple())
        return nullptr;
    const auto& fields = expected.subtypes();
    if (count > fields.size() || (expected.is_tuple() && count != fields.size()))
        return nullptr;
    return &fields;
}


/// Pair supplied fields with their destinations for matching and type deduction.
/// Only a keyed initializer can reorder fields. A positional initializer
/// supplies a prefix, and a stored struct must have the complete layout.
/// \param expected Destination layout
/// \param actual Inferred source layout
/// \param expr Source expression, or nullptr when comparing types
/// \param visit Checks a pair of fields and its source expression
/// \param omitted Checks a field left to its default
/// \param mismatch Reports incompatible layouts
template<class Visit, class Omitted, class Mismatch>
bool visit_aggregate_fields(const TypeInfo& expected, const TypeInfo& actual, const ast::Expression* expr,
                            Visit visit, Omitted omitted, Mismatch mismatch)
{
    const bool structs = expected.is_struct() && actual.is_struct();
    if (const auto* init = dynamic_cast<const ast::StructInit*>(expr); structs && init) {
        // A later pass may already have expanded the inferred layout with defaults.
        for (const auto& [key, item] : init->items) {
            const auto* src = actual.struct_item_by_key(key.name);
            const auto* dst = expected.struct_item_by_key(key.name);
            if (!src || !dst)
                return mismatch();
            if (!visit(*dst, *src, item.get()))
                return false;
        }
        for (const auto& field : expected.subtypes()) {
            if (std::ranges::none_of(init->items, [&](const auto& item) { return item.first.name == field.key(); })
                    && !omitted(field))
                return false;
        }
        return true;
    }

    const auto& dst = expected.subtypes();
    const auto* tuple = dynamic_cast<const ast::Tuple*>(expr);
    size_t count = 1;
    if (actual.is_struct_or_tuple()) {
        const auto& src = actual.subtypes();
        count = tuple ? tuple->items.size() : src.size();
        if (structs && !tuple) {
            // Complete keyed values must already have the destination layout.
            if (count != dst.size())
                return mismatch();
            for (size_t i = 0; i < count; ++i) {
                if (src[i].key() != dst[i].key())
                    return mismatch();
            }
        } else if (count > src.size() || !positional_fields(expected, count)) {
            return mismatch();
        }
        for (size_t i = 0; i < count; ++i) {
            if (!visit(dst[i], src[i], tuple ? tuple->items[i].get() : nullptr))
                return false;
        }
    } else {
        // There is no single-item tuple. A single value supplies field zero.
        if (dst.empty())
            return mismatch();
        if (!visit(dst.front(), actual, expr))
            return false;
    }
    for (size_t i = count; i < dst.size(); ++i) {
        if (!omitted(dst[i]))
            return false;
    }
    return true;
}

}  // namespace xci::script

#endif  // include guard
