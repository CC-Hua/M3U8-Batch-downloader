@echo off
setlocal
call "D:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /MT /O2 /W3 /D_CRT_SECURE_NO_WARNINGS plugin_test.c /link /DLL /DEF:plugin_test.def /OUT:plugin_test.dxy
if errorlevel 1 exit /b 1
echo BUILD_OK
