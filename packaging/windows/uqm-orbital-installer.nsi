; Self-contained Windows NSIS installer for The Ur-Quan Masters MegaMod (Orbital)
Unicode True
!include "MUI2.nsh"

!define PRODUCT_NAME "The Ur-Quan Masters MegaMod (Orbital)"
!ifndef PRODUCT_VERSION
  !define PRODUCT_VERSION "0.8.6"
!endif
!define PRODUCT_PUBLISHER "TikayDaes / UQM-MegaMod"
!define PRODUCT_WEB_SITE "https://github.com/tikaydaes/UQM-MegaMod"
!define PRODUCT_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\UQM-MegaMod-Orbital"

Name "${PRODUCT_NAME} v${PRODUCT_VERSION}"
OutFile "uqm-megamod-orbital-${PRODUCT_VERSION}-windows-x86_64-setup.exe"
InstallDir "$PROGRAMFILES64\The Ur-Quan Masters MegaMod"
InstallDirRegKey HKLM "${PRODUCT_UNINST_KEY}" "InstallLocation"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!define MUI_ABORTWARNING
!define MUI_ICON "MegaModWin32.ico"
!define MUI_UNICON "MegaModWin32.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "orzshofixti.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "ultron.bmp"
!define MUI_HEADERIMAGE_RIGHT

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "COPYING.txt"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\UrQuanMasters.exe"
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Section "UQM MegaMod (Orbital)" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"
  File /r "stage\*.*"

  CreateDirectory "$SMPROGRAMS\The Ur-Quan Masters MegaMod"
  CreateShortcut "$SMPROGRAMS\The Ur-Quan Masters MegaMod\The Ur-Quan Masters MegaMod.lnk" "$INSTDIR\UrQuanMasters.exe" "" "$INSTDIR\MegaModWin32.ico"
  CreateShortcut "$SMPROGRAMS\The Ur-Quan Masters MegaMod\The Ur-Quan Masters MegaMod (Debug).lnk" "$INSTDIR\UrQuanMastersDebug.exe" "" "$INSTDIR\MegaModWin32.ico"
  CreateShortcut "$SMPROGRAMS\The Ur-Quan Masters MegaMod\Uninstall.lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\The Ur-Quan Masters MegaMod.lnk" "$INSTDIR\UrQuanMasters.exe" "" "$INSTDIR\MegaModWin32.ico"

  WriteUninstaller "$INSTDIR\Uninstall.exe"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayName" "${PRODUCT_NAME} v${PRODUCT_VERSION}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "${PRODUCT_UNINST_KEY}" "DisplayIcon" "$INSTDIR\MegaModWin32.ico"
SectionEnd

Section "Uninstall"
  Delete "$DESKTOP\The Ur-Quan Masters MegaMod.lnk"
  RMDir /r "$SMPROGRAMS\The Ur-Quan Masters MegaMod"
  RMDir /r "$INSTDIR"
  DeleteRegKey HKLM "${PRODUCT_UNINST_KEY}"
SectionEnd
