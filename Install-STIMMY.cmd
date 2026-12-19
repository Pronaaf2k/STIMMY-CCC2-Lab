@echo off
setlocal
echo Preparing STIMMY development tools and firmware for Windows...
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Action Setup
if errorlevel 1 goto failed
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Action BuildESP32
if errorlevel 1 goto failed
echo.
echo Setup complete. Open index.html and follow README.md for wiring and flashing.
echo If the ST-LINK USB driver is needed, right-click Install-STLINK.cmd and select Run as administrator.
pause
exit /b 0

:failed
echo.
echo Setup failed. See the output above and README.md for next steps.
pause
exit /b 1
