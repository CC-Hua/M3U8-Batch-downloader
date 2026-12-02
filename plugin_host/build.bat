@echo off
rem Build 32-bit plugin host with MSVC x86 (static CRT)
setlocal
call "D:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /MT /O2 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS host.cpp /link /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /OUT:plugin_host.exe
if errorlevel 1 exit /b 1
echo BUILD_OK

