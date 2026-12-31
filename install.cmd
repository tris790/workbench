@echo off
setlocal
cd /d "%~dp0"
wsl.exe --exec bash -c "exit 0" >nul 2>&1
if errorlevel 1 (
    echo Building needs WSL with a Linux distribution such as Ubuntu 24.04.
    echo Run "wsl --install", or use the prebuilt workbench-windows-x64.zip instead.
    exit /b 1
)
wsl.exe --exec bash ./build-windows.sh
if errorlevel 1 exit /b 1
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\windows\install.ps1" "%~dp0build-windows"
exit /b %errorlevel%
