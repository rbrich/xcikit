# ------------- #
#     Tests     #
# ------------- #

include(XciAddCatchTest)

add_catch_test(test_core SOURCES test_core.cpp LINK xci-core)
if (EMSCRIPTEN)
    target_link_options(test_core PRIVATE --embed-file=${XCIKIT_BINARY_DIR}/include/xci/config.h@test_file)
    add_link_options(-sEXIT_RUNTIME=1)
endif()

add_catch_test(test_math SOURCES test_math.cpp LINK xci-core)
add_catch_test(test_chunked_stack SOURCES test_chunked_stack.cpp LINK xci-core)
add_catch_test(test_indexed_map SOURCES test_indexed_map.cpp LINK xci-core)
add_catch_test(test_static_vec SOURCES test_static_vec.cpp LINK xci-core)
add_catch_test(test_argparser SOURCES test_argparser.cpp LINK xci-core)
add_catch_test(test_edit_buffer SOURCES test_edit_buffer.cpp LINK xci-core)
add_catch_test(test_string_pool SOURCES test_string_pool.cpp LINK xci-core)

if (NOT EMSCRIPTEN)
    add_catch_test(test_eventloop SOURCES test_eventloop.cpp LINK xci-core)
endif()

if (XCI_CONFIG)
    add_catch_test(test_config SOURCES test_config.cpp LINK xci-config)
endif()

if (XCI_DATA)
    add_catch_test(test_data SOURCES test_data.cpp LINK xci-data)
    add_catch_test(test_data_binary SOURCES test_data_binary.cpp LINK xci-data)
    add_catch_test(test_coding SOURCES test_coding.cpp LINK xci-data)
endif()

if (XCI_SCRIPT)
    add_catch_test(test_script SOURCES test_script.cpp script/test_lexer.cpp script/test_parser.cpp LINK xci-script)
    if (EMSCRIPTEN)
        target_link_options(test_script PRIVATE --embed-file=${XCIKIT_BINARY_DIR}/share/xcikit/script@share/script)
    endif()
endif()

if (XCI_GRAPHICS)
    add_catch_test(test_graphics SOURCES test_graphics.cpp LINK xci-graphics)
endif()

if (XCI_WIDGETS)
    add_catch_test(test_widgets SOURCES test_widgets.cpp LINK xci-widgets xci-text xci-graphics)
endif()
