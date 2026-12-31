<#
.SYNOPSIS
    Zero-risk Windows 11 ARM64 optimizer/diagnostics for 4K60 AV1/VP9/HEVC
    browser and Media Foundation playback on OnePlus Pad Pro (caihong / OPD2404).

.DESCRIPTION
    - Sets and verifies the three Machine-level Adreno750 D3D11 Video
      Zero-Copy environment variables used by QcomIris:
          ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE=1
          ADRENO_D3D11_VIDEO_ZC=1
          ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA=1
    - Checks (read-only) Media Foundation MFT files and COM/MFT registration:
          C:\Windows\System32\WinQcomIrisMft.dll      (ARM64)
          C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll  (x86 WOW64)
    - Checks installed Microsoft AV1/VP9/HEVC/Web Media Appx video extensions.
    - Configures Edge and Chrome hardware video acceleration policy keys
      (HKLM\SOFTWARE\Policies\...\HardwareAccelerationModeEnabled = 1).
    - Checks Adaptive Brightness and Hardware-accelerated GPU scheduling
      (HAGS). Optional switches can enable them if explicitly requested:
          -EnableAdaptiveBrightness   (powercfg AC/DC adaptive brightness = 1)
          -EnableHags                 (HwSchMode = 2, reboot required)
    - Never modifies browser shortcuts or other drivers. Prints a clean
      diagnostics summary.

.PARAMETER CheckOnly
    Read-only audit mode. Reports current state and never writes registry or
    environment variables.

.PARAMETER SkipBrowserPolicies
    Do not create or update Edge/Chrome HardwareAccelerationModeEnabled keys.

.PARAMETER EnableAdaptiveBrightness
    Enables the Windows adaptive brightness power setting (AC and DC = 1)
    using powercfg. Off by default for zero-risk operation.

.PARAMETER EnableHags
    Enables Hardware-accelerated GPU scheduling (HwSchMode=2). Off by default;
    requires reboot and GPU driver support.

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeEdge4K60.ps1

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeEdge4K60.ps1 -CheckOnly
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$SkipBrowserPolicies,
    [switch]$EnableAdaptiveBrightness,
    [switch]$EnableHags
)

$ErrorActionPreference = 'Continue'

$script:CheckOnly = [bool]$CheckOnly
$script:SkipBrowserPolicies = [bool]$SkipBrowserPolicies
$script:IsAdmin = $false
$script:Counts = @{ OK = 0; SET = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }

