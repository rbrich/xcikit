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


/// Find the list destination when a list literal supplies field zero.
/// \param type Contextual type, possibly an aggregate with trailing defaults
inline const TypeInfo& list_destination(const TypeInfo& type)
{
    const auto& layout = type.underlying();
    return layout.has_keys() ? list_destination(layout.subtypes().front()) : layout;
}


/// Check whether the compiler can emit a default, including nested fields.
/// \param field Field omitted by the initializer
inline bool can_default(const TypeInfo& field)
{
    if (field.has_explicit_default())
        return true;
    const auto& layout = field.underlying();
    return layout.has_keys() && std::ranges::all_of(layout.subtypes(), can_default);
}


/// Map positional items to destination fields. Only named fields can be omitted.
/// \param expected Destination layout, possibly unknown during inference
/// \param count Number of supplied items
inline const TypeInfo::Subtypes* positional_fields(const TypeInfo& expected, size_t count)
{
    if (!expected.is_struct())
        return nullptr;
    const auto& fields = expected.subtypes();
    if (count > fields.size() || (count < fields.size() && !expected.has_keys()))
        return nullptr;
    return &fields;
}


/// A void literal supplies zero fields even after its contextual type is resolved.
/// \param expr Source expression, or nullptr for a type comparison
inline bool is_void_literal(const ast::Expression* expr)
{
    const auto* literal = dynamic_cast<const ast::Literal*>(expr);
    return literal && literal->value.is_void();
}


/// Recognize scalar and list literals, including void and ().
/// In a keyed initializer, void and () supply zero fields. Other literals supply field zero.
/// \param expr Source expression, or nullptr for a type comparison
inline bool is_scalar_or_list_literal(const ast::Expression* expr)
{
    return dynamic_cast<const ast::Literal*>(expr) || dynamic_cast<const ast::List*>(expr);
}


/// A complete tuple value can take names from an anonymous destination.
/// \param expected Destination type before unwrapping nominal types
/// \param actual Source type
inline bool can_bind_keys(const TypeInfo& expected, const TypeInfo& actual)
{
    return expected.has_keys() && actual.is_struct() && !actual.has_keys()
           && actual.subtypes().size() == expected.subtypes().size();
}


/// Bind names on a local expression result before comparing it with other results.
/// \param expected Contextual destination
/// \param value Copy of the expression type, preserving the original field types
inline void bind_keys(const TypeInfo& expected, TypeInfo& value)
{
    if (can_bind_keys(expected, value)) {
        for (size_t i = 0; i < value.subtypes().size(); ++i)
            value.subtypes()[i].set_key(expected.subtypes()[i].key());
    }
}


/// Pair supplied fields with their destinations for matching and type deduction.
/// Only a keyed initializer can reorder fields. A positional initializer
/// supplies a prefix, and a stored aggregate must have the complete layout.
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
    if (const auto* init = dynamic_cast<const ast::StructInit*>(expr)) {
        // A later pass may already have expanded the inferred layout with defaults.
        for (const auto& [key, item] : init->items) {
            const auto* src = actual.struct_item_by_key(key.name);
            const auto* dst = expected.struct_item_by_key(key.name);
            if (!src || !dst)
                return mismatch();
            if (!visit(*dst, *src, item.get()))
                return false;
        }
        // Symbol resolution rejects duplicate keys, and every supplied key matched above.
        if (init->items.size() == expected.subtypes().size())
            return true;
        for (const auto& field : expected.subtypes()) {
            if (std::ranges::none_of(init->items, [&](const auto& item) { return item.first.name == field.key(); })
                    && !omitted(field))
                return false;
        }
        return true;
    }

    const auto& dst = expected.subtypes();
    if (is_void_literal(expr))
        return positional_fields(expected, 0) ? std::ranges::all_of(dst, omitted) : mismatch();

    const auto* tuple = dynamic_cast<const ast::Tuple*>(expr);
    size_t count = 1;
    if (actual.is_struct()) {
        const auto& src = actual.subtypes();
        count = tuple ? tuple->items.size() : src.size();
        if (tuple) {
            if (count > src.size() || !positional_fields(expected, count))
                return mismatch();
        } else if (!expr || !can_bind_keys(expected, actual)) {
            // Type comparisons and existing keyed values require the complete layout.
            if (count != dst.size())
                return mismatch();
            for (size_t i = 0; i < count; ++i) {
                if (src[i].key() != dst[i].key())
                    return mismatch();
            }
        }
        for (size_t i = 0; i < count; ++i) {
            if (!visit(dst[i], src[i], tuple ? tuple->items[i].get() : nullptr))
                return false;
        }
    } else {
        // There is no single-item tuple. A single literal supplies field zero.
        if (!expected.has_keys() || !is_scalar_or_list_literal(expr))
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
