@echo off
setlocal
cd /d "%~dp0"

set "SCRIPT=%~dp0Loader.ps1"

net session >nul 2>&1
if %errorlevel%==0 goto :run

echo Requesting administrator rights...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File','%SCRIPT%')"
exit /b

:run
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%"
if errorlevel 1 pause
exit /b
