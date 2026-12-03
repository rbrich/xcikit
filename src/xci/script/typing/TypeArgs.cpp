// TypeArgs.cpp created on 2026-11-28 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "TypeArgs.h"

namespace xci::script {


TypeInfo TypeArgs::get(SymbolPointer sym) const {
    if (!sym)
        return {};
    const auto found = m_vars.find(sym);
    if (found == m_vars.end())
        return {};
    return m_groups[found->second].type;  // May contain the unspecified TypeInfo{}
}

SymbolPointer TypeArgs::representative(SymbolPointer sym) const {
    const auto it = m_vars.find(sym);
    return it == m_vars.end() ? sym : m_groups[it->second].representative;
}

std::vector<TypeInfo> TypeArgs::get_all(SymbolPointer sym) const {
    if (!sym)
        return {};
    const auto found = m_vars.find(sym);
    if (found == m_vars.end())
        return {};
    std::vector<TypeInfo> res;
    const auto& ti = m_groups[found->second].type;
    if (ti)
        res.push_back(ti);
    for (const auto& var : m_vars) {
        if (var.second == found->second && var.first != sym)
            res.push_back(ti_var(var.first));
    }
    return res;
}

std::vector<TypeInfo> TypeArgs::add(SymbolPointer sym, const TypeInfo& ti) {
    if (ti.is_unspecified())
        return {};  // Do not store mapping to unspecified
    if (ti.is_generic()) {
        if (ti.symptr() == sym)
            return {};  // Do not store mapping to self
        // Mapping Var1 -> Var2
        auto it1 = m_vars.find(sym);
        auto it2 = m_vars.find(ti.symptr());
        if (it2 == m_vars.end()) {
            if (it1 == m_vars.end()) {
                // None exists, create new empty group
                const auto gid = m_groups.size();
                m_groups.push_back({ti.symptr(), {}});
                m_vars[sym] = gid;
                m_vars[ti.symptr()] = gid;
            } else {
                m_vars[ti.symptr()] = it1->second;
                m_groups[it1->second].representative = ti.symptr();
            }
            return {};
        }
        const auto gid = it2->second;
        if (it1 == m_vars.end()) {
            m_vars[sym] = gid;
        } else if (it1->second != gid) {
            const auto old_gid = it1->second;
            auto& target = m_groups[gid].type;
            const auto& source = m_groups[old_gid].type;
            if (source && target && source != target)
                return {source, target};
            if (source)
                target = source;
            // Merge groups (removed group stays, but won't be referenced from m_vars)
            for (auto& g : m_vars | std::views::values) {
                if (g == old_gid)
                    g = gid;
            }
        }
        return {};
    }
    // Mapping to concrete type
    TypeInfo r(ti);
    r.set_key({});
    r.set_default_value({});
    const auto found = m_vars.find(sym);
    if (found != m_vars.end()) {
        const auto gid = found->second;
        auto& existing = m_groups[gid].type;
        if (!existing.is_unspecified() && existing != r)
            return {existing};
        existing = r;
        return {};
    }
    // Add new var with new group
    m_groups.push_back({sym, std::move(r)});
    const auto gid = m_groups.size() - 1;
    m_vars[sym] = gid;
    return {};
}

void TypeArgs::add_from(const TypeArgs& other) {
    for (const auto& [sym, gid] : other.m_vars) {
        const auto& group = other.m_groups[gid];
        add(sym, ti_var(group.representative));
        if (sym == group.representative)
            add(sym, group.type);
    }
}


} // namespace xci::script
