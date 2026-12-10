@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /EHsc /std:c++17 /O2 /MD /W3 main.cpp /Fe:nf-offsetdumper.exe user32.lib
exit /b %ERRORLEVEL%
