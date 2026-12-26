# Fire Script compiler/interpreter
add_library(repl STATIC
    BytecodeTracer.cpp
    Options.cpp
    Program.cpp
    Repl.cpp
    ReplCommand.cpp
    Highlighter.cpp
)

target_link_libraries(repl PUBLIC
    xci-core
    xci-script
    PRIVATE range-v3::range-v3
)

add_executable(fire main.cpp)
target_link_libraries(fire PRIVATE repl)

if (EMSCRIPTEN)
    target_link_options(fire PRIVATE
        --bind --closure=1 -sMODULARIZE=1 -sEXPORT_NAME=createModule
        -lidbfs.js --pre-js=${CMAKE_SOURCE_DIR}/extras/fire_script_js/pre.js
        --preload-file=${XCIKIT_BINARY_DIR}/share/xcikit/script@share/script)
    install(
        FILES
            ${CMAKE_CURRENT_BINARY_DIR}/fire.wasm
            ${CMAKE_CURRENT_BINARY_DIR}/fire.data
        DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(TARGETS fire EXPORT xcikit DESTINATION ${CMAKE_INSTALL_BINDIR})

if (BUILD_TESTS)
    include(XciAddCatchTest)
    add_catch_test(test_highlighter SOURCES tests/test_highlighter.cpp LINK repl)
    add_catch_test(test_repl SOURCES tests/test_repl.cpp LINK repl)
    if (EMSCRIPTEN)
        target_link_options(test_repl PRIVATE --embed-file=${XCIKIT_BINARY_DIR}/share/xcikit/script@share/script)
    else()
        add_catch_test(test_options SOURCES tests/test_options.cpp LINK repl)
    endif()
endif()
