@echo off
setlocal
cd /d "%~dp0"
rem Single-folder entry point: this repo root IS the one NIGHTFALL folder.
rem Loader.ps1 (in tools\desktop-loader) pulls the newest source, makes sure
rem the single repo-root NIGHTFALL.exe is up to date (Release download or
rem build fallback), then launches it. The exe also self-updates from
rem GitHub Releases on launch. Logs: %TEMP%\nightfall-loader.log
call "%~dp0tools\desktop-loader\Loader.bat"
exit /b %errorlevel%
