Unicode True
!include "MUI2.nsh"

!ifndef VERSION
  !define VERSION "1.7.0"
!endif

Name "Desk Pane ${VERSION}"
OutFile "..\dist\Desk-Pane-Setup-${VERSION}.exe"
InstallDir "$LOCALAPPDATA\Programs\DeskPane"
InstallDirRegKey HKCU "Software\DeskPane" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma

!define MUI_ICON "..\assets\desk-pane.ico"
!define MUI_UNICON "..\assets\desk-pane.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\DeskPane.exe"
!define MUI_FINISHPAGE_RUN_TEXT "立即启动 Desk Pane"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"

Section "Main (Required)" SecMain
  SectionIn RO
  SetOutPath "$INSTDIR"

  nsExec::ExecToLog 'taskkill /IM DeskPane.exe /F'
  Sleep 500

  Delete "$DESKTOP\桌幕 DeskPane.lnk"
  Delete "$DESKTOP\Desk Pane.lnk"
  RMDir /r "$SMPROGRAMS\DeskPane"
  Delete "$INSTDIR\deskpane.ico"

  File "..\build\DeskPane.exe"
  File "..\build\WebView2Loader.dll"
  File "..\assets\welcome.html"
  File "..\assets\desk-pane.ico"

  WriteRegStr HKCU "Software\DeskPane" "InstallDir" "$INSTDIR"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "DisplayName" "Desk Pane"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "Publisher" "Desk Pane"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "DisplayIcon" "$INSTDIR\desk-pane.ico"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane" "NoRepair" 1

  CreateDirectory "$SMPROGRAMS\Desk Pane"
  CreateShortcut "$SMPROGRAMS\Desk Pane\Desk Pane.lnk" "$INSTDIR\DeskPane.exe" "" "$INSTDIR\desk-pane.ico" 0
  CreateShortcut "$SMPROGRAMS\Desk Pane\卸载 Desk Pane.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\desk-pane.ico" 0
  CreateShortcut "$DESKTOP\Desk Pane.lnk" "$INSTDIR\DeskPane.exe" "" "$INSTDIR\desk-pane.ico" 0

  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Section "Uninstall"
  nsExec::ExecToLog 'taskkill /IM DeskPane.exe /F'
  Sleep 300
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "DeskPane"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPane"
  DeleteRegKey HKCU "Software\DeskPane"

  Delete "$DESKTOP\Desk Pane.lnk"
  Delete "$DESKTOP\桌幕 DeskPane.lnk"
  RMDir /r "$SMPROGRAMS\Desk Pane"
  RMDir /r "$SMPROGRAMS\DeskPane"

  Delete "$INSTDIR\DeskPane.exe"
  Delete "$INSTDIR\WebView2Loader.dll"
  Delete "$INSTDIR\welcome.html"
  Delete "$INSTDIR\desk-pane.ico"
  Delete "$INSTDIR\deskpane.ico"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"

  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd
