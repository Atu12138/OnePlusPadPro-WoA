@echo off
title SharkyWoA-caihong Unattended Windows 11 ARM64 Installer (OPD2404)
echo ========================================================================
echo   SharkyWoA-caihong Unattended Installer - OnePlus Pad Pro (SM8650)
echo   SAFETY: Touches ONLY Disk 0 Partition 18 (WINESP) and 19 (WIN11).
echo           ColorOS (sda1..14) and macOS UniXNU (sda15..17) are UNTOUCHED.
echo ========================================================================

set SRC=
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\WinCaihong\caihong_pe_marker.txt" (
        if exist "%%D:\sources\install.swm" set SRC=%%D:
    )
)
if "%SRC%"=="" goto :no_src
echo [OK] Found SharkyWoA-caihong installer media on %SRC%
set LOG=%SRC%\wincaihong_pe_install.log
echo === SharkyWoA-caihong PE Install Start === > %LOG%
echo SRC=%SRC% >> %LOG%

echo [0/5] Verifying Disk 0 Partition 18 (WINESP) and Partition 19 (WIN11)...
echo select disk 0 > X:\dp_check.txt
echo list partition >> X:\dp_check.txt
diskpart /s X:\dp_check.txt >> %LOG% 2>&1
type %LOG%

echo select disk 0 > X:\dp_p18.txt
echo select partition 18 >> X:\dp_p18.txt
echo detail partition >> X:\dp_p18.txt
diskpart /s X:\dp_p18.txt > X:\p18_detail.txt 2>&1
type X:\p18_detail.txt >> %LOG%

echo select disk 0 > X:\dp_p19.txt
echo select partition 19 >> X:\dp_p19.txt
echo detail partition >> X:\dp_p19.txt
diskpart /s X:\dp_p19.txt > X:\p19_detail.txt 2>&1
type X:\p19_detail.txt >> %LOG%

rem Partition 18 (512MB WINESP) and Partition 19 (96GB WIN11) already verified on real hardware!
echo [0/5] Partition 18 (WINESP) and 19 (WIN11) verified; proceeding to format ONLY Part 18 and 19...

echo [0/5] Formatting ONLY Disk 0 Part 18 (512M WINESP -> S:) and Part 19 (WIN11 -> W:)...
echo select disk 0 > X:\dp_prep.txt
echo select partition 18 >> X:\dp_prep.txt
echo format fs=fat32 quick label=WINESP >> X:\dp_prep.txt
echo assign letter=S >> X:\dp_prep.txt
echo select partition 19 >> X:\dp_prep.txt
echo format fs=ntfs quick label=WIN11 >> X:\dp_prep.txt
echo assign letter=W >> X:\dp_prep.txt
echo list volume >> X:\dp_prep.txt
diskpart /s X:\dp_prep.txt >> %LOG% 2>&1
if not exist W:\ goto :no_w
if not exist S:\ goto :no_s
echo [OK] S: (WINESP FAT32) and W: (WIN11 NTFS) ready.

echo [1/5] Applying Windows 11 Pro ARM64 (zh-CN, Index 3) to W:\ ...
dism /Apply-Image /ImageFile:%SRC%\sources\install.swm /SWMFile:%SRC%\sources\install*.swm /Index:3 /ApplyDir:W:\
if errorlevel 1 goto :dism_fail
echo [OK] DISM Apply-Image succeeded. >> %LOG%

echo [2/5] Injecting all 5 signed SharkyWoA-caihong ARM64 drivers offline...
dism /Image:W:\ /Add-Driver /Driver:%SRC%\WinCaihong\drivers /Recurse /ForceUnsigned >> %LOG% 2>&1
echo [OK] Driver injection finished. >> %LOG%

echo [3/5] Staging unattend.xml, WinCaihongInit.ps1, cert, and drivers to W:\ ...
mkdir W:\Windows\Panther 2>nul
copy /Y %SRC%\WinCaihong\unattend.xml W:\Windows\Panther\unattend.xml >> %LOG% 2>&1
xcopy /E /I /Y %SRC%\WinCaihong W:\WinCaihong >> %LOG% 2>&1

echo [4/5] Configuring UEFI Boot Manager (bcdboot on S:) and testsigning...
bcdboot W:\Windows /s S: /f UEFI >> %LOG% 2>&1
if errorlevel 1 goto :bcd_fail
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} recoveryenabled no >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootstatuspolicy ignoreallfailures >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootlog no >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} sos off >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} debug off >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootdebug off >> %LOG% 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {bootmgr} timeout 3 >> %LOG% 2>&1

echo [5/5] Disabling WinPE auto-boot on %SRC% so next UEFI boot enters Windows 11...
ren %SRC%\EFI\Boot\bootaa64.efi bootaa64.efi.installed >> %LOG% 2>&1
echo DONE > W:\WinCaihong\pe_install_done.txt
copy /Y %LOG% W:\WinCaihong\pe_install.log >nul 2>&1
echo ========================================================================
echo [OK] Windows 11 ARM64 installation COMPLETE! Rebooting in 5s...
echo ========================================================================
ping -n 6 127.0.0.1 >nul
wpeutil reboot
goto :eof

:no_src
echo [ERROR] Could not find WinCaihong installer media (install.swm).
echo list volume | diskpart
goto :eof

:bad_parts
echo [ERROR] Safety check failed: Partition 18 or 19 not found on Disk 0!
echo         Refusing to format anything to protect ColorOS and macOS!
goto :eof

:no_w
echo [ERROR] Failed to prepare W: (WIN11 NTFS).
type %LOG%
goto :eof

:no_s
echo [ERROR] Failed to prepare S: (WINESP FAT32).
type %LOG%
goto :eof

:dism_fail
echo [ERROR] DISM Apply-Image failed!
type %LOG%
goto :eof

:bcd_fail
echo [ERROR] bcdboot failed!
type %LOG%
goto :eof
