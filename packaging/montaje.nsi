Unicode true
!include "MUI2.nsh"
!define APP "Montaje"
!define VER "2.0.0"
Name "${APP} ${VER}"
OutFile "Montaje-${VER}-instalador.exe"
InstallDir "$LOCALAPPDATA\Programs\Montaje 2"
InstallDirRegKey HKCU "Software\Montaje2" "Dir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
!define MUI_ICON "Montaje\Montaje.ico"
!define MUI_UNICON "Montaje\Montaje.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\Montaje.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Abrir Montaje"
!define MUI_WELCOMEPAGE_TEXT "Montaje 2.0 es la nueva versión en C++: editor de vídeo no lineal con línea de tiempo profesional, efectos, mezclador y estudio de IA local.$\r$\n$\r$\nSe instala aparte de Montaje 1.x, que puedes seguir usando. Si ya tienes la IA de Montaje 1.x, esta versión la usa sin volver a descargarla."
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Spanish"

Section "Montaje"
  SetOutPath "$INSTDIR"
  File /r "Montaje\*.*"
  WriteUninstaller "$INSTDIR\Desinstalar.exe"
  CreateDirectory "$SMPROGRAMS\Montaje 2"
  CreateShortcut "$SMPROGRAMS\Montaje 2\Montaje 2.lnk" "$INSTDIR\Montaje.exe" "" "$INSTDIR\Montaje.ico"
  CreateShortcut "$SMPROGRAMS\Montaje 2\Manual de Montaje.lnk" "$INSTDIR\docs\Manual.html"
  CreateShortcut "$SMPROGRAMS\Montaje 2\Desinstalar Montaje 2.lnk" "$INSTDIR\Desinstalar.exe"
  CreateShortcut "$DESKTOP\Montaje 2.lnk" "$INSTDIR\Montaje.exe" "" "$INSTDIR\Montaje.ico"
  WriteRegStr HKCU "Software\Montaje2" "Dir" "$INSTDIR"
  ; "Abrir con" for .mtj without taking over Montaje 1.x as the default
  WriteRegStr HKCU "Software\Classes\Montaje2.Proyecto" "" "Proyecto de Montaje"
  WriteRegStr HKCU "Software\Classes\Montaje2.Proyecto\DefaultIcon" "" "$INSTDIR\Montaje.ico"
  WriteRegStr HKCU "Software\Classes\Montaje2.Proyecto\shell\open\command" "" '"$INSTDIR\Montaje.exe" "%1"'
  WriteRegStr HKCU "Software\Classes\.mtj\OpenWithProgids" "Montaje2.Proyecto" ""
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "DisplayName" "Montaje 2.0"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "DisplayVersion" "${VER}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "Publisher" "Montaje"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "DisplayIcon" "$INSTDIR\Montaje.ico"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "UninstallString" '"$INSTDIR\Desinstalar.exe"'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2" "NoRepair" 1
SectionEnd

Section "Uninstall"
  ; Program files only: the AI (runtime, models) and your data, if they live here, stay unless you delete them.
  RMDir /r "$INSTDIR\platforms"
  RMDir /r "$INSTDIR\styles"
  RMDir /r "$INSTDIR\imageformats"
  RMDir /r "$INSTDIR\docs"
  RMDir /r "$INSTDIR\ai"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\Montaje.exe"
  Delete "$INSTDIR\Montaje.ico"
  Delete "$INSTDIR\LICENCIAS.txt"
  Delete "$INSTDIR\instalar_todas_las_IAs.bat"
  Delete "$INSTDIR\Desinstalar.exe"
  RMDir "$INSTDIR"
  RMDir /r "$SMPROGRAMS\Montaje 2"
  Delete "$DESKTOP\Montaje 2.lnk"
  DeleteRegKey HKCU "Software\Classes\Montaje2.Proyecto"
  DeleteRegValue HKCU "Software\Classes\.mtj\OpenWithProgids" "Montaje2.Proyecto"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Montaje2"
  DeleteRegKey HKCU "Software\Montaje2"
SectionEnd
