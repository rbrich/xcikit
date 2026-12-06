// ValueId.h created on 2026-11-23 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_VALUE_ID_H
#define XCI_SCRIPT_VALUE_ID_H

#include "SymbolTable.h"  // for Index, no_index
#include <deque>

namespace xci::script {

class TypedValue;
class TypeInfo;

/// Strong type pointing into thread-local pool of values (container of Value).
/// Used only during compilation, not in runtime.
/// Note that the compiler is single-thread, so each compiler has its own instance of the pool.
/// Used mainly for struct type default values (TypeInfo::default_value).
class ValueId {
public:
    ValueId() = default;
    explicit ValueId(Index idx) : m_id(idx) {}

    /// Direct access to the pool, subscript with id()
    static std::deque<TypedValue>& value_pool();

    /// Decref all values in pool and empty it (call before exit to avoid ASAN leak reports)
    static void clear_pool();

    // This is costly operation, keep it explicit - don't add it to a constructor
    static ValueId add(TypedValue&& value);

    [[nodiscard]] const TypedValue& get() const;

    friend bool operator==(ValueId a, ValueId b) { return a.m_id == b.m_id; }
    friend bool operator<(ValueId a, ValueId b) { return a.m_id < b.m_id; }

    [[nodiscard]] Index id() const { return m_id; }
    [[nodiscard]] bool empty() const { return m_id == no_index; }
    explicit operator bool() const { return !empty(); }

private:
    Index m_id = no_index;
    Index m_literal_type = no_index;
};


} // namespace xci::script

#endif  // include guard
