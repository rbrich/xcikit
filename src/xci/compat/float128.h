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

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <system_error>

#if defined(HAVE_STDFLOAT128_TO_CHARS)
#include <charconv>
#elif defined(HAVE_QUADMATH)
// Clang can link libquadmath without having GCC's quadmath.h on its include path.
extern "C" int quadmath_snprintf(char*, std::size_t, const char*, ...) noexcept;
extern "C" __float128 strtoflt128(const char*, char**) noexcept;
extern "C" __float128 fmodq(__float128, __float128) noexcept;
extern "C" __float128 powq(__float128, __float128) noexcept;
#else
#include <iomanip>
#include <locale>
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


/// Floating-point remainder of `x / y`.
/// Computed in long double precision when no binary128 implementation is available.
/// \param x  Dividend.
/// \param y  Divisor.
/// \return The remainder, with the sign of `x`.
inline float128 fmod(float128 x, float128 y) noexcept
{
#if defined(__STDCPP_FLOAT128_T__)
    return std::fmod(x, y);
#elif defined(HAVE_QUADMATH)
    return ::fmodq(x, y);
#else
    return ::fmodl(static_cast<long double>(x), static_cast<long double>(y));
#endif
}


/// Raise `x` to the power `y`.
/// Computed in long double precision when no binary128 implementation is available.
/// \param x  Base.
/// \param y  Exponent.
/// \return `x` raised to the power `y`.
inline float128 pow(float128 x, float128 y) noexcept
{
#if defined(__STDCPP_FLOAT128_T__)
    return std::pow(x, y);
#elif defined(HAVE_QUADMATH)
    return ::powq(x, y);
#else
    return ::powl(static_cast<long double>(x), static_cast<long double>(y));
#endif
}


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


/// Parse a decimal floating-point number.
/// Parsed in long double precision when no binary128 parser is available.
/// A number too small to be represented is rounded to zero.
/// \param str         The number, without any surrounding characters.
/// \param[out] value  The parsed value. Unchanged on error.
/// \return `std::errc{}` on success, `result_out_of_range` on overflow,
///         `invalid_argument` when `str` is not entirely a number.
inline std::errc float128_from_string(const std::string& str, float128& value)
{
#if defined(HAVE_STDFLOAT128_TO_CHARS)
    float128 res = 0;
    const char* const str_end = str.data() + str.size();
    const auto [end, ec] = std::from_chars(str.data(), str_end, res);
    if (ec == std::errc::invalid_argument || end != str_end)
        return std::errc::invalid_argument;
    // from_chars doesn't distinguish overflow from underflow. The range of long double
    // is not wider, so it gives infinity or zero respectively.
    if (ec != std::errc{} && std::abs(std::strtold(str.c_str(), nullptr)) > 1)
        return ec;
#elif defined(HAVE_QUADMATH)
    char* end = nullptr;
    errno = 0;
    const float128 res = strtoflt128(str.c_str(), &end);
    if (str.empty() || end != str.c_str() + str.size())
        return std::errc::invalid_argument;
    // ERANGE may be reported also for underflow, which is fine.
    if (errno == ERANGE && __builtin_isinf(res))
        return std::errc::result_out_of_range;
#else
    std::istringstream is(str);
    is.imbue(std::locale::classic());
    long double res = 0;
    is >> res;
    if (!is.eof())
        return std::errc::invalid_argument;
    if (str.empty())
        return std::errc::invalid_argument;
    // The stream may fail also for underflow, which is fine.
    if (is.fail() && std::abs(res) >= std::numeric_limits<long double>::max())
        return std::errc::result_out_of_range;
#endif
    value = res;
    return {};
}

} // namespace xci::compat

#endif // include guard
