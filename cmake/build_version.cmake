# Refresh on every build, including incremental builds after a checkout or tag.
# Only emit validated version numbers and commit IDs, never branch names or paths.
set(version "v${VERSION}-dev")
set(revision "unknown")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
    execute_process(COMMAND git describe --tags --match "v[0-9]*" --always --dirty --abbrev=12
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.." OUTPUT_VARIABLE description
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND git rev-parse --short=12 HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.." OUTPUT_VARIABLE head
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(head MATCHES "^[0-9a-f]+$")
        set(revision "${head}")
        set(version "v${VERSION}-dev-${head}")
    endif()
    if(description STREQUAL "v${VERSION}")
        set(version "${description}")
    elseif(description MATCHES "-dirty$")
        string(APPEND version "-dirty")
    endif()
endif()
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT
"#pragma once
#define CACT_VERSION \"@version@\"
#define CACT_REVISION \"@revision@\"
" @ONLY)
