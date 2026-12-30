$msvc='C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207'
$sdk='C:\Program Files (x86)\Windows Kits\10'
$env:INCLUDE="$msvc\include;$sdk\Include\10.0.26100.0\um;$sdk\Include\10.0.26100.0\shared;$sdk\Include\10.0.26100.0\ucrt"
$env:LIB="$msvc\lib\x64;$sdk\Lib\10.0.26100.0\um\x64;$sdk\Lib\10.0.26100.0\ucrt\x64"
$cl="$msvc\bin\Hostx64\x64\cl.exe"
$root=Split-Path (Split-Path $MyInvocation.MyCommand.Path -Parent) -Parent
Push-Location (Split-Path $MyInvocation.MyCommand.Path -Parent)
& $cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /Fe:"$root\ARAMLabNative.exe" main.cpp overlay.cpp vision.cpp ui.cpp /link User32.Lib Gdi32.Lib Shell32.Lib WinHttp.Lib GdiPlus.Lib Comctl32.Lib Comdlg32.Lib Ole32.Lib OleAut32.Lib Wbemuuid.Lib
Pop-Location
