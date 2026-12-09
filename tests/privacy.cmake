string(RANDOM LENGTH 12 run_id)
set(profile "${CMAKE_CURRENT_BINARY_DIR}/privacy-${run_id}")
file(MAKE_DIRECTORY "${profile}/config" "${profile}/data" "${profile}/cache"
    "${profile}/state" "${profile}/tmp")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
        "XDG_CONFIG_HOME=${profile}/config"
        "XDG_DATA_HOME=${profile}/data"
        "XDG_CACHE_HOME=${profile}/cache"
        "XDG_STATE_HOME=${profile}/state"
        "TMPDIR=${profile}/tmp"
        "CACT_TEST_CONFIG_HOME=${profile}/config"
        "${OVERLAY_TEST}" keepsPrivateContentInMemory displaysPipeChatInSharedHistory translatesOnlyPublicScreenChat
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE diagnostics
    TIMEOUT 15
)

file(GLOB_RECURSE stored LIST_DIRECTORIES false
    "${profile}/config/*" "${profile}/data/*" "${profile}/state/*" "${profile}/tmp/*")
set(settings_file "${profile}/config/CACT/overlays.json")
list(REMOVE_ITEM stored "${settings_file}")
file(GLOB_RECURSE cache_files LIST_DIRECTORIES false "${profile}/cache/*")
if(EXISTS "${settings_file}")
    list(APPEND cache_files "${settings_file}")
endif()
string(HEX "CACT_SYNTHETIC_PRIVATE_" marker_utf8)
string(REGEX REPLACE "(..)" "\\100" marker_utf16le "${marker_utf8}")
string(REGEX REPLACE "(..)" "00\\1" marker_utf16be "${marker_utf8}")
set(private_marker_in_file false)
foreach(candidate IN LISTS cache_files)
    file(READ "${candidate}" payload HEX)
    # Match the synthetic marker in UTF-8, UTF-16 LE, or UTF-16 BE.
    if(payload MATCHES "${marker_utf8}|${marker_utf16le}|${marker_utf16be}")
        set(private_marker_in_file true)
        break()
    endif()
endforeach()
file(REMOVE_RECURSE "${profile}")

# Report only fixed diagnostics, even if the application logged a marker.
if("${output}${diagnostics}" MATCHES "CACT_SYNTHETIC_PRIVATE_")
    message(FATAL_ERROR "Synthetic private content reached a process log")
endif()
if(stored)
    message(FATAL_ERROR "The overlay wrote an unexpected profile file")
endif()
if(private_marker_in_file)
    message(FATAL_ERROR "Synthetic private content reached settings or a cache file")
endif()
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "The synthetic private-content display exercise failed")
endif()
