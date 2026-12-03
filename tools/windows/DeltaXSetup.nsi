!include "MUI2.nsh"
!include "x64.nsh"

!define PRODUCT "Delta X Software"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeltaXSoftware"
!define SHORTCUT "${PRODUCT}.lnk"
!define UNINSTALL_EXE "UninstallDeltaX.exe"

Name "${PRODUCT} ${APP_VERSION}"
OutFile "${SETUP_EXE}"
InstallDir "$LOCALAPPDATA\Programs\Delta X Software"
RequestExecutionLevel user
Unicode true
SetCompressor /SOLID zlib
CRCCheck force
AllowSkipFiles off

VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "FileDescription" "${PRODUCT} Windows Setup"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "CompanyName" "Delta X Robot"
VIAddVersionKey "LegalCopyright" "Copyright Delta X Software contributors"

!define MUI_ICON "..\..\delta_x_logo_96x96.ico"
!define MUI_WELCOMEPAGE_TEXT "Install Delta X Software for your Windows account. Administrator access is not required."
!define MUI_FINISHPAGE_TEXT "Open Delta X Software from the Start menu.$\r$\n$\r$\nFor future releases, select Help > Check for Updates in the application."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP "Delta X Software requires 64-bit Windows." /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
    SetRegView 64
    SetShellVarContext current
    StrCpy $INSTDIR "$LOCALAPPDATA\Programs\Delta X Software"
    ReadRegStr $0 HKCU "${UNINSTALL_KEY}" "InstallLocation"
    ${If} $0 != ""
    ${OrIf} ${FileExists} "$INSTDIR\DeltaRobotSoftware.exe"
        MessageBox MB_ICONINFORMATION "Delta X Software is already installed. Open it and select Help > Check for Updates." /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
FunctionEnd

Section "Delta X Software"
    SetOutPath "$INSTDIR"
    ClearErrors
    File /r /x docs /x gcode /x models /x script-example "${PAYLOAD}\*"
    SetOverwrite off
    File /r "${PAYLOAD}\docs" "${PAYLOAD}\gcode" "${PAYLOAD}\models" "${PAYLOAD}\script-example"
    IfErrors failed
    WriteUninstaller "$INSTDIR\${UNINSTALL_EXE}"
    IfErrors failed
    SetOutPath "$INSTDIR"
    CreateShortcut "$SMPROGRAMS\${SHORTCUT}" "$INSTDIR\DeltaRobotSoftware.exe"
    IfErrors failed
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${APP_VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "Delta X Robot"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\DeltaRobotSoftware.exe"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '$\"$INSTDIR\${UNINSTALL_EXE}$\"'
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
    IfErrors failed
    Goto done
failed:
    MessageBox MB_ICONSTOP "Setup could not complete. Check disk space and permissions." /SD IDOK
    SetErrorLevel 1
    Abort
done:
SectionEnd

Function un.onInit
    SetRegView 64
    SetShellVarContext current
    ReadRegStr $0 HKCU "${UNINSTALL_KEY}" "InstallLocation"
    ${If} $INSTDIR != "$LOCALAPPDATA\Programs\Delta X Software"
    ${OrIf} $0 != $INSTDIR
        MessageBox MB_ICONSTOP "The installation for this Windows account could not be found." /SD IDOK
        SetErrorLevel 2
        Abort
    ${EndIf}
FunctionEnd

Section "Uninstall"
    InitPluginsDir
    SetOutPath "$PLUGINSDIR"
    File /oname=uninstall.ps1 "${UNINSTALL_SCRIPT}"
    System::Call 'kernel32::SetEnvironmentVariableW(w "DELTAX_UNINSTALL_ROOT", w "$INSTDIR") i .r2'
    System::Call 'kernel32::SetEnvironmentVariableW(w "DELTAX_UNINSTALL_SCRIPT", w "$PLUGINSDIR\uninstall.ps1") i .r2'
    nsExec::ExecToStack '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -EncodedCommand ${UNINSTALL_COMMAND}'
    Pop $0
    Pop $1
    ${If} $0 != 0
        DetailPrint "$1"
        FileOpen $2 "$INSTDIR\UninstallDeltaX.log" w
        FileWrite $2 "$0: $1"
        FileClose $2
        MessageBox MB_ICONSTOP "Could not remove Delta X Software. Close Delta X and wait for any update to finish, then retry." /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
    Delete "$INSTDIR\UninstallDeltaX.log"
    Delete "$SMPROGRAMS\${SHORTCUT}"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    Delete "$INSTDIR\${UNINSTALL_EXE}"
    SetOutPath "$TEMP"
    RMDir "$INSTDIR"
SectionEnd
