# WinCaihongInit.ps1 - First-Logon Certificate, Driver, and GPT Guard Installer
# OnePlus Pad Pro (caihong / OPD2404, Qualcomm SM8650, Windows 11 ARM64)
$ErrorActionPreference = 'Continue'
$BaseDir = 'C:\WinCaihong'
$LogFile = "$BaseDir\init.log"
New-Item -ItemType Directory -Force -Path $BaseDir | Out-Null

function Log([string]$Msg) {
    $line = "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') $Msg"
    Write-Host $line
    Add-Content -Path $LogFile -Value $line -Encoding UTF8
}

Log "=== WinCaihongInit start (OPD2404 SM8650) ==="

# 1. Import WinCaihongTest2026 test-signing certificate to Root & TrustedPublisher
$CertPath = "$BaseDir\cert\wincaihong_test.cer"
if (Test-Path -LiteralPath $CertPath) {
    Log "[1/4] Importing test certificate: $CertPath"
    & certutil.exe -addstore -f Root $CertPath 2>&1 | ForEach-Object { Log "  $_" }
    & certutil.exe -addstore -f TrustedPublisher $CertPath 2>&1 | ForEach-Object { Log "  $_" }
} else {
    Log "[WARN] Test certificate missing: $CertPath"
}

# 2. Install/re-verify all Phase-2 signed ARM64 drivers
$DrvDir = "$BaseDir\drivers"
if (Test-Path -LiteralPath $DrvDir) {
    Log "[2/4] Installing signed drivers from $DrvDir"
    & pnputil.exe /add-driver "$DrvDir\*.inf" /subdirs /install 2>&1 | ForEach-Object { Log "  $_" }
}

# 3. Activate WinShengGptGuard boot-start DiskDrive upper filter (protects Android + macOS 4K GPT)
$GptScript = "$BaseDir\Configure-GptGuard.ps1"
$GptSys    = "$BaseDir\drivers\WinShengGptGuard\WinShengGptGuard.sys"
if ((Test-Path -LiteralPath $GptScript) -and (Test-Path -LiteralPath $GptSys)) {
    Log "[3/4] Installing WinShengGptGuard boot-start GPT protection filter..."
    try {
        & $GptScript -Install -DriverSource $GptSys 2>&1 | ForEach-Object { Log "  $_" }
    } catch {
        Log "[WARN] Configure-GptGuard.ps1 failed: $($_.Exception.Message)"
    }
}

# 4. Disable hibernation to save ~6 GiB on 80 GiB partition
Log "[4/4] Disabling hibernation (powercfg /h off)..."
& powercfg.exe /h off 2>&1 | ForEach-Object { Log "  $_" }

Log "=== WinCaihongInit complete! Rebooting once to activate GPT Guard + drivers ==="
Start-Sleep -Seconds 5
& shutdown.exe /r /t 3 /c "WinCaihong initial setup complete - rebooting to activate drivers"
