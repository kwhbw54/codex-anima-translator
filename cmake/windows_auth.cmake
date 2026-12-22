cmake_minimum_required(VERSION 3.21)

# The embedded interpreter loads only python314.zip and its own directory.
# These win_amd64 wheels have no .data relocations or install scripts.
function(stage_archive url digest)
    get_filename_component(name "${url}" NAME)
    set(archive "${CMAKE_CURRENT_BINARY_DIR}/auth-downloads/${name}")
    file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON TIMEOUT 120)
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${staging}")
endfunction()

if(NOT IS_ABSOLUTE "${DESTINATION}" OR NOT DESTINATION MATCHES "/python$")
    message(FATAL_ERROR "Expected the absolute path to the Windows build's python directory")
endif()
file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" manifest)
if(EXISTS "${DESTINATION}")
    if(NOT EXISTS "${DESTINATION}/.cact-runtime" OR IS_SYMLINK "${DESTINATION}")
        message(FATAL_ERROR "An external Python runtime is already present. Use a fresh build or disable CACT_BUNDLE_WINDOWS_AUTH.")
    endif()
    file(READ "${DESTINATION}/.cact-runtime" installed)
    if(installed STREQUAL manifest AND EXISTS "${DESTINATION}/python.exe")
        return()
    endif()
endif()

string(RANDOM LENGTH 12 run_id)
set(staging "${DESTINATION}.cact-${run_id}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/auth-downloads")
stage_archive("https://www.python.org/ftp/python/3.14.4/python-3.14.4-embed-amd64.zip"
    cda80a9b1e75c0f1b4f9872ca1b417f0d19bce32facc811aea9180e70fad5fb9)
set(pypi "https://files.pythonhosted.org/packages")
stage_archive("${pypi}/61/ad/689f02752eeec26aed679477e80e632ef1b682313be70793d798c1d5fc8f/PyJWT-2.10.1-py3-none-any.whl"
    dcdd193e30abefd5debf142f9adfcdd2b58004e644f25406ffaebd50bd98dacb)
stage_archive("${pypi}/18/83/bf4889a36372945397435ab22b9129de03c8c3c6ae5f511fdb160e97797f/cryptography-51.0.1-cp311-abi3-win_amd64.whl"
    4cff43c6fde29acf0466adca952a9be5832e08fc4486d2e2bc500578b15c4854)
stage_archive("${pypi}/a7/06/1c3e01e3ba14c39f6d10bfbac52753b7e22259e38088e5cfe1d704918690/cffi-2.1.1-cp314-cp314-win_amd64.whl"
    3222ba5d678f80a030e6afbcc33dc1ae5cb45facabb61cee2c7016b8432fde48)
stage_archive("${pypi}/b6/ae/315bbeee126a769cbde43cf4908acb4b40408d8bf8bbf334dd7368d8dadf/pycparser-3.12-py3-none-any.whl"
    a076f3f489b39b43ed13563a1dafe42447445bec2e294154ec5c57fcdda4c85e)

file(WRITE "${staging}/.cact-runtime" "${manifest}")
if(EXISTS "${DESTINATION}")
    file(REMOVE_RECURSE "${DESTINATION}")
endif()
file(RENAME "${staging}" "${DESTINATION}")
