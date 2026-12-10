Unicode true
Name "denbar-stream"
OutFile "${OUTPUT_EXE}"
RequestExecutionLevel admin
ManifestDPIAware true
CRCCheck force
SetDateSave off
; The package is already a ZIP. Keep its exact bytes and avoid recompressing it.
SetCompress off
VIProductVersion "1.0.0.0"
VIAddVersionKey "ProductName" "denbar-stream"
VIAddVersionKey "FileDescription" "Denbar managed streaming service installer"
VIAddVersionKey "InternalName" "DenbarManagedInstaller"
VIAddVersionKey "FileVersion" "1.0.0.0"
VIAddVersionKey "ProductVersion" "${SOURCE_REVISION}"
VIAddVersionKey "LegalCopyright" "Denbar"
ShowInstDetails show
Page instfiles
!include LogicLib.nsh

Section
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    ClearErrors
    File /oname=payload.zip "${PACKAGE_ZIP}"
    File /oname=install-payload.ps1 "install-payload.ps1"
    IfErrors install_failed
    ; Parse complete Windows argv tokens. An option-looking substring inside
    ; a quoted migration path must never grant permission to stop a service.
    StrCpy $1 'Install'
    StrCpy $2 ''
    StrCpy $4 ''
    System::Call 'kernel32::GetCommandLineW()p.r0'
    System::Call 'shell32::CommandLineToArgvW(p r0, *i .R0)p.R1'
    StrCmp $R1 0 install_failed
    StrCpy $R2 $R1
    IntOp $R0 $R0 - 1
    ${DoWhile} $R0 > 0
        IntPtrOp $R2 $R2 + ${NSIS_PTR_SIZE}
        System::Call '*$R2(p.R3)'
        System::Call 'kernel32::lstrlenW(p R3)i.r3'
        IntCmp $3 ${NSIS_MAX_STRLEN} bad_arguments 0 bad_arguments
        System::Call '*$R3(&w${NSIS_MAX_STRLEN}.r3)'
        ${If} $3 == '/AllowStop'
            StrCpy $2 '-AllowStop'
        ${ElseIf} $3 == '/Rollback'
            StrCmp $1 'Install' 0 bad_arguments
            StrCpy $1 'Rollback'
        ${ElseIf} $3 == '/Recover'
            StrCmp $1 'Install' 0 bad_arguments
            StrCpy $1 'Recover'
        ${ElseIf} $3 != '/S'
            StrCpy $5 $3 14
            StrCmp $5 '/ConfigSource=' 0 bad_arguments
            StrCpy $4 $3 '' 14
            StrCmp $4 '' bad_arguments
        ${EndIf}
        IntOp $R0 $R0 - 1
    ${Loop}
    System::Call 'kernel32::LocalFree(p R1)p'
    System::Call 'kernel32::SetEnvironmentVariableW(w "DENBAR_INSTALLER_CONFIG_SOURCE", w r4)i.r5'
    StrCmp $5 '0' install_failed
    StrCpy $6 '$SYSDIR\WindowsPowerShell\v1.0\powershell.exe'
    IfFileExists '$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe' 0 +2
    StrCpy $6 '$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe'
    ; ExecWait uses OUTDIR as the child's working directory. Keep the native
    ; NSIS System.dll in PLUGINSDIR, away from the .NET compiler's search path.
    ClearErrors
    SetOutPath "$WINDIR"
    IfErrors install_failed
    DetailPrint "denbar-stream: $1"
    ExecWait '"$6" -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File "$PLUGINSDIR\install-payload.ps1" -WorkingDirectory "$PLUGINSDIR" -ExpectedSha256 ${ZIP_SHA256} -Action $1 $2' $7
    IfErrors install_failed
    ClearErrors
    FileOpen $8 '$PLUGINSDIR\result.txt' r
    IfErrors install_failed
    FileReadUTF16LE $8 $9
    FileClose $8
    DetailPrint "$9"
    StrCmp $7 0 done
    MessageBox MB_ICONSTOP|MB_OK "$9" /SD IDOK
    Goto abort_install
    bad_arguments:
        System::Call 'kernel32::LocalFree(p R1)p'
        MessageBox MB_ICONSTOP|MB_OK 'Use /S, /AllowStop, /Rollback, /Recover or /ConfigSource=<directory>.' /SD IDOK
        Goto abort_install
    install_failed:
        MessageBox MB_ICONSTOP|MB_OK "The managed installer could not complete. Check the installation details." /SD IDOK
    abort_install:
        SetErrorLevel 1
        Abort
    done:
        SetErrorLevel 0
SectionEnd
