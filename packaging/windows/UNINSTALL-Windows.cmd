@echo off
setlocal EnableExtensions
title TuneX uninstaller

rem TuneX 0.5.8 - manual uninstaller.
rem If TuneX was installed with the Setup.exe, this delegates to the Windows
rem uninstaller and then offers to remove the AI models and license texts.
rem Without the installer (manual VST3 copy) it removes the plugin folder.

if /I "%~1"=="--elevated" goto run

net session >nul 2>&1
if errorlevel 1 (
  echo Requesting administrator permissions...
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -ArgumentList '--elevated' -Verb RunAs"
  exit /b
)

:run
set "VST3=C:\Program Files\Common Files\VST3\TuneX.vst3"
set "DOCS=C:\Program Files\GerX\TuneX"
set "MODELS=C:\ProgramData\GerX\TuneX"

if exist "%DOCS%\unins000.exe" (
  echo Running the TuneX Windows uninstaller...
  start "" /wait "%DOCS%\unins000.exe" /SILENT
) else (
  echo Removing %VST3% ...
  if exist "%VST3%" rmdir /s /q "%VST3%"
)

set "ANSWER=N"
set /p ANSWER=Remove AI models and license texts too? [y/N]: 
if /I "%ANSWER%"=="Y" (
  echo Removing %MODELS% ...
  if exist "%MODELS%" rmdir /s /q "%MODELS%"
  if exist "%DOCS%" rmdir /s /q "%DOCS%"
)

echo.
echo TuneX uninstalled. Restart your DAW and rescan plug-ins if it is open.
pause
endlocal
