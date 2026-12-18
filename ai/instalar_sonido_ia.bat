@echo off
rem Instala el sonido con IA (MMAudio) y la separacion de voz (Demucs) en la IA ya instalada de Montaje.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0instalar_sonido_ia.ps1" %*
echo.
pause
