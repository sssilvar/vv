; vv-portable.nsi — wrap the staged Windows bundle into one portable .exe.
;
; Not an installer: no admin, no Start-menu/registry entries, no uninstaller.
; Running the .exe extracts the bundle once to a per-build folder under
; %LOCALAPPDATA%\vv\ and launches vv.exe from there; later runs detect the
; existing extraction and just relaunch, so startup is instant instead of
; re-unzipping every time. Delete that folder to reclaim the space.
;
; Driven entirely from the command line by scripts/package-windows.sh:
;   makensis -DVERSION=.. -DCACHEKEY=.. -DSTAGE_DIR=<win> -DOUTFILE=<win> vv-portable.nsi

!include "FileFunc.nsh"

Unicode true
ManifestDPIAware true
RequestExecutionLevel user      ; per-user, never prompts for elevation
SilentInstall silent            ; no wizard UI — extract + launch, then exit
SetCompressor /SOLID lzma       ; smallest single-file output

Name "vv"
Icon "${ICON}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\vv\${CACHEKEY}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "vv"
VIAddVersionKey "FileDescription" "vv — Mesh Viewer (portable)"
VIAddVersionKey "FileVersion" "${VERSION}.0"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "vv"

Section
  System::Call 'kernel32::GetCurrentDirectoryW(i ${NSIS_MAX_STRLEN}, w .r1)'
  ; Fast path: this build is already unpacked — skip extraction, just relaunch.
  IfFileExists "$INSTDIR\ok.marker" launch

  RMDir /r "$INSTDIR"
  SetOutPath "$INSTDIR"
  File /r "${STAGE_DIR}\*.*"
  FileOpen $0 "$INSTDIR\ok.marker" w
  FileWrite $0 "${VERSION}"
  FileClose $0

launch:
  ; Keep relative mesh paths relative to the caller and update the portable
  ; launcher on restart, leaving the running build in its own cache.
  SetOutPath "$1"
  System::Call 'kernel32::SetEnvironmentVariableW(w "VV_PORTABLE", w "$EXEPATH")'
  System::Call 'kernel32::SetEnvironmentVariableW(w "VV_PORTABLE_BINARY", w "$INSTDIR\vv.exe")'
  ${GetParameters} $0
  ; A script can run an extension immediately after installing it. Only wait
  ; for these commands so the launcher stays replaceable during updates.
  StrCpy $2 $0 10
  StrCmp $2 "extension " 0 startViewer
  ExecWait '"$INSTDIR\vv.exe" $0' $2
  SetErrorLevel $2
  Goto done
startViewer:
  Exec '"$INSTDIR\vv.exe" $0'
done:
SectionEnd