function Test-IsAdmin {
    try {
        $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object System.Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Add-Result {
    param(
        [Parameter(Mandatory = $true)][string]$Status,
        [Parameter(Mandatory = $true)][string]$Message
    )
    $s = $Status.ToUpperInvariant()
    if (-not $script:Counts.ContainsKey($s)) { $script:Counts[$s] = 0 }
    $script:Counts[$s] = $script:Counts[$s] + 1
    Write-Host ("[{0}] {1}" -f $s, $Message)
}

function Write-Section {
    param([string]$Title)
    Write-Host ""
    Write-Host ("--- " + $Title + " ---")
}

function Test-RegistryPath {
    param([string]$Path)
    try {
        return (Test-Path -LiteralPath $Path -ErrorAction Stop)
    } catch {
        return $false
    }
}

function Get-RegDword {
    param([string]$Path, [string]$Name)
    try {
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        $v = $key.GetValue($Name)
        if ($null -eq $v) { return $null }
        return [int]$v
    } catch {
        return $null
    }
}

function Get-RegDefaultValue {
    param([string]$Path)
    try {
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        return $key.GetValue('')
    } catch {
        return $null
    }
}

function Set-MachineEnvVar {
    param([string]$Name, [string]$Expected)
    $current = [Environment]::GetEnvironmentVariable($Name, 'Machine')
    if ($current -eq $Expected) {
        Add-Result 'OK' ("Machine env {0}={1}" -f $Name, $current)
        return 'OK'
    }
    if ([string]::IsNullOrEmpty($current)) { $shown = '<unset>' } else { $shown = [string]$current }
    if ($script:CheckOnly) {
        Add-Result 'WARN' ("Machine env {0}={1} (expected {2}; -CheckOnly, not changed)" -f $Name, $shown, $Expected)
        return 'WARN'
    }
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' ("Machine env {0}={1} (expected {2}; Administrator required)" -f $Name, $shown, $Expected)
        return 'FAIL'
    }
    try {
        [Environment]::SetEnvironmentVariable($Name, $Expected, 'Machine')
        $after = [Environment]::GetEnvironmentVariable($Name, 'Machine')
        if ($after -eq $Expected) {
            Add-Result 'SET' ("Machine env {0}={1} (was {2}; sign out or reboot before next launch)" -f $Name, $after, $shown)
            return 'SET'
        }
        Add-Result 'FAIL' ("Machine env {0} verification failed (got '{1}')" -f $Name, $after)
        return 'FAIL'
    } catch {
        Add-Result 'FAIL' ("Machine env {0} write failed: {1}" -f $Name, $_.Exception.Message)
        return 'FAIL'
    }
}

function Set-DwordRegSetting {
    param(
        [string]$Path,
        [string]$Name,
        [int]$Value,
        [string]$Label
    )
    $current = Get-RegDword -Path $Path -Name $Name
    if ($null -ne $current -and $current -eq $Value) {
        Add-Result 'OK' ("{0}: {1}\{2} = {3}" -f $Label, $Path, $Name, $current)
        return 'OK'
    }
    if ($null -eq $current) { $shown = '<unset>' } else { $shown = [string]$current }
    if ($script:CheckOnly) {
        Add-Result 'WARN' ("{0}: {1}\{2} = {3} (expected {4}; -CheckOnly, not changed)" -f $Label, $Path, $Name, $shown, $Value)
        return 'WARN'
    }
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' ("{0}: {1}\{2} = {3} (expected {4}; Administrator required)" -f $Label, $Path, $Name, $shown, $Value)
        return 'FAIL'
    }
    try {
        if (-not (Test-RegistryPath -Path $Path)) {
            New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
        }
        New-ItemProperty -Path $Path -Name $Name -Value $Value -PropertyType DWord -Force -ErrorAction Stop | Out-Null
        $after = Get-RegDword -Path $Path -Name $Name
        if ($null -ne $after -and $after -eq $Value) {
            Add-Result 'SET' ("{0}: set {1}\{2} = {3} (was {4}; restart browser)" -f $Label, $Path, $Name, $after, $shown)
            return 'SET'
        }
        Add-Result 'FAIL' ("{0}: verification failed for {1}\{2} (got '{3}')" -f $Label, $Path, $Name, $after)
        return 'FAIL'
    } catch {
        Add-Result 'FAIL' ("{0}: write failed for {1}\{2}: {3}" -f $Label, $Path, $Name, $_.Exception.Message)
        return 'FAIL'
    }
}

function Get-PeMachine {
    param([string]$Path)
    $fs = $null
    $br = $null
    try {
        $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
        $br = New-Object System.IO.BinaryReader($fs)
        if ($br.ReadUInt16() -ne 0x5A4D) { return 'NotPE' }
        $fs.Position = 0x3C
        $peOffset = $br.ReadInt32()
        if ($peOffset -lt 0x40 -or (($peOffset + 6) -gt $fs.Length)) { return 'NotPE' }
        $fs.Position = $peOffset
        if ($br.ReadUInt32() -ne 0x00004550) { return 'NotPE' }
        $machine = $br.ReadUInt16()
        switch ($machine) {
            0xAA64 { return 'ARM64' }
            0x014C { return 'x86' }
            0x8664 { return 'x64' }
            0x01C4 { return 'ARMNT' }
            default { return ('0x' + $machine.ToString('X4')) }
        }
    } catch {
        return ('Error: ' + $_.Exception.Message)
    } finally {
        if ($null -ne $br) { $br.Close() }
        elseif ($null -ne $fs) { $fs.Close() }
    }
}

