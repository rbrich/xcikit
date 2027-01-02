// Stack.h created on 2019-05-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_STACK_H
#define XCI_SCRIPT_STACK_H

#include "Value.h"
#include "Error.h"
#include <xci/core/container/ChunkedStack.h>
#include <cstddef>  // byte
#include <vector>
#include <ostream>

namespace xci::script {

class Function;
class ModuleManager;


/// Call stack
///
/// The main stack grows to lower addresses. It has small initial size,
/// but is reallocated when full (up to maximum allowed size).
///
/// Includes two auxiliary stacks:
/// - TypeInfo stack for keeping record of types of data on main stack
///   (this is optional, might be disabled for non-debug programs)
/// - Frame stack for keeping record of called functions and return addresses
///
/// Also keeps track of current set of I/O streams. Enter/leave functions
/// modify the current streams, push the original stream on main stack
/// and restore it from there.

class Stack {
public:
    Stack() = default;
    explicit Stack(size_t init_capacity) : m_stack_capacity(init_capacity) {}

    using StackAbs = size_t;  // address into stack, zero is the bottom (this is basically negative address, bad for reasoning, but it's stable when stack grows)
    using StackRel = size_t;  // address into stack, zero is stack pointer (top of the stack, address grows to the bottom)
    using CodeOffs = size_t;  // instruction pointer (bytecode offset from beginning of the function)

    StackRel to_rel(StackAbs abs) const { return size() - abs; }
    StackAbs to_abs(StackRel rel) const { return size() - rel; }

    void push(const Value& v);
    void push(const TypedValue& v) { push(v.value()); }

    Value pull(const TypeInfo& ti);
    TypedValue pull_typed(const TypeInfo& ti) { return {pull(ti), ti}; }

    template <ValueT T>
    T pull() {
        // create empty value
        T v;
        pop_type(v);
        // read value from stack
        m_stack_pointer += v.read(data());
        return v;
    }

    Value get(StackRel pos, const TypeInfo& ti) const;
    Value get(StackRel pos, Type type) const;  // cannot be used for Tuple
    void* get_ptr(StackRel pos) const;
    void clear_ptr(StackRel pos);

    // Copy `size` bytes from `addr` to top of the stack
    void copy(StackRel pos, size_t size);

    // Remove bytes in range `first` .. `first + size` from top of the stack.
    // Exactly `size` bytes is removed.
    // E.g.:
    //      drop(0, 4) removes top 4 bytes
    //      drop(4, 2) leaves top 4 bytes and removes following 2
    //      drop(4, 0) is no-op
    void drop(StackRel first, size_t size);

    // Swap two values on top of the stack.
    // Top `first` bytes are swapped with `second` bytes below them.
    void swap(size_t first, size_t second);

    bool empty() const { return m_stack_capacity == m_stack_pointer; }
    StackAbs size() const { return m_stack_capacity - m_stack_pointer; }
    size_t capacity() const { return m_stack_capacity; }
    static constexpr size_t max_capacity() { return m_stack_max; }

    // Get moving pointer to top of the stack (the lowest valid address)
    // The address changes with each operation.
    std::byte* data() const { return &m_stack[m_stack_pointer]; }

    // ------------------------------------------------------------------------
    // Type tracking

    size_t n_values() const { return m_stack_types.size(); }
    Type top_type() const { return m_stack_types.back(); }

    // ------------------------------------------------------------------------
    // Function return addresses

    struct Frame {
        const Function& function;
        CodeOffs instruction;  // return address
        StackAbs base;  // parameters are below base, local variables above
        explicit Frame(const Function& fun, CodeOffs ins, size_t base)
                : function(fun), instruction(ins), base(base) {}
    };

