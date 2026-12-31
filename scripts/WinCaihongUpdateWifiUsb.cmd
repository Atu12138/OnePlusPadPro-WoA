@echo off
title SharkyWoA-caihong OPD2404 Wi-Fi 7 + USB-C Offline Updater
echo ========================================================================
echo   Installing WCN7850 Wi-Fi 7 (qcwlanhmt8380) + PM Hardening in Win11
echo ========================================================================

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\drivers\QcomWcn7850Wifi\qcwlanhmt8380.inf" set SRC=%%D:
)
if "%SRC%"=="" goto :fail

set WIN=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\Windows\System32\ntoskrnl.exe" set WIN=%%D:
)
if "%WIN%"=="" (
    echo select disk 0 > X:\dp_w.txt
    echo select partition 19 >> X:\dp_w.txt
    echo assign letter=W >> X:\dp_w.txt
    diskpart /s X:\dp_w.txt >nul 2>&1
    if exist "W:\Windows\System32\ntoskrnl.exe" set WIN=W:
)
if "%WIN%"=="" goto :fail

mkdir %SRC%\win_logs 2>nul
mkdir %WIN%\WinCaihong 2>nul

echo [1/4] Collecting existing telemetry logs...
for %%F in (winsheng_touch.log winsheng_perf.log winsheng_keys.log winsheng_power.log wcn7850_pm_fix.log) do (
    if exist "%WIN%\Users\Public\%%F" copy /Y "%WIN%\Users\Public\%%F" "%SRC%\win_logs\%%F" >nul 2>&1
)

echo [2/4] Injecting WCN7850 Wi-Fi 7 + OPD2404 QcomUsb drivers...
dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\QcomWcn7850Wifi > %SRC%\win_logs\wifi_update.log 2>&1
echo WIFI_DISM_RC=%ERRORLEVEL% >> %SRC%\win_logs\wifi_update.log
if exist "%SRC%\WinCaihong\drivers\QcomUsb\QcomUsb.inf" (
    dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\QcomUsb /ForceUnsigned >> %SRC%\win_logs\wifi_update.log 2>&1
    echo USB_DISM_RC=%ERRORLEVEL% >> %SRC%\win_logs\wifi_update.log
)

echo [3/4] Installing FixWcn7850PciePm.ps1 + offline CrashControl/RunOnce...
copy /Y %SRC%\WinCaihong\FixWcn7850PciePm.ps1 %WIN%\WinCaihong\FixWcn7850PciePm.ps1 >> %SRC%\win_logs\wifi_update.log 2>&1

reg load HKLM\OFF_SYS %WIN%\Windows\System32\config\SYSTEM >> %SRC%\win_logs\wifi_update.log 2>&1
reg add "HKLM\OFF_SYS\ControlSet001\Control\CrashControl" /v AutoReboot /t REG_DWORD /d 1 /f >> %SRC%\win_logs\wifi_update.log 2>&1
reg unload HKLM\OFF_SYS >> %SRC%\win_logs\wifi_update.log 2>&1

reg load HKLM\OFF_SW %WIN%\Windows\System32\config\SOFTWARE >> %SRC%\win_logs\wifi_update.log 2>&1
reg add "HKLM\OFF_SW\Microsoft\Windows\CurrentVersion\RunOnce" /v WinCaihongFixWcnPm /t REG_SZ /d "powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\WinCaihong\FixWcn7850PciePm.ps1 -NoReboot" /f >> %SRC%\win_logs\wifi_update.log 2>&1
reg unload HKLM\OFF_SW >> %SRC%\win_logs\wifi_update.log 2>&1

echo [4/4] Cleaning sharky-boot.cfg and rebooting...
del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] WCN7850 Wi-Fi 7 driver staged! Rebooting in 3s...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail
echo [ERR] Source (QcomWcn7850Wifi) or Windows 11 partition not found!
goto :eof
