# NSIS Packaging
# see options at: https://cmake.org/cmake/help/latest/cpack_gen/nsis.html

# Use native PowerShell so Program Files and the service registry refer to the
# same Windows architecture as the installed wrapper. Read the plugin exit
# status before CPack reports success or starts removing package files.
set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
set(_denbar_ps "WindowsPowerShell\\\\v1.0\\\\powershell.exe")
set(_denbar_ps_args "-NoProfile -ExecutionPolicy Bypass")
set(_denbar_nsis_shell "
        StrCpy $R8 '$SYSDIR\\\\${_denbar_ps}'
        IfFileExists '$WINDIR\\\\Sysnative\\\\${_denbar_ps}' 0 +2
        StrCpy $R8 '$WINDIR\\\\Sysnative\\\\${_denbar_ps}'
        StrCpy $R9 ''
        IfSilent 0 +2
        StrCpy $R9 '-Silent'")

# Escape the CPack configuration-file pass to keep NSIS's staging macro.
set(_denbar_stage "\\\${INST_DIR}")
set(_denbar_preflight "\\\"$PLUGINSDIR\\\\install-preflight.ps1\\\"")
set(_denbar_root "\\\"$INSTDIR\\\"")
set(_denbar_setup "\\\"$INSTDIR\\\\scripts\\\\sunshine-setup.ps1\\\"")
set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_CURRENT_LIST_DIR}/windows_cpack.cmake")
string(APPEND CPACK_NSIS_EXTRA_PREINSTALL_COMMANDS "
        ${_denbar_nsis_shell}
        InitPluginsDir
        SetOutPath '$PLUGINSDIR'
        File '${_denbar_stage}\\\\scripts\\\\install-preflight.ps1'
        File '${_denbar_stage}\\\\tools\\\\denbar\\\\service-core.ps1'
        File '${_denbar_stage}\\\\tools\\\\denbar\\\\service-image.ps1'
        File '${_denbar_stage}\\\\tools\\\\denbar\\\\service-credentials.ps1'
        File '${_denbar_stage}\\\\tools\\\\denbar\\\\service-runtime.ps1'
        nsExec::ExecToLog '\\\"$R8\\\" ${_denbar_ps_args} \
            -File ${_denbar_preflight} -InstallRoot ${_denbar_root}'
        Pop $0
        StrCmp $0 0 denbar_preflight_done
        SetErrorLevel 1
        Abort 'Streaming installation preflight failed.'
        denbar_preflight_done:
        SetOutPath '$INSTDIR'")
foreach(action install uninstall)
    string(TOUPPER "${action}" _upper)
    string(APPEND CPACK_NSIS_EXTRA_${_upper}_COMMANDS "
        ${_denbar_nsis_shell}
        nsExec::ExecToLog '\\\"$R8\\\" ${_denbar_ps_args} \
            -File ${_denbar_setup} -Action ${action} $R9'
        Pop $0
        StrCmp $0 0 denbar_${action}_done
        DetailPrint 'denbar-stream ${action} failed (exit $0).'
        SetErrorLevel 1
        Abort
        denbar_${action}_done:
        ")
endforeach()

# Adding an option for the start menu
set(CPACK_NSIS_MODIFY_PATH OFF)
set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
# This will be shown on the installed apps Windows settings
set(CPACK_NSIS_INSTALLED_ICON_NAME "denbar-stream.exe")
set(CPACK_NSIS_CREATE_ICONS_EXTRA
        "${CPACK_NSIS_CREATE_ICONS_EXTRA}
        SetOutPath '\$INSTDIR'
        CreateShortCut '\$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\denbar-stream.lnk' \
            '\$INSTDIR\\\\denbar-stream.exe' '--shortcut'
        ")
set(CPACK_NSIS_DELETE_ICONS_EXTRA
        "${CPACK_NSIS_DELETE_ICONS_EXTRA}
        Delete '\$SMPROGRAMS\\\\$MUI_TEMP\\\\denbar-stream.lnk'
        ")

# Checking for previous installed versions
# Keep existing registration and config in place while checking the upgrade.
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL "OFF")

set(CPACK_NSIS_HELP_LINK "https://docs.lizardbyte.dev/projects/sunshine/latest/md_docs_2getting__started.html")
set(CPACK_NSIS_URL_INFO_ABOUT "${CMAKE_PROJECT_HOMEPAGE_URL}")
set(CPACK_NSIS_CONTACT "${CMAKE_PROJECT_HOMEPAGE_URL}/support")

set(CPACK_NSIS_MENU_LINKS
        "https://docs.lizardbyte.dev/projects/sunshine" "Sunshine documentation"
        "https://app.lizardbyte.dev" "LizardByte Web Site"
        "https://app.lizardbyte.dev/support" "LizardByte Support")
set(CPACK_NSIS_MANIFEST_DPI_AWARE true)
