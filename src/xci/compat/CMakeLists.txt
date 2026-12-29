# ------------------- #
# Library: xci-compat #
# ------------------- #

add_library(xci-compat INTERFACE)
add_library(xcikit::xci-compat ALIAS xci-compat)

target_compile_features(xci-compat INTERFACE cxx_std_${XCI_CXX_STANDARD})
target_include_directories(xci-compat INTERFACE ${XCI_INCLUDE_DIRS})
if (HAVE_QUADMATH)
    target_link_libraries(xci-compat INTERFACE quadmath)
endif()
if (EMSCRIPTEN)
    # Without this, long double (used for float128) is printed only in double precision.
    target_link_options(xci-compat INTERFACE -sPRINTF_LONG_DOUBLE=1)
endif()

target_sources(xci-compat
    PUBLIC
    FILE_SET HEADERS
    BASE_DIRS ${CMAKE_SOURCE_DIR}/src
    FILES
        dl.h
        float128.h
        int128.h
        macros.h
        unistd.h
        windows.h
)

# ------- #
# Install #
# ------- #

if (XCI_INSTALL_DEVEL)
    install(TARGETS xci-compat
        EXPORT xcikit
        FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
endif()
