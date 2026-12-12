// scope_exit.h created on 2026-12-12 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_COMPAT_SCOPE_EXIT_H
#define XCI_COMPAT_SCOPE_EXIT_H

#if __has_include(<experimental/scope>)
#  include <experimental/scope>
#endif

#include <type_traits>
#include <utility>

namespace xci::compat {

#if defined(__cpp_lib_experimental_scope) && __cpp_lib_experimental_scope >= 201902L
using std::experimental::scope_exit;
#else
// fallback implementation

/// Calls an exit function on destruction unless released.
/// \tparam ExitFunction Callable object type or lvalue reference to a callable.
template <typename ExitFunction>
class [[nodiscard]] scope_exit {
    template <typename Function>
    using ConstructorArg = std::conditional_t<
            std::is_nothrow_constructible_v<ExitFunction, Function>, Function&&, Function&>;

    using MoveArg = std::conditional_t<
            std::is_nothrow_move_constructible_v<ExitFunction>, ExitFunction&&, ExitFunction&>;

public:
    /// Stores the exit function, calling it immediately if storage construction throws.
    /// \param function Cleanup callable, which must not throw when invoked.
    template <typename Function>
    requires (!std::is_same_v<std::remove_cvref_t<Function>, scope_exit>
              && std::is_constructible_v<ExitFunction, Function>)
    explicit scope_exit(Function&& function)
        noexcept(std::is_nothrow_constructible_v<ExitFunction, ConstructorArg<Function>>)
    try
        : m_exit_function(static_cast<ConstructorArg<Function>>(function)) {}
    catch (...) {
        function();
        // A constructor's function-try-block rethrows the exception here.
    }

    /// Transfers the guard's state and releases the source once construction succeeds.
    /// \param other Guard to transfer from.
    scope_exit(scope_exit&& other)
        noexcept(std::is_nothrow_move_constructible_v<ExitFunction>
                 || std::is_nothrow_copy_constructible_v<ExitFunction>)
        requires (std::is_nothrow_move_constructible_v<ExitFunction>
                  || std::is_copy_constructible_v<ExitFunction>)
        : m_exit_function(static_cast<MoveArg>(other.m_exit_function)),
          m_active(std::exchange(other.m_active, false))
    {}

    /// Copy construction, copy/move assignment are disabled.
    scope_exit(const scope_exit&) = delete;
    scope_exit& operator=(const scope_exit&) = delete;
    scope_exit& operator=(scope_exit&&) = delete;

    /// Calls the exit function if the guard is active.
    ~scope_exit() noexcept {
        if (m_active) {
            m_exit_function();
        }
    }

    /// Disarms the guard without calling the exit function.
    void release() noexcept { m_active = false; }

private:
    ExitFunction m_exit_function;
    bool m_active = true;
};

/// Deduces the stored callable type from the exit function.
template <typename ExitFunction>
scope_exit(ExitFunction) -> scope_exit<ExitFunction>;

#endif

} // namespace xci::compat

#endif // include guard
