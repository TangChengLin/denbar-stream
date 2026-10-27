# Build-time source evidence; unavailable metadata must stay null.
set(DENBAR_SOURCE_JSON "null")
set(DENBAR_DIRTY_JSON "null")
if(GIT_EXECUTABLE)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${DENBAR_SOURCE_DIR}" rev-parse HEAD
            OUTPUT_VARIABLE DENBAR_SOURCE_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE DENBAR_GIT_RESULT ERROR_QUIET)
    string(LENGTH "${DENBAR_SOURCE_COMMIT}" DENBAR_SOURCE_LENGTH)
    if(DENBAR_GIT_RESULT EQUAL 0 AND DENBAR_SOURCE_LENGTH EQUAL 40 AND DENBAR_SOURCE_COMMIT MATCHES "^[0-9a-f]+$")
        set(DENBAR_SOURCE_JSON "\"${DENBAR_SOURCE_COMMIT}\"")
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${DENBAR_SOURCE_DIR}" status --porcelain --untracked-files=normal --ignore-submodules=untracked
                OUTPUT_VARIABLE DENBAR_SOURCE_CHANGES RESULT_VARIABLE DENBAR_STATUS_RESULT ERROR_QUIET)
        if(DENBAR_STATUS_RESULT EQUAL 0)
            if(DENBAR_SOURCE_CHANGES STREQUAL "")
                set(DENBAR_DIRTY_JSON "false")
            else()
                set(DENBAR_DIRTY_JSON "true")
            endif()
        endif()
    endif()
endif()
file(SHA256 "${DENBAR_SOURCE_DIR}/docs/denbar/dependencies.lock.json" DENBAR_LOCK_HASH)
configure_file("${DENBAR_SOURCE_DIR}/cmake/denbar-build-info.cpp.in" "${DENBAR_BINARY_DIR}/denbar-build-info.cpp" @ONLY)
