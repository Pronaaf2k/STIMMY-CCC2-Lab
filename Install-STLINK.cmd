@echo off
setlocal
echo Installing the bundled ST-LINK V2 USB driver for Windows...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Action Driver
set "result=%errorlevel%"
if not "%result%"=="0" echo If necessary, right-click Install-STLINK.cmd and select Run as administrator.
pause
exit /b %result%
