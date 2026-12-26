@echo off
setlocal
cd /d "%~dp0"
if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    winget install --exact --id MSYS2.MSYS2 --source winget
    if errorlevel 1 exit /b 1
)
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    echo Set MSYS2_ROOT to your MSYS2 installation folder.
    exit /b 1
)
set "MSYSTEM=UCRT64"
set "CHERE_INVOKING=1"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "bash ./install.sh"
exit /b %errorlevel%
