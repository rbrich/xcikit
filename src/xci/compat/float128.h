// float128.h created on 2023-09-11 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2023-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

// References:
// - https://en.cppreference.com/w/cpp/types/floating-point (C++23 <stdfloat>)
// - https://gcc.gnu.org/onlinedocs/gcc/Floating-Types.html (__float128)
// - https://en.wikipedia.org/wiki/Quadruple-precision_floating-point_format

#ifndef XCI_COMPAT_FLOAT128_H
#define XCI_COMPAT_FLOAT128_H

#include <xci/config.h>

#include <cmath>
#include <limits>
#include <string>

#if defined(HAVE_STDFLOAT128_TO_CHARS)
#include <charconv>
#elif defined(HAVE_QUADMATH)
// Clang can link libquadmath without having GCC's quadmath.h on its include path.
extern "C" int quadmath_snprintf(char*, std::size_t, const char*, ...) noexcept;
#else
#include <iomanip>
#include <sstream>
#endif

#if defined(__STDCPP_FLOAT128_T__)
#include <stdfloat>

using float128 = std::float128_t;

#elif defined(HAVE_GNU_EXT_FLOAT128)

using float128 = __float128;

#else

// Fake it, but make sure it's 128bits wide
struct float128 {
    using type = long double;
    union {
        type value;
        char __storage[16];
    };

    float128(type v) : value(v) {}
    operator type() const noexcept { return value; }
};

template<> class std::numeric_limits<float128> {
public:
    using base = std::numeric_limits<float128::type>;
    static constexpr int digits = base::digits;
    static constexpr int digits10 = base::digits10;
    static constexpr int max_digits10 = base::max_digits10;
};

#endif

namespace xci::compat {

using std::isnan;

#if !defined(__STDCPP_FLOAT128_T__)
/// Extend std::isnan for float128
inline bool isnan(float128 value) noexcept
{
#if defined(HAVE_GNU_EXT_FLOAT128)
    return __builtin_isnan(value);
#else
    return std::isnan(value.value);
#endif
}
#endif


/// Format a floating-point value with its decimal precision.
/// \param value  Value to format.
/// \return The formatted value or "<formatting error>" on conversion failure.
inline std::string float128_to_string(float128 value)
{
#if defined(HAVE_STDFLOAT128_TO_CHARS) || defined(HAVE_QUADMATH)
    // Binary128 has 33 decimal digits of precision, even when numeric_limits
    // is not specialized for __float128. Leave room for the sign and exponent.
    char buf[64];
#   if defined(HAVE_STDFLOAT128_TO_CHARS)
    const auto [end, ec] = std::to_chars(buf, buf + sizeof buf, value,
                                         std::chars_format::general, 33);
    if (ec == std::errc{})
        return {buf, end};
#   else
    const int len = quadmath_snprintf(buf, sizeof buf, "%.33Qg", value);
    if (len >= 0 && size_t(len) < sizeof buf)
        return {buf, size_t(len)};
#   endif
    return "<formatting error>";
#else
    // Fall back to long double when neither binary128 formatter is available.
    std::ostringstream sbuf;
    sbuf << std::setprecision(std::numeric_limits<long double>::digits10)
         << static_cast<long double>(value);
    return sbuf.str();
#endif
}

} // namespace xci::compat

#endif // include guard
