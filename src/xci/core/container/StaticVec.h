// StaticVec.h created on 2023-09-25 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2023-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_CORE_STATIC_VEC_H
#define XCI_CORE_STATIC_VEC_H

#include <memory>
#include <span>
#include <algorithm>

namespace xci::core {


/// Like std::vector, but with "static" size (no insert, remove etc.)
/// Does not need to distinguish between capacity and size - it's always
/// size == capacity. This saves one size_t field, making the container class
/// one third smaller.
template <class T>
class StaticVec {
public:
    using value_type = T;
    using const_iterator = const T*;
    using iterator = T*;

    StaticVec() = default;
    explicit StaticVec(size_t size)
            : m_vec(std::make_unique<T[]>(size)), m_size(size) {}
    StaticVec(std::initializer_list<T> r);
    StaticVec(std::span<const T> r);

    StaticVec(const StaticVec& r);
    StaticVec(StaticVec&& r) noexcept;

    StaticVec& operator=(const StaticVec& r);
    StaticVec& operator=(StaticVec&& r) noexcept;

    friend bool operator==(const StaticVec& a, const StaticVec& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
    }

    friend bool operator<(const StaticVec& a, const StaticVec& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end());
    }

    // Lossy resize - does not preserve previous data!
    void reset(size_t new_size);

    bool empty() const { return m_size == 0; }
    size_t size() const { return m_size; }

    iterator begin() { return m_vec.get(); }
    const_iterator begin() const { return m_vec.get(); }

    /// Return the past-the-end iterator.
    auto end(this auto&& self) { return self.begin() + self.m_size; }

    /// Access the first element.
    auto& front(this auto&& self) { return *self.begin(); }

    /// Access the last element.
    auto& back(this auto&& self) { return self.begin()[self.m_size - 1]; }

    /// Access an element by index.
    auto& operator[](this auto&& self, size_t i) { return self.begin()[i]; }

    operator std::span<const T>() const { return {begin(), end()}; }

private:
    std::unique_ptr<T[]> m_vec;
    size_t m_size = 0;
};


template <class T>
std::span<const T> to_span(const std::vector<T>& v) { return {v.data(), v.size()}; }


// ----------------------------------------------------------------------------
// Implementation details


template<class T>
StaticVec<T>::StaticVec(std::initializer_list<T> r)
            : m_vec(std::make_unique<T[]>(r.size())), m_size(r.size())
{
    std::move(r.begin(), r.end(), m_vec.get());
}


template<class T>
StaticVec<T>::StaticVec(std::span<const T> r)
        : m_vec(std::make_unique<T[]>(r.size())), m_size(r.size())
{
    std::copy(r.begin(), r.end(), m_vec.get());
}


template<class T>
StaticVec<T>::StaticVec(const StaticVec& r)
    : m_vec(std::make_unique<T[]>(r.size())), m_size(r.size())
{
    std::copy(r.begin(), r.end(), m_vec.get());
}

template<class T>
StaticVec<T>::StaticVec(StaticVec&& r) noexcept
        : m_vec(std::move(r.m_vec)), m_size(r.size())
{
    r.m_size = 0;
}

template<class T>
auto StaticVec<T>::operator=(const StaticVec& r) -> StaticVec& {
    if (&r == this)
        return *this;
    reset(r.size());
    std::copy(r.begin(), r.end(), m_vec.get());
    return *this;
}

template<class T>
auto StaticVec<T>::operator=(StaticVec&& r) noexcept -> StaticVec& {
    m_vec = std::move(r.m_vec);
    m_size = r.m_size;
    r.m_size = 0;
    return *this;
}

template<class T>
void StaticVec<T>::reset(size_t new_size) {
    m_vec = std::make_unique<T[]>(new_size);
    m_size = new_size;
}


} // namespace xci::core

#endif  // include guard
