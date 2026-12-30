@echo off
chcp 936 >nul
setlocal
set "ORIG=C:\Tools\aramlab-extract\海克斯大乱斗助手.exe"
if not exist "%ORIG%" (
  echo 未找到原版程序: %ORIG%
  pause
  exit /b 1
)
cd /d "C:\Tools\aramlab-extract"
start "" "%ORIG%"
endlocal
