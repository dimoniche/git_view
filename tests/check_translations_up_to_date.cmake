# Runs lupdate on a copy of the .ts and fails when the sources contain new
# (not yet extracted) strings, so a stale translation file cannot ship.
if(NOT DEFINED LUPDATE OR NOT DEFINED SRC_DIR OR NOT DEFINED TS_FILE)
    message(FATAL_ERROR "LUPDATE, SRC_DIR and TS_FILE must be set")
endif()

get_filename_component(_name "${TS_FILE}" NAME)
set(_copy "${CMAKE_CURRENT_BINARY_DIR}/${_name}")
configure_file("${TS_FILE}" "${_copy}" COPYONLY)

execute_process(
    COMMAND "${LUPDATE}" -no-obsolete "${SRC_DIR}" -ts "${_copy}"
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _output
    RESULT_VARIABLE _rc)

if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "lupdate failed:\n${_output}")
endif()

string(REGEX MATCH "\\(([0-9]+) new" _match "${_output}")
if(NOT _match)
    message(FATAL_ERROR "Could not parse lupdate output:\n${_output}")
endif()
set(_new "${CMAKE_MATCH_1}")
if(NOT _new EQUAL 0)
    message(FATAL_ERROR
        "${TS_FILE} is stale: ${_new} source string(s) are missing. "
        "Run: cmake --build build --target git_view_lupdate")
endif()

message(STATUS "Translation file is up to date")
