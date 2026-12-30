@echo off
chcp 65001 >nul
cd /d "%~dp0"
if not exist "ARAMLabNative.exe" (
  echo ARAMLabNative.exe missing. Please rebuild native\build.ps1
  pause
  exit /b 1
)
start "" "ARAMLabNative.exe"
