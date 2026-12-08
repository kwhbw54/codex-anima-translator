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
        "${OVERLAY_TEST}" keepsPrivateContentInMemory
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE diagnostics
    TIMEOUT 15
)

file(GLOB_RECURSE stored LIST_DIRECTORIES false
    "${profile}/config/*" "${profile}/data/*" "${profile}/state/*" "${profile}/tmp/*")
file(REMOVE_RECURSE "${profile}")

# Report only fixed diagnostics, even if the application logged a marker.
if("${output}${diagnostics}" MATCHES "CACT_SYNTHETIC_PRIVATE_")
    message(FATAL_ERROR "Synthetic private content reached a process log")
endif()
if(stored)
    message(FATAL_ERROR "The overlay wrote to the isolated settings, data, or temporary directories")
endif()
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "The synthetic private-content display exercise failed")
endif()
