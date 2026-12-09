cmake_minimum_required(VERSION 3.21)
project(CACT LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Network Quick Sql)

add_library(cact_decoder STATIC src/decoder.cpp src/opcode_registry.cpp)
target_include_directories(cact_decoder PUBLIC src)
target_link_libraries(cact_decoder PUBLIC Qt6::Core)

add_library(cact_receive STATIC src/chat_stream.cpp src/receive_adapter.cpp src/tcp_reassembler.cpp)
target_link_libraries(cact_receive PUBLIC cact_decoder)

add_library(cact_fixtures STATIC fixtures/synthetic_chat.cpp)
target_include_directories(cact_fixtures PUBLIC fixtures src)
target_link_libraries(cact_fixtures PUBLIC Qt6::Core)

add_library(cact_translation STATIC
    src/translation_backend.h
    src/translation_quantity.cpp
    src/term_dictionary.cpp
    src/ui/ollama_translation.cpp
)
target_include_directories(cact_translation PUBLIC src src/ui)
target_link_libraries(cact_translation PUBLIC Qt6::Core Qt6::Network PRIVATE Qt6::Sql)

add_library(cact_overlay_ui OBJECT
    src/ui/chat_history.cpp
    src/ui/chat_history.h
    src/ui/chat_translation.cpp
    src/ui/overlay.cpp
    src/ui/overlay.h
    src/ui/overlay.qrc
    src/ui/overlay_preferences.cpp
    src/ui/overlay_preferences.h
    src/ui/receive_pipe.cpp
    src/ui/synthetic_replay.cpp
)
target_include_directories(cact_overlay_ui PUBLIC src/ui)
target_link_libraries(cact_overlay_ui PUBLIC cact_receive cact_translation Qt6::Quick PRIVATE cact_fixtures)

add_executable(cact-overlay src/main.cpp)
target_link_libraries(cact-overlay PRIVATE cact_overlay_ui)

option(CACT_BUILD_SCREEN_OCR "Build the X11/XWayland window reader for local screen OCR" OFF)
if(CACT_BUILD_SCREEN_OCR)
    find_package(X11 REQUIRED COMPONENTS Xcomposite)
    add_executable(cact-window-region tools/window_region.cpp)
    target_link_libraries(cact-window-region PRIVATE X11::X11 X11::Xcomposite)
endif()

option(CACT_BUILD_PACKET_PROBE "Build the bounded, read-only game packet probe" OFF)
if(CACT_BUILD_PACKET_PROBE)
    find_path(PCAP_INCLUDE_DIR NAMES pcap/pcap.h REQUIRED)
    find_library(PCAP_LIBRARY NAMES pcap REQUIRED)
    add_executable(cact-packet-probe tools/packet_probe.cpp)
    target_include_directories(cact-packet-probe PRIVATE "${PCAP_INCLUDE_DIR}")
    target_link_libraries(cact-packet-probe PRIVATE cact_receive Qt6::Network "${PCAP_LIBRARY}")
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)

    add_executable(cact-translation-quality tools/translation_quality.cpp fixtures/translation_quality.qrc)
    target_link_libraries(cact-translation-quality PRIVATE cact_translation)
    add_test(NAME cact-translation-fixtures COMMAND cact-translation-quality)
    add_test(NAME cact-translation-semantics-fixtures COMMAND cact-translation-quality
        --cases "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/translation_semantics.json")
    add_test(NAME cact-translation-holdout-fixtures COMMAND cact-translation-quality
        --cases "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/translation_holdout.json")

    add_executable(cact-decoder-test tests/decoder_test.cpp)
    target_link_libraries(cact-decoder-test PRIVATE cact_decoder cact_fixtures Qt6::Test)
    add_test(NAME cact-decoder COMMAND cact-decoder-test)

    add_executable(cact-receive-test tests/receive_test.cpp)
    target_link_libraries(cact-receive-test PRIVATE cact_receive cact_fixtures Qt6::Test)
    add_test(NAME cact-receive COMMAND cact-receive-test)

    add_executable(cact-dictionary-test tests/term_dictionary_test.cpp)
    target_link_libraries(cact-dictionary-test PRIVATE cact_translation Qt6::Sql Qt6::Test)
    add_test(NAME cact-dictionary COMMAND cact-dictionary-test)
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        target_compile_definitions(cact-dictionary-test PRIVATE
            CACT_TERM_EXPORT_PYTHON="${Python3_EXECUTABLE}"
            CACT_TERM_EXPORT_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/export_dictionary.py")
        add_test(NAME cact-translation-evaluation COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/translation_evaluation_test.py" $<TARGET_FILE:cact-translation-quality>)
        add_test(NAME cact-translation-summary COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/translation_summary_test.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/summarize_translation_quality.py")
        set_tests_properties(cact-translation-evaluation cact-translation-summary PROPERTIES TIMEOUT 25)
        if(CACT_BUILD_PACKET_PROBE)
            add_test(NAME cact-packet-probe COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/packet_probe_test.py" $<TARGET_FILE:cact-packet-probe>)
            set_tests_properties(cact-packet-probe PROPERTIES TIMEOUT 20)
        endif()
    endif()

    add_executable(cact-translation-quantity-test tests/translation_quantity_test.cpp)
    target_link_libraries(cact-translation-quantity-test PRIVATE cact_translation Qt6::Test)
    add_test(NAME cact-translation-quantity COMMAND cact-translation-quantity-test)

    add_executable(cact-overlay-test tests/overlay_test.cpp)
    target_link_libraries(cact-overlay-test PRIVATE cact_overlay_ui cact_fixtures Qt6::Test)
    add_test(NAME cact-overlay-offscreen COMMAND cact-overlay-test)
    add_executable(cact-ollama-test tests/ollama_test.cpp)
    target_link_libraries(cact-ollama-test PRIVATE cact_overlay_ui cact_fixtures Qt6::Sql Qt6::Test)
    add_test(NAME cact-ollama-offscreen COMMAND cact-ollama-test)
    add_test(NAME cact-privacy COMMAND ${CMAKE_COMMAND}
        "-DOVERLAY_TEST=$<TARGET_FILE:cact-overlay-test>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/privacy.cmake")
    set_tests_properties(cact-translation-fixtures cact-translation-semantics-fixtures cact-translation-holdout-fixtures
        cact-translation-quantity
        cact-decoder cact-receive cact-dictionary cact-overlay-offscreen cact-ollama-offscreen cact-privacy
        PROPERTIES TIMEOUT 25)
    set_tests_properties(cact-overlay-offscreen cact-ollama-offscreen cact-privacy PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    )
endif()
