# Fails when a .ts file contains untranslated or missing entries, so an
# incomplete translation cannot silently ship.
if(NOT DEFINED TS_FILE OR NOT EXISTS "${TS_FILE}")
    message(FATAL_ERROR "TS_FILE is not set or does not exist: ${TS_FILE}")
endif()

file(READ "${TS_FILE}" _ts_content)

string(FIND "${_ts_content}" "type=\"unfinished\"" _unfinished_pos)
if(NOT _unfinished_pos EQUAL -1)
    string(FIND "${_ts_content}" "<message>" _first_message)
    message(FATAL_ERROR
        "${TS_FILE} contains untranslated messages (type=\"unfinished\").")
endif()

string(FIND "${_ts_content}" "type=\"obsolete\"" _obsolete_pos)
if(NOT _obsolete_pos EQUAL -1)
    message(FATAL_ERROR "${TS_FILE} contains obsolete messages; run lupdate.")
endif()

string(REGEX MATCHALL "<translation" _translations "${_ts_content}")
list(LENGTH _translations _count)
if(_count EQUAL 0)
    message(FATAL_ERROR "${TS_FILE} has no translations.")
endif()
message(STATUS "${TS_FILE}: ${_count} translated messages")
