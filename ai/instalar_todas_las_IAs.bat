@echo off
setlocal
rem Instala todas las IAs de Montaje (video con Wan 2.2 en ComfyUI, labios con MuseTalk, MMAudio y Demucs).
rem No instala voces sinteticas ni clonacion de voz: el audio de los videoclips es siempre tu cancion.
rem Uso: doble clic. Opcional: instalar_todas_las_IAs.bat "C:\otra\carpeta"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
set "HERE=%~dp0"
if exist "%HERE%ai\install_ia.ps1" (set "AI=%HERE%ai") else (set "AI=%HERE%")
set "DEST=%LOCALAPPDATA%\Programs\Montaje"
if not exist "%DEST%\runtime" set "DEST=%LOCALAPPDATA%\Programs\Montaje 2"
if not "%~1"=="" set "DEST=%~1"
echo.
echo  Montaje - instalacion de todas las IAs
echo  Carpeta de la IA: %DEST%
echo  Puede tardar mucho: descarga PyTorch, ComfyUI y los modelos (decenas de GB).
echo  Si se corta, vuelve a ejecutarlo: sigue donde se quedo.
echo.
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%AI%\install_ia.ps1" -DataRoot "%DEST%" -SinVoces
if errorlevel 1 (
  echo.
  echo  Algo ha fallado. Copia las ultimas lineas de arriba y envialas.
  pause
  exit /b 1
)
echo.
echo  Listo. Abre Montaje 2 y, en el panel Estudio IA, comprueba que pone "IA lista".
pause
