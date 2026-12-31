@echo off
title SharkyWoA-caihong OPD2404 USB3 Orient + ADSP OTG Updater

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\drivers\QcomPower\QcomPower.inf" set SRC=%%D:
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

set LOG=%SRC%\win_logs\adsp_otg_update.log
mkdir "%SRC%\win_logs\prev_boot" 2>nul

echo [1/4] Collecting previous boot logs...
copy /Y "%WIN%\Users\Public\caihong_adsp_otg.log" "%SRC%\win_logs\prev_boot\" >nul 2>&1
copy /Y "%WIN%\Users\Public\winsheng_usb.log" "%SRC%\win_logs\prev_boot\" >nul 2>&1
copy /Y "%WIN%\Users\Public\winsheng_pwr.log" "%SRC%\win_logs\prev_boot\" >nul 2>&1

echo [2/4] Updating QcomPower.sys v2.2.2.0 (CC_ORI + OPLUS 5V OTG)...
dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\QcomPower /ForceUnsigned > "%LOG%" 2>&1
echo PWR_DISM_RC=%ERRORLEVEL% >> "%LOG%"
for /D %%F in ("%WIN%\Windows\System32\DriverStore\FileRepository\qcompower.inf_*") do (
    echo Updating %%F\QcomPower.sys >> "%LOG%"
    copy /Y "%SRC%\WinCaihong\drivers\QcomPower\QcomPower.sys" "%%F\QcomPower.sys" >> "%LOG%" 2>&1
)

echo [3/4] Updating QcomUsb.sys v2.4.0.0 (QMP USB3 CC_ORI Flip + eUSB2 HS Recovery)...
dism /Image:%WIN%\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers\QcomUsb /ForceUnsigned >> "%LOG%" 2>&1
echo USB_DISM_RC=%ERRORLEVEL% >> "%LOG%"
for /D %%F in ("%WIN%\Windows\System32\DriverStore\FileRepository\qcomusb.inf_*") do (
    echo Updating %%F\QcomUsb.sys >> "%LOG%"
    copy /Y "%SRC%\WinCaihong\drivers\QcomUsb\QcomUsb.sys" "%%F\QcomUsb.sys" >> "%LOG%" 2>&1
)

del /F /Q "%WIN%\Users\Public\caihong_adsp_otg.log" >nul 2>&1
del /F /Q "%WIN%\Users\Public\winsheng_usb.log" >nul 2>&1

echo [4/4] Cleaning sharky-boot.cfg and rebooting...
del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] QcomPower v2.2.2.0 + QcomUsb v2.4.0.0 installed! Rebooting in 3s...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail
echo [ERR] Source or Windows 11 partition not found!
goto :eof