function Test-MftArtifact {
    param(
        [string]$Label,
        [string]$DllPath,
        [string]$ExpectedArch,
        [string]$ClassesRoot,
        [string]$Regsvr32Exe
    )
    if (-not (Test-Path -LiteralPath $DllPath -PathType Leaf)) {
        Add-Result 'WARN' ("{0} DLL missing: {1}" -f $Label, $DllPath)
        return
    }
    $fi = $null
    try { $fi = Get-Item -LiteralPath $DllPath -ErrorAction Stop } catch { }
    $size = 0
    if ($null -ne $fi) { $size = $fi.Length }
    $arch = Get-PeMachine -Path $DllPath
    $ver = 'n/a'
    if ($null -ne $fi -and $null -ne $fi.VersionInfo) {
        $fv = $fi.VersionInfo.FileVersion
        if (-not [string]::IsNullOrWhiteSpace($fv)) { $ver = $fv }
    }
    if ($arch -eq $ExpectedArch) {
        Add-Result 'OK' ("{0} DLL: {1} ({2} bytes, arch={3}, ver={4})" -f $Label, $DllPath, $size, $arch, $ver)
    } else {
        Add-Result 'WARN' ("{0} DLL: {1} ({2} bytes, arch={3}, expected {4}, ver={5})" -f $Label, $DllPath, $size, $arch, $ExpectedArch, $ver)
    }

    $decClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'
    $encClsid = '{7A85501D-3C14-4F90-B217-5348454E4702}'
    $decCat   = '{D6C02D4B-6833-45B4-971A-05A4B04BAB91}'
    $encCat   = '{F79EAC7D-E545-4387-BDEE-D647D7BDE42A}'

    $inprocPath = $ClassesRoot + '\CLSID\' + $decClsid + '\InprocServer32'
    $decTransform = $ClassesRoot + '\MediaFoundation\Transforms\' + $decClsid
    $decCategory  = $ClassesRoot + '\MediaFoundation\Transforms\Categories\' + $decCat + '\' + $decClsid
    $encTransform = $ClassesRoot + '\MediaFoundation\Transforms\' + $encClsid
    $encCategory  = $ClassesRoot + '\MediaFoundation\Transforms\Categories\' + $encCat + '\' + $encClsid

    $server = Get-RegDefaultValue -Path $inprocPath
    $decMftReg = ((Test-RegistryPath -Path $decTransform) -or (Test-RegistryPath -Path $decCategory))
    $encMftReg = ((Test-RegistryPath -Path $encTransform) -or (Test-RegistryPath -Path $encCategory))

    $expectedLeaf = [System.IO.Path]::GetFileName($DllPath)
    $serverOk = $false
    $serverLeaf = ''
    if (-not [string]::IsNullOrWhiteSpace([string]$server)) {
        $serverLeaf = [System.IO.Path]::GetFileName([string]$server)
        if ($serverLeaf -ieq $expectedLeaf) { $serverOk = $true }
    }

    if ($serverOk -and $decMftReg) {
        $encRegText = 'missing'
        if ($encMftReg) { $encRegText = 'registered' }
        Add-Result 'OK' ("{0} MFT registration: InprocServer32 -> {1}; decoder transform=registered; encoder transform={2}" -f $Label, ([string]$server), $encRegText)
    } elseif ($serverOk -and -not $decMftReg) {
        Add-Result 'WARN' ("{0} MFT registration: COM CLSID present but MediaFoundation decoder transform missing; re-register with: `"{1}`" /s `"{2}`"" -f $Label, $Regsvr32Exe, $DllPath)
    } else {
        $detail = 'not registered'
        if (-not [string]::IsNullOrWhiteSpace([string]$server)) { $detail = 'InprocServer32 points to ' + [string]$server }
        Add-Result 'WARN' ("{0} MFT registration: {1}; register with: `"{2}`" /s `"{3}`"" -f $Label, $detail, $Regsvr32Exe, $DllPath)
    }
}

function Get-InstalledVideoExtensions {
    $targets = [ordered]@{
        'AV1'  = 'Microsoft.AV1VideoExtension'
        'VP9'  = 'Microsoft.VP9VideoExtensions'
        'HEVC' = 'Microsoft.HEVCVideoExtension'
        'WebM' = 'Microsoft.WebMediaExtensions'
    }
    $packages = @()
    $scope = 'current user'
    if ($script:IsAdmin) {
        try {
            $packages = @(Get-AppxPackage -AllUsers -ErrorAction Stop)
            $scope = 'all users'
        } catch {
            $packages = @()
        }
    }
    if ($packages.Count -eq 0) {
        try {
            $packages = @(Get-AppxPackage -ErrorAction Stop)
        } catch {
            $packages = @()
        }
        $scope = 'current user'
    }
    foreach ($key in $targets.Keys) {
        $pkgName = $targets[$key]
        $hits = @($packages | Where-Object { $_.Name -eq $pkgName })
        if ($hits.Count -gt 0) {
            $versions = @($hits | ForEach-Object { [string]$_.Version } | Sort-Object -Unique) -join ','
            Add-Result 'OK' ("Video extension {0}: {1} installed (version={2}, scope={3})" -f $key, $pkgName, $versions, $scope)
        } else {
            Add-Result 'WARN' ("Video extension {0}: {1} not found ({2})" -f $key, $pkgName, $scope)
        }
    }
}

function Get-AdaptiveBrightnessState {
    $state = @{ AC = $null; DC = $null }
    try {
        $out = (& powercfg.exe /query SCHEME_CURRENT SUB_VIDEO 'fbd9aa66-9553-4097-ba44-ed6e9d65eab8' 2>$null | Out-String)
        $vals = @()
        foreach ($line in ($out -split "`r?`n")) {
            if ($line -match '(0x[0-9a-fA-F]{8})') {
                $vals += [Convert]::ToInt32($Matches[1].Substring(2), 16)
            }
        }
        if ($vals.Count -ge 2) {
            $state.AC = $vals[$vals.Count - 2]
            $state.DC = $vals[$vals.Count - 1]
        }
    } catch { }
    return $state
}

function Join-IfBase {
    param([string]$Base, [string]$Child)
    if ([string]::IsNullOrWhiteSpace($Base)) { return $null }
    try { return (Join-Path $Base $Child) } catch { return $null }
}

# ============================================================================
# Main
# ============================================================================
Write-Host "=== OnePlus Pad Pro (caihong) 4K60 Browser/Media Playback Optimizer ==="

if ($env:OS -ne 'Windows_NT') {
    Write-Host "[FAIL] This script must be run on Windows 11."
    exit 1
}

$script:IsAdmin = Test-IsAdmin
$modeText = 'APPLY'
if ($script:CheckOnly) { $modeText = 'CHECK-ONLY' }
$adminText = 'NO'
if ($script:IsAdmin) { $adminText = 'YES' }
Write-Host ("Mode: {0} | Administrator: {1}" -f $modeText, $adminText)

try {
    $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
    Add-Result 'INFO' ("OS: {0} {1} (build {2}, process arch {3})" -f $os.Caption, $os.Version, $os.BuildNumber, $env:PROCESSOR_ARCHITECTURE)
} catch {
    Add-Result 'INFO' ("OS: {0} (process arch {1})" -f ([System.Environment]::OSVersion.VersionString), $env:PROCESSOR_ARCHITECTURE)
}

if (-not [Environment]::Is64BitProcess) {
    Add-Result 'WARN' "32-bit/WOW64 PowerShell detected; run 64-bit PowerShell for accurate native MFT/registry checks."
}

if (-not $script:CheckOnly -and -not $script:IsAdmin) {
    Write-Host "[WARN] Not elevated: Machine environment variables and HKLM policies require Administrator."
    Write-Host "       Run PowerShell as Administrator, or use -CheckOnly for a read-only audit."
}

# --- 1. Machine GPU Video Environment Variables ---
Write-Section "1. Machine GPU Video Environment"
$gpuVideoEnv = [ordered]@{
    'ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE' = '1'
    'ADRENO_D3D11_VIDEO_ZC'                 = '1'
    'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA'    = '1'
}
foreach ($name in $gpuVideoEnv.Keys) {
    [void](Set-MachineEnvVar -Name $name -Expected $gpuVideoEnv[$name])
}

# --- 2. Media Foundation MFT Registration ---
Write-Section "2. Media Foundation MFT (WinQcomIrisMft)"
$nativeSystem32 = Join-Path $env:SystemRoot 'System32'
$sysWow64 = Join-Path $env:SystemRoot 'SysWOW64'
if (-not [Environment]::Is64BitProcess) {
    $sysnative = Join-Path $env:SystemRoot 'Sysnative'
    if (Test-Path -LiteralPath $sysnative) { $nativeSystem32 = $sysnative }
}
$nativeMftPath = Join-Path $nativeSystem32 'WinQcomIrisMft.dll'
$x86MftPath = Join-Path $sysWow64 'WinQcomIrisMft_x86.dll'

Test-MftArtifact -Label 'MFT ARM64' -DllPath $nativeMftPath -ExpectedArch 'ARM64' `
    -ClassesRoot 'HKLM:\SOFTWARE\Classes' `
    -Regsvr32Exe (Join-Path (Join-Path $env:SystemRoot 'System32') 'regsvr32.exe')

Test-MftArtifact -Label 'MFT WOW64' -DllPath $x86MftPath -ExpectedArch 'x86' `
    -ClassesRoot 'HKLM:\SOFTWARE\WOW6432Node\Classes' `
    -Regsvr32Exe (Join-Path (Join-Path $env:SystemRoot 'SysWOW64') 'regsvr32.exe')

# --- 3. Microsoft Video Extensions (Appx) ---
Write-Section "3. Microsoft Video Extensions (AV1 / VP9 / HEVC / Web Media)"
Get-InstalledVideoExtensions

# --- 4. Browser Hardware Acceleration Policies ---
Write-Section "4. Browser Hardware Acceleration Policies"
$edgePolicyKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Edge'
$chromePolicyKey = 'HKLM:\SOFTWARE\Policies\Google\Chrome'

$edgeCandidates = @(
    (Join-IfBase ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'),
    (Join-IfBase $env:ProgramFiles 'Microsoft\Edge\Application\msedge.exe')
) | Where-Object { $_ }

$chromeCandidates = @(
    (Join-IfBase $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'),
    (Join-IfBase ${env:ProgramFiles(x86)} 'Google\Chrome\Application\chrome.exe'),
    (Join-IfBase $env:LOCALAPPDATA 'Google\Chrome\Application\chrome.exe')
) | Where-Object { $_ }

foreach ($entry in @(
    @{ Name = 'Microsoft Edge'; Key = $edgePolicyKey; Candidates = @($edgeCandidates) },
    @{ Name = 'Google Chrome';  Key = $chromePolicyKey; Candidates = @($chromeCandidates) }
)) {
    $found = $null
    foreach ($cand in $entry.Candidates) {
        if (Test-Path -LiteralPath $cand -PathType Leaf) { $found = $cand; break }
    }
    if ($null -ne $found) {
        Add-Result 'INFO' ("{0} executable found: {1}" -f $entry.Name, $found)
    } else {
        Add-Result 'INFO' ("{0} executable not found in standard paths (policy still configured)" -f $entry.Name)
    }
    if ($script:SkipBrowserPolicies) {
        $cur = Get-RegDword -Path $entry.Key -Name 'HardwareAccelerationModeEnabled'
        if ($null -eq $cur) { $cur = '<unset>' }
        Add-Result 'SKIP' ("{0} policy skipped (-SkipBrowserPolicies); current HardwareAccelerationModeEnabled={1}" -f $entry.Name, $cur)
    } else {
        [void](Set-DwordRegSetting -Path $entry.Key -Name 'HardwareAccelerationModeEnabled' -Value 1 -Label ($entry.Name + ' policy'))
    }
}

Write-Host "[INFO] Optional per-shortcut flags (existing shortcuts are NOT modified):"
Write-Host "       msedge.exe --enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder"
Write-Host "       chrome.exe --enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder"
Write-Host "       If needed, create a separate shortcut and append flags after the executable path."

# --- 5. Display / GPU Settings ---
Write-Section "5. Display / GPU Settings (Adaptive Brightness and HAGS)"

$abGuid = 'fbd9aa66-9553-4097-ba44-ed6e9d65eab8'
$abPolicyKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Power\PowerSettings\' + $abGuid
$ab = Get-AdaptiveBrightnessState
if ($null -ne $ab.AC -or $null -ne $ab.DC) {
    if ($null -eq $ab.AC) { $acShow = '?' } else { $acShow = [string]$ab.AC }
    if ($null -eq $ab.DC) { $dcShow = '?' } else { $dcShow = [string]$ab.DC }
    if ($ab.AC -eq 1 -or $ab.DC -eq 1) {
        Add-Result 'OK' ("Adaptive Brightness power setting: AC={0} DC={1} (enabled)" -f $acShow, $dcShow)
    } else {
        Add-Result 'INFO' ("Adaptive Brightness power setting: AC={0} DC={1} (disabled; pass -EnableAdaptiveBrightness to enable)" -f $acShow, $dcShow)
    }
} else {
    Add-Result 'WARN' ("Adaptive Brightness power setting: unable to query GUID {0} (pass -EnableAdaptiveBrightness to set)" -f $abGuid)
}
$abPolAc = Get-RegDword -Path $abPolicyKey -Name 'ACSettingIndex'
$abPolDc = Get-RegDword -Path $abPolicyKey -Name 'DCSettingIndex'
if ($null -ne $abPolAc -or $null -ne $abPolDc) {
    Add-Result 'INFO' ("Adaptive Brightness policy override: ACSettingIndex={0} DCSettingIndex={1}" -f $abPolAc, $abPolDc)
}

if ($EnableAdaptiveBrightness) {
    if ($script:CheckOnly) {
        Add-Result 'SKIP' "Adaptive Brightness enable skipped (-CheckOnly)"
    } elseif (-not $script:IsAdmin) {
        Add-Result 'FAIL' "Adaptive Brightness enable requires Administrator"
    } else {
        try {
            $null = & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_VIDEO $abGuid 1 2>&1
            $rc1 = $LASTEXITCODE
            $null = & powercfg.exe /setdcvalueindex SCHEME_CURRENT SUB_VIDEO $abGuid 1 2>&1
            $rc2 = $LASTEXITCODE
            $null = & powercfg.exe /setactive SCHEME_CURRENT 2>&1
            $rc3 = $LASTEXITCODE
            if ($rc1 -eq 0 -and $rc2 -eq 0 -and $rc3 -eq 0) {
                Add-Result 'SET' "Adaptive Brightness enabled via powercfg (AC=1 DC=1); requires ALS sensor and may need reboot"
            } else {
                Add-Result 'FAIL' ("Adaptive Brightness enable failed (powercfg exit codes {0}/{1}/{2})" -f $rc1, $rc2, $rc3)
            }
        } catch {
            Add-Result 'FAIL' ("Adaptive Brightness enable failed: " + $_.Exception.Message)
        }
    }
}

$graphicsKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\GraphicsDrivers'
$hwSchMode = Get-RegDword -Path $graphicsKey -Name 'HwSchMode'
if ($null -eq $hwSchMode) {
    Add-Result 'INFO' "Hardware-accelerated GPU scheduling (HAGS): HwSchMode not set (default/off; pass -EnableHags to enable)"
} elseif ($hwSchMode -eq 2) {
    Add-Result 'OK' "Hardware-accelerated GPU scheduling (HAGS): HwSchMode=2 (enabled)"
} elseif ($hwSchMode -eq 1) {
    Add-Result 'INFO' "Hardware-accelerated GPU scheduling (HAGS): HwSchMode=1 (disabled; pass -EnableHags to enable)"
} else {
    Add-Result 'WARN' ("Hardware-accelerated GPU scheduling (HAGS): HwSchMode={0} (unexpected; 1=off, 2=on)" -f $hwSchMode)
}

if ($EnableHags) {
    if ($hwSchMode -eq 2) {
        Add-Result 'OK' "HAGS already enabled; no change"
    } elseif ($script:CheckOnly) {
        Add-Result 'SKIP' "HAGS enable skipped (-CheckOnly)"
    } elseif (-not $script:IsAdmin) {
        Add-Result 'FAIL' "HAGS enable requires Administrator"
    } else {
        try {
            if (-not (Test-RegistryPath -Path $graphicsKey)) {
                New-Item -Path $graphicsKey -Force -ErrorAction Stop | Out-Null
            }
            New-ItemProperty -Path $graphicsKey -Name 'HwSchMode' -Value 2 -PropertyType DWord -Force -ErrorAction Stop | Out-Null
            $afterHwSch = Get-RegDword -Path $graphicsKey -Name 'HwSchMode'
            if ($null -ne $afterHwSch -and $afterHwSch -eq 2) {
                Add-Result 'SET' "HAGS enabled: HwSchMode=2; reboot required (GPU driver must support HAGS)"
            } else {
                Add-Result 'FAIL' ("HAGS verification failed (HwSchMode={0})" -f $afterHwSch)
            }
        } catch {
            Add-Result 'FAIL' ("HAGS enable failed: " + $_.Exception.Message)
        }
    }
}

try {
    $vcs = @(Get-CimInstance Win32_VideoController -ErrorAction Stop)
    foreach ($vc in $vcs) {
        $gpuLine = "GPU: {0} | driver {1}" -f $vc.Name, $vc.DriverVersion
        if ($vc.CurrentHorizontalResolution -and $vc.CurrentVerticalResolution) {
            $gpuLine = $gpuLine + (" | mode {0}x{1}" -f $vc.CurrentHorizontalResolution, $vc.CurrentVerticalResolution)
            if ($vc.CurrentRefreshRate) {
                $gpuLine = $gpuLine + (" @{0}Hz" -f $vc.CurrentRefreshRate)
            }
        }
        Add-Result 'INFO' $gpuLine
    }
} catch {
    Add-Result 'WARN' ("GPU info query failed: " + $_.Exception.Message)
}

# --- 6. Diagnostics Summary ---
Write-Section "6. Diagnostics Summary"
Write-Host ("Counts: OK={0}  SET={1}  WARN={2}  FAIL={3}  INFO={4}  SKIP={5}" -f `
    $script:Counts['OK'], $script:Counts['SET'], $script:Counts['WARN'], `
    $script:Counts['FAIL'], $script:Counts['INFO'], $script:Counts['SKIP'])
if ($script:CheckOnly) {
    Write-Host "Mode: CHECK-ONLY (no system changes were written)."
} else {
    Write-Host "Mode: APPLY (Machine env vars and browser policies configured when elevated)."
}
Write-Host "Next steps:"
Write-Host "  - If any env vars were SET, sign out or reboot Windows, then launch Edge/Chrome fresh."
Write-Host "  - If browser policy keys were SET or repaired, fully exit and restart the browser."
Write-Host "  - Ensure WinQcomIris.sys + WinQcomIrisMft DLLs are installed and registered for HW decode."
Write-Host "  - Shortcut flags are optional and printed above; normal browser shortcuts were not changed."
if (-not $EnableAdaptiveBrightness) {
    Write-Host "  - Adaptive Brightness was only checked; pass -EnableAdaptiveBrightness to enable."
}
if (-not $EnableHags) {
    Write-Host "  - HAGS was only checked; pass -EnableHags to set HwSchMode=2 (reboot required)."
}

if ($script:Counts['FAIL'] -gt 0) {
    exit 1
}
exit 0