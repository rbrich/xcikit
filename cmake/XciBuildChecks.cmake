include(CheckCXXSourceCompiles)

check_cxx_source_compiles("
#include <string>
#ifdef __GLIBCXX__
int main() {}
#endif
" HAVE_LIBSTDCXX)

check_cxx_source_compiles("#include <cstring>
void is_char_p(char *) {}
int main() { char buf[100]; is_char_p(strerror_r(0, buf, 100)); }
" HAVE_GNU_STRERROR_R)

if (NOT HAVE_GNU_STRERROR_R)
    check_cxx_source_compiles("#include <cstring>
    void is_int(int) {}
    int main() { char buf[100]; is_int(strerror_r(0, buf, 100)); }
    " HAVE_XSI_STRERROR_R)
endif()


# Float128

check_cxx_source_compiles("using float128 = __float128; int main() {}" HAVE_GNU_EXT_FLOAT128)

block(PROPAGATE HAVE_STDFLOAT128_TO_CHARS HAVE_QUADMATH)
    set(CMAKE_CXX_STANDARD 23)
    check_cxx_source_compiles([=[
        #include <stdfloat>
        #include <charconv>
        int main() {
            char buf[64];
            std::float128_t value = 1;
            const auto res = std::to_chars(buf, buf + sizeof buf, value,
                                           std::chars_format::general, 33);
            return int(std::from_chars(buf, res.ptr, value).ec);
        }
    ]=] HAVE_STDFLOAT128_TO_CHARS)
    if (NOT HAVE_STDFLOAT128_TO_CHARS AND HAVE_GNU_EXT_FLOAT128)
        set(CMAKE_REQUIRED_LIBRARIES quadmath)
        check_cxx_source_compiles([=[
            #include <cstddef>
            extern "C" int quadmath_snprintf(char*, std::size_t, const char*, ...) noexcept;
            extern "C" __float128 strtoflt128(const char*, char**) noexcept;
            int main() {
                char buf[64];
                return quadmath_snprintf(buf, sizeof buf, "%.33Qg", strtoflt128("1", nullptr));
            }
        ]=] HAVE_QUADMATH)
    endif()
endblock()