    /// Push a frame for the called function. The top frame points to currently running function.
    /// Throws `stack_overflow` if there are already `max_frames()` frames. The data stack
    /// has its own limit, but it doesn't stop a recursion that leaves no data on the stack.
    /// \param fun      The called function. It must outlive the frame.
    void push_frame(const Function& fun);
    void pop_frame() { m_frame.pop(); --m_n_frames; }
    auto& frame(this auto&& self) { return self.m_frame.top(); }
    const Frame& frame(size_t pos) const { return m_frame[pos]; }
    size_t n_frames() const { return m_n_frames; }
    static constexpr size_t max_frames() { return m_frames_max; }

    // top frame's module
    const Module& module() const;
    const ModuleManager& module_manager() const;

    // ------------------------------------------------------------------------
    // Unwinding

    /// Pop all stack frames.
    /// \returns  Trace made from the frames, the innermost first.
    StackTrace unwind_frames();

    /// Release and drop values from top of the stack.
    /// \param size     Target size of the stack. Values below this address are kept.
    void unwind_values(StackAbs size);

    /// Register a cleanup: a closure on top of the stack, with its arguments below it.
    /// It is to be executed when the stack is unwound because of a runtime error.
    void push_cleanup() { m_cleanups.push_back(size()); }

    /// Unregister the last registered cleanup.
    /// \returns  Stack size at the time of registration, i.e. address of the closure.
    StackAbs pop_cleanup();

    bool has_cleanup() const { return !m_cleanups.empty(); }

    // ------------------------------------------------------------------------
    // I/O Streams
    // Here we store the initial streams. As the program runs, these values
    // are swapped to stack and back. Effectively, the values here are
    // "top of the stack" and the previous values are stored on the value stack.

    struct Streams {
        value::Stream in { Stream::default_stdin() };
        value::Stream out { Stream::default_stdout() };
        value::Stream err { Stream::default_stderr() };

        ~Streams() {
            in.decref();
            out.decref();
            err.decref();
        }
    };

    script::Stream stream_in() const { return m_streams.in.value(); }
    script::Stream stream_out() const { return m_streams.out.value(); }
    script::Stream stream_err() const { return m_streams.err.value(); }

    void swap_stream_in(value::Stream& in) { std::swap(m_streams.in, in); }
    void swap_stream_out(value::Stream& out) { std::swap(m_streams.out, out); }
    void swap_stream_err(value::Stream& err) { std::swap(m_streams.err, err); }

    const value::Stream& get_stream_in() { m_streams.in.incref(); return m_streams.in; }
    const value::Stream& get_stream_out() { m_streams.out.incref(); return m_streams.out; }
    const value::Stream& get_stream_err() { m_streams.err.incref(); return m_streams.err; }

    // ------------------------------------------------------------------------

    friend std::ostream& operator<<(std::ostream& os, const Stack& v);

    // reserve more space for stack, returning new free space
    size_t grow();

private:
    void push_type(const Value& v);

    // throw if the stack would underflow
    // or when the top isn't compatible with the type
    void pop_type(const Value& v);

    static constexpr size_t m_stack_max = size_t(100*1024*1024);
    size_t m_stack_capacity = 1024;
    size_t m_stack_pointer = m_stack_capacity;
    std::unique_ptr<std::byte[]> m_stack = std::make_unique<std::byte[]>(m_stack_capacity);
    std::vector<Type> m_stack_types;
    static constexpr size_t m_frames_max = 1'000'000;
    // Start with a reasonably big bucket. The first bucket is never deallocated,
    // so the calls don't allocate until the recursion gets deeper than that.
    core::ChunkedStack<Frame> m_frame { 4095 };  //  4095 * sizeof(Frame) = ~96kB
    size_t m_n_frames = 0;  // same as m_frame.size(), which isn't O(1)
    std::vector<StackAbs> m_cleanups;  // see push_cleanup()
    Streams m_streams;
};


static_assert(sizeof(Stack::Frame) >= core::ChunkedStack<Stack::Frame>::bucket_header_size(),
    "The ChunkedStack bucket header takes space of more than one frame, so 4095 frames don't fit in 96kiB");


} // namespace xci::script

#endif // include guard
