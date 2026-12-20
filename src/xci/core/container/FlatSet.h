// FlatSet.h created on 2020-10-05 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_CORE_CONTAINER_FLAT_SET_H
#define XCI_CORE_CONTAINER_FLAT_SET_H

#include <algorithm>
#include <utility>
#include <vector>

namespace xci::core {


template <typename T>
class FlatSet {
public:
    template<typename... Args>
    void emplace(Args&& ...args) {
        T elem(std::forward<Args>(args)...);
        auto pos = std::lower_bound(m_elems.begin(), m_elems.end(), elem);
        if (pos == m_elems.end() || elem < *pos)
            m_elems.insert(pos, std::move(elem));
    }
    bool contains(const T& elem) const {
        return std::binary_search(m_elems.begin(), m_elems.end(), elem);
    }
    size_t size() const noexcept { return m_elems.size(); }
private:
    std::vector<T> m_elems;
};


} // namespace xci::core

#endif // include guard
