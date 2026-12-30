@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo [build] vcvars64 failed
  exit /b 1
)
cd /d "%~dp0"
cl /nologo /O2 /EHsc /std:c++17 /DUNICODE /D_UNICODE /Fe:"..\ARAMLabNative.exe" main.cpp overlay.cpp
if errorlevel 1 (
  echo [build] compile failed
  exit /b 1
)
echo [build] OK - ..\ARAMLabNative.exe
