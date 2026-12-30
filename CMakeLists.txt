cmake_minimum_required(VERSION 3.21)
project(CACT VERSION 0.2.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Network Quick Sql)
# The optional foreground launcher is never run by the build or at application startup.
set(CACT_LLAMA_ARGS "-hf tencent/Hy-MT3-1.8B-GGUF:Q4_K_M --alias hy-mt3 --host 127.0.0.1 --port 18080 --device none -ngl 0 -t 2 -tb 2 -c 2048 -np 1 --poll 0 --no-webui")
if(NOT WIN32)
    configure_file(tools/openai_connection.py cact-openai-connection.py COPYONLY)
    configure_file(tools/CACT-Local-LLM.sh.in CACT-Local-LLM.sh
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
        @ONLY NEWLINE_STYLE LF)
endif()

add_library(cact_decoder STATIC src/decoder.cpp src/normal_frame_log.cpp src/opcode_registry.cpp)
target_include_directories(cact_decoder PUBLIC src)
target_link_libraries(cact_decoder PUBLIC Qt6::Core)

add_library(cact_receive STATIC src/chat_stream.cpp src/direct_chat_log.cpp src/ipv4_chat_packet.cpp src/packet_chat.cpp
    src/receive_adapter.cpp src/tcp_reassembler.cpp)
target_link_libraries(cact_receive PUBLIC cact_decoder)

add_library(cact_fixtures STATIC fixtures/synthetic_chat.cpp)
target_include_directories(cact_fixtures PUBLIC fixtures src)
target_link_libraries(cact_fixtures PUBLIC Qt6::Core)

add_library(cact_translation STATIC
    data/cact_chat_rules.qrc
    src/chat_rules.cpp
    src/cloud_translation_prompt.cpp
    src/diagnostic_log.cpp
    src/gemini_translation.cpp
    src/local_chat.cpp
    src/openai_translation.cpp
    src/translation_backend.h
    src/translation_http.cpp
    src/translation_quantity.cpp
    src/term_dictionary.cpp
)
if(NOT WIN32)
    target_sources(cact_translation PRIVATE src/ui/ollama_translation.cpp)
endif()
add_custom_target(cact_build_version
    COMMAND "${CMAKE_COMMAND}" "-DVERSION=${PROJECT_VERSION}" "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/cact_build_version.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_version.cmake"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/cact_build_version.h"
    VERBATIM)
