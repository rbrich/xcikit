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


/// Pair supplied fields with their destinations for matching and type deduction.
/// Only a keyed initializer can reorder fields or leave holes for defaults.
/// \param expected Destination layout
/// \param actual Inferred source layout
/// \param expr Source expression, or nullptr when comparing types
/// \param visit Checks a pair of fields and its source expression
/// \param mismatch Reports incompatible layouts
template<class Visit, class Mismatch>
bool visit_aggregate_fields(const TypeInfo& expected, const TypeInfo& actual, const ast::Expression* expr,
                            Visit visit, Mismatch mismatch)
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
        return true;
    }

    const auto& src = actual.subtypes();
    const auto& dst = expected.subtypes();
    if (src.size() != dst.size())
        return mismatch();
    const auto* tuple = dynamic_cast<const ast::Tuple*>(expr);
    for (size_t i = 0; i < src.size(); ++i) {
        if (structs && src[i].key() != dst[i].key())
            return mismatch();
        const auto* item = tuple && i < tuple->items.size() ? tuple->items[i].get() : nullptr;
        if (!visit(dst[i], src[i], item))
            return false;
    }
    return true;
}

}  // namespace xci::script

#endif  // include guard
