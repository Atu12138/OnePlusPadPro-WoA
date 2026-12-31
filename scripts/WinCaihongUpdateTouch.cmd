@echo off
title SharkyWoA-caihong OPD2404 Touch Driver Updater
echo ========================================================================
echo   Updating OPD2404 NovatekTouch (GPIO-SPI NT36532) Driver in Windows 11
echo ========================================================================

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

mkdir %SRC%\win_logs 2>nul
copy /Y %WIN%\Users\Public\winsheng_touch.log %SRC%\win_logs\winsheng_touch_prev.log >nul 2>&1
del /F /Q %WIN%\Users\Public\winsheng_touch.log >nul 2>&1

dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\NovatekTouch /ForceUnsigned > %SRC%\win_logs\touch_update.log 2>&1
copy /Y %SRC%\WinCaihong\novatek_nt36532_n81a_fw_csot.bin %WIN%\Windows\System32\drivers\novatek_nt36532_n81a_fw_csot.bin >> %SRC%\win_logs\touch_update.log 2>&1
del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] Updated NovatekTouch.sys v2.5.0.0! Rebooting in 3s...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail
echo [ERR] Source or Windows partition not found!
goto :eof
