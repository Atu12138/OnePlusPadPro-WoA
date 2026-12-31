@echo off
title SharkyWoA-caihong Touch Firmware Injector + Log Collector
echo ========================================================================
echo   Injecting OPD2404 NT36532 Touch Firmware (CSOT) into Windows 11
echo ========================================================================

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\novatek_nt36532_n81a_fw_csot.bin" set SRC=%%D:
)
if "%SRC%"=="" goto :fail_src
echo [OK] Found firmware source on %SRC%

set WIN=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\Windows\System32\ntoskrnl.exe" set WIN=%%D:
)
if "%WIN%"=="" (
    echo [INFO] Assigning letter W: to Disk 0 Partition 19...
    echo select disk 0 > X:\dp_w.txt
    echo select partition 19 >> X:\dp_w.txt
    echo assign letter=W >> X:\dp_w.txt
    diskpart /s X:\dp_w.txt >nul 2>&1
    if exist "W:\Windows\System32\ntoskrnl.exe" set WIN=W:
)
if "%WIN%"=="" goto :fail_win
echo [OK] Found Windows 11 partition on %WIN%

mkdir %SRC%\win_logs 2>nul
copy /Y %WIN%\WinCaihong\init.log %SRC%\win_logs\ >nul 2>&1
copy /Y %WIN%\Users\Public\*.log %SRC%\win_logs\ >nul 2>&1
dir %WIN%\Windows\System32\drivers\Novatek* %WIN%\Windows\System32\drivers\Sheng* %WIN%\Windows\System32\drivers\SM8550* %WIN%\Windows\System32\drivers\Qcom* %WIN%\Windows\System32\drivers\WinSheng* > %SRC%\win_logs\drivers_dir.txt 2>&1

copy /Y %SRC%\WinCaihong\novatek_nt36532_n81a_fw_csot.bin %WIN%\Windows\System32\drivers\novatek_nt36532_n81a_fw_csot.bin > %SRC%\win_logs\fw_inject.log 2>&1
if errorlevel 1 goto :fail_copy
dir %WIN%\Windows\System32\drivers\novatek_nt36532_n81a_fw_csot.bin >> %SRC%\win_logs\fw_inject.log 2>&1
echo [OK] Touch firmware injected cleanly! >> %SRC%\win_logs\fw_inject.log

del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] Removed sharky-boot.cfg so next boot goes straight to Windows 11!
echo [OK] Rebooting in 3 seconds...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail_src
echo [ERR] Firmware not found on any volume!
goto :eof

:fail_win
echo [ERR] Windows 11 partition not found!
echo list volume | diskpart
goto :eof

:fail_copy
echo [ERR] Copy firmware failed!
type %SRC%\win_logs\fw_inject.log
goto :eof
