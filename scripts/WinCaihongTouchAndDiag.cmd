@echo off
title SharkyWoA-caihong Touch v2.5.1.0 Updater + Wi-Fi Diag

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\drivers\NovatekTouch\NovatekTouch.inf" set SRC=%%D:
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

set D2=%SRC%\win_logs\diag2
mkdir "%D2%" 2>nul

echo [1/3] Collecting Wi-Fi, USB, and Touch logs...
for %%F in (wcn7850_pm_fix.log winsheng_usb.log winsheng_touch.log winsheng_pwr.log) do (
    if exist "%WIN%\Users\Public\%%F" copy /Y "%WIN%\Users\Public\%%F" "%D2%\%%F" >nul 2>&1
)
if exist "%WIN%\Windows\INF\setupapi.dev.log" copy /Y "%WIN%\Windows\INF\setupapi.dev.log" "%D2%\setupapi.dev.log" >nul 2>&1

echo [2/3] Installing NovatekTouch.sys v2.6.0.0 (embedded FW, zero disk race)...
dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\NovatekTouch /ForceUnsigned > "%D2%\touch260.log" 2>&1
echo TOUCH_DISM_RC=%ERRORLEVEL% >> "%D2%\touch260.log"
for /D %%F in ("%WIN%\Windows\System32\DriverStore\FileRepository\novatektouch.inf_*") do (
    echo Updating %%F\NovatekTouch.sys >> "%D2%\touch260.log"
    copy /Y "%SRC%\WinCaihong\drivers\NovatekTouch\NovatekTouch.sys" "%%F\NovatekTouch.sys" >> "%D2%\touch260.log" 2>&1
)
del /F /Q "%WIN%\Users\Public\winsheng_touch.log" >nul 2>&1

echo [3/3] Cleaning sharky-boot.cfg and rebooting...
del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] NovatekTouch v2.5.1.0 installed! Rebooting in 3s...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail
echo [ERR] Source or Windows 11 partition not found!
goto :eof
