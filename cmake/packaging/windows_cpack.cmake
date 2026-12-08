# CPack selects a generator at packaging time. Its NSIS component sections
# extract files before PREINSTALL. A single payload places preflight first.
if(CPACK_GENERATOR MATCHES "^NSIS")
    set(CPACK_MONOLITHIC_INSTALL ON)
elseif(CPACK_GENERATOR STREQUAL "WIX")
    # Windows Installer compares an 8/8/16-bit integer triple. Keep the full
    # source version in a separate MSI property, including local Git suffixes.
    set(CPACK_WIX_PROPERTY_DENBAR_BUILD_VERSION "${CPACK_PACKAGE_VERSION}")
    set(_major "${CPACK_PACKAGE_VERSION_MAJOR}")
    set(_minor "${CPACK_PACKAGE_VERSION_MINOR}")
    set(_patch "${CPACK_PACKAGE_VERSION_PATCH}")
    if(_major GREATER_EQUAL 2000 AND _minor GREATER_EQUAL 101)
        # Sunshine release versions use YYYY.MDD.HHMMSS. Reserve 31 days per
        # month so ordering and one-second resolution survive the conversion.
        math(EXPR _month "${_minor} / 100")
        math(EXPR _day "${_minor} % 100")
        math(EXPR _hours "${_patch} / 10000")
        math(EXPR _minutes "${_patch} / 100 % 100")
        math(EXPR _seconds "${_patch} % 100")
        if(_month GREATER 12 OR _day LESS 1 OR _day GREATER 31 OR _hours GREATER 23
                OR _minutes GREATER 59 OR _seconds GREATER 59)
            message(FATAL_ERROR "Invalid calendar release version: ${CPACK_PACKAGE_VERSION}")
        endif()
        math(EXPR _stamp "(((${_major} - 2000) * 12 + ${_month} - 1) * 31 + ${_day} - 1) * 86400
                         + ${_hours} * 3600 + ${_minutes} * 60 + ${_seconds}")
        math(EXPR _major "${_stamp} >> 24")
        math(EXPR _minor "(${_stamp} >> 16) & 255")
        math(EXPR _patch "${_stamp} & 65535")
    endif()
    if(_major GREATER 255 OR _minor GREATER 255 OR _patch GREATER 65535)
        message(FATAL_ERROR "Release version exceeds MSI ProductVersion limits: ${CPACK_PACKAGE_VERSION}")
    endif()
    set(CPACK_PACKAGE_VERSION "${_major}.${_minor}.${_patch}")
    list(APPEND CPACK_PRE_BUILD_SCRIPTS "${CPACK_DENBAR_MANIFEST_SCRIPT}")
endif()
