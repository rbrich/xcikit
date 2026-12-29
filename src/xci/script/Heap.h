// Heap.h created on 2019-08-17 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_HEAP_H
#define XCI_SCRIPT_HEAP_H

#include <xci/core/bit.h>
#include <cstddef>  // byte
#include <cstdint>

namespace xci::script {


/// Manually reference-counted heap slot
///
/// Every instance on the stack should increase refcount by one.
/// Single instance pulled off the stack retains one refcount, which needs to be
/// manually decreased before destroying the object.
///
/// The slot has a header followed by user data.
/// Header is:
/// * 4B refcount
/// * zB pointer to deleter - a function to be called before destroying the slot
class HeapSlot {
public:
    using RefCount = uint32_t;
    using Deleter = void(*)(std::byte* data);
    static constexpr size_t header_size = sizeof(RefCount) + sizeof(Deleter);

    /// Create an unallocated slot (NULL)
    HeapSlot() = default;

    /// Bind to existing slot (refcount is managed inside the slot)
    explicit HeapSlot(std::byte* slot) : m_slot(slot) {}

    /// Allocate new slot with refcount = 1
    explicit HeapSlot(size_t user_size, Deleter deleter = nullptr);

    // Copy/move the slot pointer. Refcount is not changed, call incref/decref explicitly.
    HeapSlot(const HeapSlot& other) = default;
    HeapSlot(HeapSlot&& other) noexcept : m_slot(other.m_slot) { other.m_slot = nullptr; }
    HeapSlot& operator =(const HeapSlot& rhs) = default;
    HeapSlot& operator =(HeapSlot&& rhs) noexcept { std::swap(m_slot, rhs.m_slot); return *this; }

    /// Write the slot pointer to buffer (the data stay where they are)
    void write(std::byte* buffer) const { std::memcpy(buffer, &m_slot, sizeof(m_slot)); }

    /// Read the slot pointer from buffer
    void read(const std::byte* buffer) { std::memcpy(&m_slot, buffer, sizeof(m_slot)); }

    /// Query refcount. Unallocated slot has refcount 0. Allocated slot has refcount 1 or more.
    RefCount refcount() const;

    /// Increase refcount of allocated slot. Unallocated slot stays at refcount 0.
    void incref() const;  // const: only the pointed-to slot is modified, not m_slot

    /// Decrease refcount. When it reaches 0, call the deleter (if any) and free the slot.
    /// Does nothing if the slot is unallocated (NULL).
    /// The slot pointer is not reset when freed, to help diagnose unpaired incref/decref.
    /// It is left dangling: don't use this or any other copy of the HeapSlot afterwards.
    /// \returns true if the slot was freed
    bool decref() const;  // const: object in the slot may be deleted, but m_slot itself is not modified

    /// Get pointer to data (skip header with refcount and deleter).
    /// \returns pointer or NULL if the slot is not allocated
    std::byte* data() { return data_(); }
    const std::byte* data() const { return data_(); }

    /// Get pointer to slot header (points to 4B refcount)
    /// \returns pointer or NULL if the slot is not allocated
    const std::byte* slot() const { return m_slot; }

    /// Release the object, ignoring refcount, not calling deleter.
    /// Use only after bit-copying the data to another HeapSlot.
    void release() { delete[] m_slot; m_slot = nullptr; }

    bool operator==(const HeapSlot&) const = default;
    explicit operator bool() const { return m_slot != nullptr; }

private:
    std::byte* data_() const { return m_slot == nullptr ? nullptr : m_slot + header_size; }

    std::byte* m_slot = nullptr;
};


} // namespace xci::script

#endif // include guard
