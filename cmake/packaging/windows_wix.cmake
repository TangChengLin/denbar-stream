# WIX Packaging
# see options at: https://cmake.org/cmake/help/latest/cpack_gen/wix.html

# find dotnet
find_program(DOTNET_EXECUTABLE dotnet HINTS "C:/Program Files/dotnet")

if(NOT DOTNET_EXECUTABLE)
    message(WARNING "Dotnet executable not found, skipping WiX packaging.")
    return()
endif()

set(CPACK_WIX_VERSION 4)
set(WIX_VERSION 4.0.4)
set(WIX_UI_VERSION 4.0.4)  # extension versioning is independent of the WiX version
set(WIX_BUILD_PARENT_DIRECTORY "${CMAKE_BINARY_DIR}/wix_packaging")
set(WIX_BUILD_DIRECTORY "${CPACK_PACKAGE_DIRECTORY}/_CPack_Packages/win64/WIX")

# Download and install WiX tools locally in the build directory
set(WIX_TOOL_PATH "${CMAKE_BINARY_DIR}/.wix")
file(MAKE_DIRECTORY ${WIX_TOOL_PATH})

# A configured build can be regenerated offline when the pinned tool is present.
set(_wix_exe "${WIX_TOOL_PATH}/wix.exe")
if(EXISTS "${_wix_exe}")
    execute_process(COMMAND "${_wix_exe}" --version
            OUTPUT_VARIABLE _wix_installed_version OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    string(REGEX REPLACE "[+].*$" "" _wix_installed_version "${_wix_installed_version}")
endif()
if(NOT _wix_installed_version STREQUAL WIX_VERSION)
    execute_process(COMMAND "${DOTNET_EXECUTABLE}" tool install --tool-path "${WIX_TOOL_PATH}"
                    wix --version "${WIX_VERSION}" COMMAND_ERROR_IS_FATAL ANY)
endif()

# CPack automatically enables the UI extension. Use its symbolic name here
# too, so WiX loads each extension only once.
set(CPACK_WIX_EXTENSIONS WixToolset.UI.wixext WixToolset.Util.wixext)
foreach(extension IN LISTS CPACK_WIX_EXTENSIONS)
    set(_extension_dll "${WIX_TOOL_PATH}/extensions/${extension}/${WIX_UI_VERSION}/wixext4/${extension}.dll")
    if(NOT EXISTS "${_extension_dll}")
        execute_process(COMMAND "${_wix_exe}" extension add "${extension}/${WIX_UI_VERSION}"
                WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()

# Set WiX-specific variables
set(CPACK_WIX_ROOT "${WIX_TOOL_PATH}")
set(CPACK_DENBAR_MANIFEST_SCRIPT "${CMAKE_BINARY_DIR}/denbar_package_manifest.cmake")
# Keep the Denbar installer in its own MSI upgrade family.
set(CPACK_WIX_UPGRADE_GUID "71DBC37C-6A4E-42A2-A69E-C595EC55CE3D")

# Installer metadata
set(CPACK_WIX_HELP_LINK "https://docs.lizardbyte.dev/projects/sunshine/latest/md_docs_2getting__started.html")
set(CPACK_WIX_PRODUCT_ICON "${SUNSHINE_ICON_PATH}")
set(CPACK_WIX_PRODUCT_URL "${CMAKE_PROJECT_HOMEPAGE_URL}")
set(CPACK_WIX_PROGRAM_MENU_FOLDER "Denbar")
# Force package files to replace existing files when switching between release
# and PR builds, regardless of their embedded file versions.
# https://learn.microsoft.com/en-us/windows/win32/msi/reinstallmode
set(CPACK_WIX_PROPERTY_REINSTALLMODE "amus")

message(STATUS "cpack package directory: ${CPACK_PACKAGE_DIRECTORY}")

# copy custom wxs files to the build directory
file(COPY "${CMAKE_CURRENT_LIST_DIR}/wix_resources/"
        DESTINATION "${WIX_BUILD_PARENT_DIRECTORY}/")

set(_wix_resources "${CMAKE_CURRENT_LIST_DIR}/wix_resources")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_wix_resources}/embed-preflight.ps1" "${_wix_resources}/install-preflight.js.in"
        "${PROJECT_SOURCE_DIR}/src_assets/windows/misc/service/install-preflight.ps1"
        "${PROJECT_SOURCE_DIR}/tools/denbar/service-core.ps1" "${PROJECT_SOURCE_DIR}/tools/denbar/service-runtime.ps1")
execute_process(COMMAND "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe"
        -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "${_wix_resources}/embed-preflight.ps1"
        -SourceRoot "${PROJECT_SOURCE_DIR}" -Output "${WIX_BUILD_PARENT_DIRECTORY}/install-preflight.js"
        COMMAND_ERROR_IS_FATAL ANY)

set(CPACK_WIX_EXTRA_SOURCES
        "${WIX_BUILD_PARENT_DIRECTORY}/sunshine-installer.wxs"
)
set(CPACK_WIX_PATCH_FILE
        "${WIX_BUILD_PARENT_DIRECTORY}/patch.xml"
)
# CPack's default WiX template blocks downgrades. Sunshine users commonly switch
# between release and PR builds, so allow any build to replace the installed one.
# https://docs.firegiant.com/wix/schema/wxs/majorupgrade/#allowdowngrades
set(CPACK_WIX_TEMPLATE
        "${WIX_BUILD_PARENT_DIRECTORY}/wix.template.in"
)

# Copy root LICENSE and rename to have .txt extension
file(COPY "${CMAKE_SOURCE_DIR}/LICENSE"
        DESTINATION "${CMAKE_BINARY_DIR}")
file(RENAME "${CMAKE_BINARY_DIR}/LICENSE" "${CMAKE_BINARY_DIR}/LICENSE.txt")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_BINARY_DIR}/LICENSE.txt")  # cpack will covert this to an RTF if it is txt

# https://cmake.org/cmake/help/latest/cpack_gen/wix.html#variable:CPACK_WIX_ARCHITECTURE
if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64")
    set(CPACK_WIX_ARCHITECTURE "arm64")
else()
    set(CPACK_WIX_ARCHITECTURE "x64")
endif()