add_dependencies(cact_translation cact_build_version)
target_include_directories(cact_translation PUBLIC src src/ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(cact_translation PUBLIC Qt6::Core Qt6::Network PRIVATE Qt6::Sql)

add_library(cact_overlay_ui OBJECT
    src/ui/chat_history.cpp
    src/ui/chat_history.h
    src/ui/chat_log.cpp
    src/ui/chat_translation.cpp
    src/ui/local_model.cpp
    src/ui/openai_connection.cpp
    src/ui/outgoing_style.cpp
    src/ui/outgoing_style.h
    src/ui/outgoing_translation.cpp
    src/ui/outgoing_translation.h
    src/ui/overlay.cpp
    src/ui/overlay.h
    src/ui/overlay_x11.cpp
    src/ui/overlay_x11.h
    src/ui/overlay.qrc
    src/ui/overlay_preferences.cpp
    src/ui/settings_migration.cpp
    src/ui/overlay_preferences.h
    src/ui/public_screen.cpp
    src/ui/receive_pipe.cpp
    src/ui/region_translation.cpp
    src/ui/region_translation.h
    src/ui/synthetic_replay.cpp
)
target_include_directories(cact_overlay_ui PUBLIC src/ui)
target_link_libraries(cact_overlay_ui PUBLIC cact_receive cact_translation Qt6::Quick Qt6::Sql PRIVATE cact_fixtures)

if(WIN32)
    target_sources(cact_overlay_ui PRIVATE src/ui/windows_game_focus.cpp src/ui/windows_game_focus.h
        src/ui/windows_screen_reader.cpp src/ui/windows_screen_reader.h)
    target_link_libraries(cact_overlay_ui PUBLIC gdi32)
endif()

if(NOT WIN32)
    find_package(X11 QUIET COMPONENTS Xext xcb)
    if(X11_FOUND)
        target_compile_definitions(cact_overlay_ui PRIVATE CACT_HAS_X11_SHAPE)
        target_link_libraries(cact_overlay_ui PRIVATE X11::X11 X11::Xext X11::xcb)
    endif()
    add_executable(cact-overlay src/main.cpp)
    target_link_libraries(cact-overlay PRIVATE cact_overlay_ui)
endif()

option(CACT_BUILD_CHATGPT_PROTOTYPE "Build the Windows overlay prototype" ${WIN32})
if(CACT_BUILD_CHATGPT_PROTOTYPE)
    add_executable(cact-chatgpt-prototype WIN32 src/chatgpt_prototype.cpp)
    target_link_libraries(cact-chatgpt-prototype PRIVATE cact_overlay_ui)
    if(WIN32)
        enable_language(RC)
        configure_file(packaging/windows/version.rc.in cact-version.rc @ONLY)
        target_sources(cact-chatgpt-prototype PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/cact-version.rc")
        find_path(CACT_NPCAP_INCLUDE_DIR NAMES pcap/pcap.h REQUIRED)
        add_executable(cact-windows-chat-capture tools/windows_chat_capture.cpp)
        target_sources(cact-windows-chat-capture PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/cact-version.rc")
        target_include_directories(cact-windows-chat-capture PRIVATE "${CACT_NPCAP_INCLUDE_DIR}")
        target_link_libraries(cact-windows-chat-capture PRIVATE cact_receive Qt6::Network iphlpapi ws2_32)
        set_target_properties(cact-chatgpt-prototype PROPERTIES OUTPUT_NAME CACT-Windows-Prototype)
        set(cact_windows_dir "$<TARGET_FILE_DIR:cact-chatgpt-prototype>")
        file(GENERATE OUTPUT "${cact_windows_dir}/doc/index.html" INPUT doc/index.html)
        file(GENERATE OUTPUT "${cact_windows_dir}/CACT-ChatGPT-Test.cmd"
            INPUT tools/CACT-ChatGPT-Test.cmd NEWLINE_STYLE CRLF)
        configure_file(tools/CACT-Local-LLM.cmd.in CACT-Local-LLM.cmd.configured @ONLY)
        file(GENERATE OUTPUT "${cact_windows_dir}/CACT-Local-LLM.cmd"
            INPUT "${CMAKE_CURRENT_BINARY_DIR}/CACT-Local-LLM.cmd.configured" NEWLINE_STYLE CRLF)
        file(GENERATE OUTPUT "${cact_windows_dir}/cact-openai-connection.py" INPUT tools/openai_connection.py)

        option(CACT_BUNDLE_WINDOWS_AUTH "Fetch and stage the Windows x64 ChatGPT authentication runtime" OFF)
        if(CACT_BUNDLE_WINDOWS_AUTH)
            add_custom_target(cact-windows-auth-runtime
                COMMAND "${CMAKE_COMMAND}" "-DDESTINATION=${cact_windows_dir}/python"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/windows_auth.cmake"
                COMMENT "Preparing the Windows x64 ChatGPT authentication runtime" VERBATIM)
            add_dependencies(cact-chatgpt-prototype cact-windows-auth-runtime)
            # Only stage the application, never the build tree, tests or user data.
            install(TARGETS cact-chatgpt-prototype cact-windows-chat-capture
                RUNTIME DESTINATION . COMPONENT WindowsApp)
            install(FILES "${cact_windows_dir}/CACT-ChatGPT-Test.cmd"
                "${cact_windows_dir}/CACT-Local-LLM.cmd"
                "${cact_windows_dir}/cact-openai-connection.py"
                DESTINATION . COMPONENT WindowsApp)
            install(FILES LICENSE PRIVACY.md CODE_SIGNING.md THIRD_PARTY.md DESTINATION . COMPONENT WindowsApp)
            install(FILES doc/index.html DESTINATION doc COMPONENT WindowsApp)
            install(DIRECTORY "${cact_windows_dir}/python" DESTINATION . COMPONENT WindowsApp
                PATTERN ".cact-runtime" EXCLUDE PATTERN "__pycache__" EXCLUDE PATTERN "*.pyc" EXCLUDE)
        endif()
    endif()
endif()

option(CACT_BUILD_SCREEN_OCR "Build the X11/XWayland window reader for local screen OCR" OFF)
if(CACT_BUILD_SCREEN_OCR)
    find_package(X11 REQUIRED COMPONENTS Xcomposite)
    add_executable(cact-window-region tools/window_region.cpp)
    target_link_libraries(cact-window-region PRIVATE X11::X11 X11::Xcomposite)
    add_dependencies(cact-overlay cact-window-region)
    install(TARGETS cact-overlay cact-window-region RUNTIME DESTINATION . COMPONENT LinuxApp)
    install(PROGRAMS tools/CACT "${CMAKE_CURRENT_BINARY_DIR}/CACT-Local-LLM.sh"
        DESTINATION . COMPONENT LinuxApp)
    install(FILES tools/screen_chat_ocr.py "${CMAKE_CURRENT_BINARY_DIR}/cact-openai-connection.py"
        DESTINATION . COMPONENT LinuxApp)
    install(FILES LICENSE PRIVACY.md CODE_SIGNING.md THIRD_PARTY.md DESTINATION . COMPONENT LinuxApp)
    install(FILES doc/linux.html DESTINATION doc COMPONENT LinuxApp)
endif()

option(CACT_BUILD_PACKET_PROBE "Build the bounded, read-only game packet probe" OFF)
if(CACT_BUILD_PACKET_PROBE)
    find_package(Threads REQUIRED)
    find_path(PCAP_INCLUDE_DIR NAMES pcap/pcap.h REQUIRED)
    find_library(PCAP_LIBRARY NAMES pcap REQUIRED)
    add_executable(cact-packet-probe tools/packet_probe.cpp)
    target_include_directories(cact-packet-probe PRIVATE "${PCAP_INCLUDE_DIR}")
    target_link_libraries(cact-packet-probe PRIVATE cact_receive Qt6::Network Threads::Threads "${PCAP_LIBRARY}")
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)

    add_executable(cact-settings-migration-test tests/settings_migration_test.cpp)
    target_link_libraries(cact-settings-migration-test PRIVATE cact_overlay_ui Qt6::Test)
    add_test(NAME cact-settings-migration COMMAND cact-settings-migration-test)
    set_tests_properties(cact-settings-migration PROPERTIES TIMEOUT 25
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

    add_executable(cact-decoder-test tests/decoder_test.cpp)
    target_link_libraries(cact-decoder-test PRIVATE cact_decoder cact_fixtures Qt6::Test)
    add_test(NAME cact-decoder COMMAND cact-decoder-test)

    add_executable(cact-receive-test tests/receive_test.cpp)
    target_link_libraries(cact-receive-test PRIVATE cact_receive cact_fixtures Qt6::Test)
    add_test(NAME cact-receive COMMAND cact-receive-test)
    add_executable(cact-direct-chat-log-test tests/direct_chat_log_test.cpp)
    target_link_libraries(cact-direct-chat-log-test PRIVATE cact_receive cact_fixtures Qt6::Test)
    add_test(NAME cact-direct-chat-log COMMAND cact-direct-chat-log-test)
    set_tests_properties(cact-decoder cact-receive cact-direct-chat-log PROPERTIES TIMEOUT 25)

    add_executable(cact-chatgpt-translation-test tests/chatgpt_translation_test.cpp)
    target_link_libraries(cact-chatgpt-translation-test PRIVATE cact_overlay_ui Qt6::Sql Qt6::Test)
    add_test(NAME cact-chatgpt-translation COMMAND cact-chatgpt-translation-test)
    set_tests_properties(cact-chatgpt-translation PROPERTIES TIMEOUT 35)

    add_executable(cact-gemini-translation-test tests/gemini_translation_test.cpp)
    target_link_libraries(cact-gemini-translation-test PRIVATE cact_overlay_ui Qt6::Test)
    add_test(NAME cact-gemini-translation COMMAND cact-gemini-translation-test)
    set_tests_properties(cact-gemini-translation PROPERTIES TIMEOUT 30)

    add_executable(cact-local-chat-test tests/local_chat_test.cpp)
    target_link_libraries(cact-local-chat-test PRIVATE cact_overlay_ui Qt6::Test)
    add_test(NAME cact-local-chat COMMAND cact-local-chat-test)
    set_tests_properties(cact-local-chat PROPERTIES TIMEOUT 30)

    if(CACT_BUILD_SCREEN_OCR)
        # Keep synthetic window tools separate from the real capture helper.
        add_executable(cact-region-translation-test tests/region_translation_test.cpp)
        set_target_properties(cact-region-translation-test PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ocr-test")
        target_link_libraries(cact-region-translation-test PRIVATE cact_overlay_ui Qt6::Test)
        foreach(tool IN ITEMS xdotool cact-window-region synthetic-tesseract)
            file(GENERATE OUTPUT "$<TARGET_FILE_DIR:cact-region-translation-test>/${tool}"
                INPUT tests/ocr_fixture.py FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        endforeach()
        add_test(NAME cact-region-translation COMMAND cact-region-translation-test)
        set_tests_properties(cact-region-translation PROPERTIES TIMEOUT 30)
    endif()

    if(NOT WIN32 AND X11_FOUND)
        find_program(CACT_XVFB_RUN xvfb-run)
    endif()
    if(WIN32 OR CACT_XVFB_RUN)
        add_executable(cact-overlay-controls-test tests/overlay_controls_test.cpp)
        target_link_libraries(cact-overlay-controls-test PRIVATE cact_overlay_ui Qt6::Test)
        if(WIN32)
            # Qt's Windows GUI entry point can leave CTest's captured stdout empty.
            add_test(NAME cact-overlay-controls COMMAND cact-overlay-controls-test -platform offscreen
                     -o -,txt -o overlay-controls.txt,txt)
            add_test(NAME cact-windows-transparency
                COMMAND cact-overlay-controls-test -platform windows
                        backgroundOpacity regionBackgroundOpacity desktopComposition sharedColorPicker)
            set_tests_properties(cact-windows-transparency PROPERTIES TIMEOUT 35)
        else()
            add_test(NAME cact-overlay-controls COMMAND "${CACT_XVFB_RUN}" -a -s "-screen 0 1280x900x24"
                $<TARGET_FILE:cact-overlay-controls-test> -platform xcb)
        endif()
        set_tests_properties(cact-overlay-controls PROPERTIES TIMEOUT 35
            ENVIRONMENT "QT_QUICK_BACKEND=software")
        add_test(NAME cact-overlay-opacity-hidpi
            COMMAND cact-overlay-controls-test -platform offscreen backgroundOpacity regionBackgroundOpacity)
        set_tests_properties(cact-overlay-opacity-hidpi PROPERTIES TIMEOUT 35
            ENVIRONMENT "QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=2")
    endif()

    if(TARGET cact-windows-auth-runtime)
        set(auth_python "${cact_windows_dir}/python/python.exe")
        add_test(NAME cact-windows-auth-runtime COMMAND "${auth_python}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/windows_auth_runtime_test.py")
        set_tests_properties(cact-windows-auth-runtime PROPERTIES TIMEOUT 25)
        add_executable(cact-windows-auth-test tests/windows_auth_test.cpp)
        target_link_libraries(cact-windows-auth-test PRIVATE cact_overlay_ui Qt6::Test)
        add_dependencies(cact-windows-auth-test cact-windows-auth-runtime)
        add_dependencies(cact-chatgpt-translation-test cact-windows-auth-runtime)
        add_dependencies(cact-gemini-translation-test cact-windows-auth-runtime)
        add_test(NAME cact-windows-auth COMMAND cact-windows-auth-test -platform offscreen)
        set_tests_properties(cact-windows-auth PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QUICK_BACKEND=software")
    else()
        find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            set(auth_python "${Python3_EXECUTABLE}")
        endif()
    endif()
    if(auth_python)
        add_test(NAME cact-openai-connection COMMAND "${auth_python}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/openai_connection_test.py")
        set_tests_properties(cact-openai-connection PROPERTIES TIMEOUT 25)
    endif()

    if(CACT_BUILD_CHATGPT_PROTOTYPE)
        add_test(NAME cact-chatgpt-startup COMMAND cact-chatgpt-prototype --self-test)
        set_tests_properties(cact-chatgpt-startup PROPERTIES TIMEOUT 25
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
    endif()
endif()

if(BUILD_TESTING AND NOT WIN32)
    add_executable(cact-translation-quality tools/translation_quality.cpp fixtures/translation_quality.qrc)
    target_link_libraries(cact-translation-quality PRIVATE cact_translation)
    add_test(NAME cact-translation-fixtures COMMAND cact-translation-quality)
    add_test(NAME cact-translation-semantics-fixtures COMMAND cact-translation-quality
        --cases "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/translation_semantics.json")
    add_test(NAME cact-translation-holdout-fixtures COMMAND cact-translation-quality
        --cases "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/translation_holdout.json")
    add_test(NAME cact-translation-slang-fixtures COMMAND cact-translation-quality
        --cases "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/translation_slang.json")

    add_executable(cact-dictionary-test tests/term_dictionary_test.cpp)
    target_link_libraries(cact-dictionary-test PRIVATE cact_translation Qt6::Sql Qt6::Test)
    add_test(NAME cact-dictionary COMMAND cact-dictionary-test)
    if(Python3_Interpreter_FOUND)
        target_compile_definitions(cact-dictionary-test PRIVATE
            CACT_TERM_EXPORT_PYTHON="${Python3_EXECUTABLE}"
            CACT_TERM_EXPORT_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/export_dictionary.py")
        add_test(NAME cact-translation-evaluation COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/translation_evaluation_test.py" $<TARGET_FILE:cact-translation-quality>)
        add_test(NAME cact-translation-summary COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/translation_summary_test.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/summarize_translation_quality.py")
        add_test(NAME cact-normal-summary COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/normal_summary_test.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/summarize_normal_frames.py")
        add_test(NAME cact-external-chat-rules COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/chat_rules_test.py" $<TARGET_FILE:cact-overlay>)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            if(CACT_BUILD_SCREEN_OCR)
                add_test(NAME cact-general-screen-ocr COMMAND "${Python3_EXECUTABLE}" -IB
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/general_screen_ocr_test.py")
            endif()
            add_test(NAME cact-ollama-runtime COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/ollama_runtime_test.py")
        endif()
        set_tests_properties(cact-translation-evaluation cact-translation-summary cact-normal-summary
            cact-external-chat-rules PROPERTIES TIMEOUT 25)
        if(CACT_BUILD_PACKET_PROBE)
            add_test(NAME cact-packet-probe COMMAND "${Python3_EXECUTABLE}" -B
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
        cact-dictionary cact-overlay-offscreen cact-ollama-offscreen cact-privacy
        PROPERTIES TIMEOUT 25)
    set_tests_properties(cact-overlay-offscreen cact-ollama-offscreen cact-privacy PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    )
    set_tests_properties(cact-ollama-offscreen PROPERTIES TIMEOUT 60)
endif()
