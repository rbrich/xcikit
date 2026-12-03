// TypeArgs.h created on 2026-11-28 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TYPE_ARGS_H
#define XCI_SCRIPT_TYPE_ARGS_H

#include <xci/script/SymbolTable.h>
#include <xci/script/TypeInfo.h>

#include <map>
#include <ranges>

namespace xci::script {


/// Maps groups of type variables (SymbolPointer) to a single TypeInfo,
/// or Unknown if not yet resolved.
/// * `add(sym, ti)` where ti is a concrete type maps a set of vars containing `sym` to `ti`
/// * `add(sym, ti)` where ti is a type var adds both vars to a set containing one of them,
///                  or to a new set, if no such exists yet
/// * `get(sym)` resolves `sym` to concrete type, if sym is contained in such set
class TypeArgs {
public:
    using GroupId = unsigned;  // index into m_groups
    using MapType = std::map<SymbolPointer, GroupId>;

    /// Get stored type expression for the group, or unspecified if it has no binding.
    /// A compound binding may contain variables from other groups.
    TypeInfo get(SymbolPointer sym) const;

    /// Canonical variable for an equality group. An unbound singleton represents itself.
    /// Adding a variable equality keeps the representative of its right-hand side.
    SymbolPointer representative(SymbolPointer sym) const;

    /// Get all mappings of type var `sym`
    /// \returns {} if not found, otherwise vector with concrete type first, if known,
    ///          followed by type vars mapped to sym
    std::vector<TypeInfo> get_all(SymbolPointer sym) const;

    /// Add mapping of type var `sym` to `ti`, which may be concrete type or another type var.
    /// \returns {} if added or already existed,
    ///          {existing} if `ti` is concrete type and `sym` is already resolved to a different type
    ///          {ti1, ti2) if `sym` and `ti` are both type variables that resolve to two conflicting types
    ///          In the the two later cases (conflicting types), nothing is added to the TypeArgs.
    std::vector<TypeInfo> add(SymbolPointer sym, const TypeInfo& ti);

    void add_from(const TypeArgs& other);

    class const_iterator {
        friend TypeArgs;
    public:
        using difference_type = std::ptrdiff_t;
        using value_type = const std::pair<SymbolPointer, TypeInfo>;
        using iterator_category = std::forward_iterator_tag;

        bool operator==(const const_iterator& rhs) const { return &m_type_args == &rhs.m_type_args && m_it == rhs.m_it; }

        const_iterator& operator++() {
            ++m_it;
            return *this;
        }
        const_iterator operator++(int) { const auto v = *this; ++*this; return v; }

        value_type operator*() const {
            const auto& [sym, gid] = *m_it;
            return std::make_pair(sym, m_type_args.m_groups[gid].type);
        }

    private:
        explicit const_iterator(const TypeArgs& ta, MapType::const_iterator it) : m_type_args(ta), m_it(it) {}

        const TypeArgs& m_type_args;
        MapType::const_iterator m_it = {};
    };

    bool empty() const noexcept { return m_vars.empty(); }
    const_iterator begin() const noexcept { return const_iterator{*this, m_vars.cbegin()}; }
    const_iterator end() const noexcept { return const_iterator(*this, m_vars.cend()); }

    friend std::ostream& operator<<(std::ostream& os, const TypeArgs& v);

private:
    MapType m_vars;  // Var -> GroupId
    struct Group {
        SymbolPointer representative;
        TypeInfo type;
    };
    std::vector<Group> m_groups;
};


} // namespace xci::script

#endif // include guard
