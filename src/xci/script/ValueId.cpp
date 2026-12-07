// ValueId.cpp created on 2026-11-23 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "ValueId.h"
#include "Value.h"

#include <ranges>


namespace xci::script {


static thread_local std::deque<TypedValue> tl_value_pool;


std::deque<TypedValue>& ValueId::value_pool()
{
    return tl_value_pool;
}

void ValueId::clear_pool()
{
    for (auto& val : tl_value_pool) {
        val.decref();
    }
    tl_value_pool.clear();
}


ValueId ValueId::add(TypedValue&& value)
{
    const auto it = std::ranges::find_if(tl_value_pool, [&value](const TypedValue& pooled) {
        return value.value() == pooled.value() && value.type_info() == pooled.type_info();
    });
    if (it != tl_value_pool.end()) {
        value.decref();  // we don't save the new value -> release it (note that newly created values have refcount=1)
        return ValueId(it - tl_value_pool.begin());
    }
    tl_value_pool.emplace_back(std::move(value));
    return ValueId(tl_value_pool.size() - 1);
}

const TypedValue& ValueId::get() const
{
    assert(m_id < tl_value_pool.size());
    return tl_value_pool[m_id];
}


} // namespace xci::script
