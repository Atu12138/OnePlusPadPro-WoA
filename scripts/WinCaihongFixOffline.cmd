@echo off
setlocal enabledelayedexpansion
title SharkyWoA-caihong Offline WCN7850 Hardening + Diag Collector

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\FixWcn7850PciePm.ps1" set SRC=%%D:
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

set DIAG=%SRC%\win_logs\diag
mkdir "%DIAG%" 2>nul

echo [1/3] Collecting logs and crash dumps...
for %%F in (winsheng_usb.log winsheng_touch.log winsheng_perf.log winsheng_keys.log winsheng_pwr.log wcn7850_pm_fix.log) do (
    if exist "%WIN%\Users\Public\%%F" copy /Y "%WIN%\Users\Public\%%F" "%DIAG%\%%F" >nul 2>&1
)
dir /A "%WIN%\Users\Public" > "%DIAG%\public_dir.txt" 2>&1
dir /A "%WIN%\Windows\Minidump" > "%DIAG%\minidump_dir.txt" 2>&1
if exist "%WIN%\Windows\Minidump\*.dmp" copy /Y "%WIN%\Windows\Minidump\*.dmp" "%DIAG%\" >nul 2>&1
if exist "%WIN%\Windows\MEMORY.DMP" dir "%WIN%\Windows\MEMORY.DMP" >> "%DIAG%\minidump_dir.txt" 2>&1

echo [2/3] Offline-hardening WCN7850 PCI + NIC registry keys...
reg load HKLM\OFF_SYS "%WIN%\Windows\System32\config\SYSTEM" > "%DIAG%\offline_fix.log" 2>&1

reg add "HKLM\OFF_SYS\ControlSet001\Control\CrashControl" /v AutoReboot /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1

reg query "HKLM\OFF_SYS\ControlSet001\Enum\PCI" /k /f "VEN_17CB" > "%DIAG%\pci_keys.txt" 2>&1
reg query "HKLM\OFF_SYS\ControlSet001\Services\qcwlan" >> "%DIAG%\pci_keys.txt" 2>&1
reg query "HKLM\OFF_SYS\ControlSet001\Services\QcomUsb" >> "%DIAG%\pci_keys.txt" 2>&1

for /f "delims=" %%K in ('reg query "HKLM\OFF_SYS\ControlSet001\Enum\PCI" 2^>nul') do (
    echo %%K | find /I "VEN_17CB" >nul
    if not errorlevel 1 (
        for /f "delims=" %%I in ('reg query "%%K" 2^>nul') do (
            echo [PCI] Hardening %%I >> "%DIAG%\offline_fix.log"
            set "DPG=%%I\Device Parameters\e5b3b5ac-9725-4f78-963f-03dfb1d828c7"
            reg add "!DPG!" /v ASPMOptIn /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
            reg add "!DPG!" /v ASPMOptOut /t REG_DWORD /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
            reg add "!DPG!" /v D3ColdSupported /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
            reg add "!DPG!" /v RecoveryDisabled /t REG_DWORD /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
            reg add "%%I\Device Parameters" /v D3ColdSupported /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
            reg add "%%I\Device Parameters\WDF" /v WdfDirectedPowerTransitionEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        )
    )
)

set "NETCLS=HKLM\OFF_SYS\ControlSet001\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}"
for /f "delims=" %%S in ('reg query "%NETCLS%" 2^>nul') do (
    reg query "%%S" 2>nul | find /I "17CB" >nul
    if not errorlevel 1 (
        echo [NIC] Hardening %%S >> "%DIAG%\offline_fix.log"
        reg add "%%S" /v DmaAddressWidth /t REG_DWORD /d 35 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v NumOfMapRegisters /t REG_DWORD /d 64 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v RxBufferBudget /t REG_DWORD /d 4096 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v RecoveryPolicy /t REG_DWORD /d 3 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v PCIEPolicy /t REG_DWORD /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v ASPMValue /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v DisableL1ssDuringDownload /t REG_DWORD /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v S0D3ColdEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v S0IdleEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v IdlePowerSave /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v ProtocolPowerSave /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v LowPowerListenEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v D3TimingOpEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v SlpmEventEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v DisableSocRetention /t REG_DWORD /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v qdssTraceEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v psQpower /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v ftEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v EnableSecondaryStation /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v TxRxDpcEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v wowEnable /t REG_DWORD /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v PnPCapabilities /t REG_DWORD /d 24 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v NetworkAddress /t REG_SZ /d 024341240401 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v "*RSS" /t REG_SZ /d 1 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v "*NumRSSQueues" /t REG_SZ /d 4 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v "*RssBaseProcNumber" /t REG_SZ /d 4 /f >> "%DIAG%\offline_fix.log" 2>&1
        reg add "%%S" /v StaWirelessMode /t REG_SZ /d 0 /f >> "%DIAG%\offline_fix.log" 2>&1
    )
)

reg unload HKLM\OFF_SYS >> "%DIAG%\offline_fix.log" 2>&1

echo [3/3] Cleaning sharky-boot.cfg and rebooting...
del /F /Q %SRC%\sharky-boot.cfg >nul 2>&1
echo [OK] Offline WCN7850 hardening + diag collection complete! Rebooting in 3s...
ping -n 4 127.0.0.1 >nul
wpeutil reboot
goto :eof

:fail
echo [ERR] Partition not found!
goto :eof
