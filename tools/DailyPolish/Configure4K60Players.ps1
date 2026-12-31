#requires -Version 5.1
<#
.SYNOPSIS
    4K60 MPV / PotPlayer / Edge / Media Foundation player configurator,
    backup/restore manager and read-only readiness audit for OnePlus Pad Pro
    (OPD2404 / caihong / Adreno 750 / QcomIris / 144 Hz panel).

.DESCRIPTION
    Daily-driver media polish for Windows 11 ARM64 on OnePlus Pad Pro.
    Generates or updates an optimal mpv.conf at %APPDATA%\mpv\mpv.conf tuned
    for OnePlus Pad Pro hardware:
      - Adreno 750 D3D11 presentation: vo=gpu-next and gpu-api=d3d11
      - QcomIris hardware zero-copy decode: hwdec=d3d11va and hwdec-codecs=all
        (AV1, HEVC, VP9 and H264)
      - 144 Hz panel cadence: video-sync=display-resample, interpolation=yes
        and tscale=oversample
      - HDR and wide color: d3d11-output-csp=auto and tone-mapping=bt.2446a
      - 4K60 streaming cache: cache=yes, demuxer-max-bytes=256MiB,
        demuxer-max-back-bytes=128MiB and ytdl-format=bestvideo[height<=2160]+bestaudio/best

    -Apply also configures three groups of managed registry values (each one
    captured in the JSON backup BEFORE any write and verified by read-back):
      1. Windows Media Foundation preferred decoders (H.264, HEVC, VP9, AV1)
         for QcomIris MFT hardware decode priority, in all three HKLM views:
           SOFTWARE\Classes\MediaFoundation\Transforms\Preferred
           SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred
           SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred
         Value name = media subtype GUID, value data (REG_SZ):
           Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, <CLSID>
         Subtype GUIDs:
           H264 {34363248-0000-0010-8000-00AA00389B71}
           HEVC {43564548-0000-0010-8000-00AA00389B71}
           VP9  {30395056-0000-0010-8000-00AA00389B71}
           AV1  {31305641-0000-0010-8000-00AA00389B71}
         Win11 may protect Transforms\Preferred with a TrustedInstaller ACL;
         access-denied writes are reported as [DENIED] and left untouched
         without failing the rest of the apply.
      2. Edge GPU hardware decode policy:
           HKLM\SOFTWARE\Policies\Microsoft\Edge
             HardwareAccelerationModeEnabled = 1 (DWORD)
         Optional per-shortcut Edge GPU flags are printed as guidance only
         and never modify browser shortcuts or user profiles:
           --ignore-gpu-blocklist --enable-gpu-rasterization
           --enable-zero-copy
           --enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder
      3. PotPlayer 4K60 hardware decode settings (applied ONLY when
         HKCU\Software\Daum\PotPlayerMini64 already exists; the key is never
         created by this script):
           HKCU\Software\Daum\PotPlayerMini64\Settings
             IntDXVAUseMode = 1 (DWORD)
             IntDXVAVP9 = 1 (DWORD)
             IntDXVAMPEG4 = 1 (DWORD)
             IntDXVAFFmpeg = 1 (DWORD)
         Close PotPlayer before -Apply so it does not overwrite settings on
         exit; -Restore puts every original value back.

    READ-ONLY DIAGNOSTICS (-CheckOnly, and after -Apply):
      - mpv.conf status (OPTIMAL, MISSING or DRIFT) plus directive coverage
      - Windows Media Foundation preferred decoders for H.264 / HEVC / VP9 /
        AV1 across native + WOW64 views (PASS or WARN per codec)
      - QcomIris MFT registration: System32\WinQcomIrisMft.dll (ARM64),
        SysWOW64\WinQcomIrisMft_x86.dll (x86), COM CLSID InprocServer32,
        MediaFoundation decoder transform, MFTFlags and decoder category
      - Zero-copy environment variables audited read-only across Process,
        User and Machine scopes:
          ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE=1
          ADRENO_D3D11_VIDEO_ZC=1
          ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA=1
      - Edge GPU policy HardwareAccelerationModeEnabled
      - PotPlayer settings when present

    STRICT PROTECTION INVARIANTS:
      This script NEVER disables, stops, restarts or reconfigures any Windows
      service and NEVER touches DisplayEnhancementService. It NEVER reads or
      writes EnableRuntimeIfpc (the Adreno750 runtime IFPC gate) and never
      opens CurrentControlSet service keys. Assert-ProtectedInvariants throws
      if any registry target matches a forbidden name or service key path.

    BACKUP AND RESTORE:
      Any existing mpv.conf is captured byte-exact (base64 plus SHA-256) and
      every registry value touched by -Apply is captured (key existence,
      value existence, kind, value and binary base64) in the JSON backup
      before overwrite:
        C:\ProgramData\CaihongDailyPolish\4K60Players_backup.json
      The first-run original snapshots are preserved across repeated -Apply.
      -Restore writes back the exact original mpv.conf bytes (or removes the
      created mpv.conf and empty mpv folder when no original existed),
      restores every original registry value, and deletes values and keys
      that did not exist before Apply.

.PARAMETER CheckOnly
    Read-only audit. Reports mpv.conf status (OPTIMAL or DRIFT), directive
    coverage, Media Foundation preferred decoders, QcomIris MFT registration,
    PotPlayer settings and zero-copy environment and Edge policy audit
    results. Writes nothing. Exit 0 when mpv.conf is optimal AND all audit
    items pass, 1 otherwise.

.PARAMETER Apply
    Requires Administrator for HKLM updates. Captures and saves the JSON
    backup FIRST, writes the managed optimal mpv.conf, applies the managed
    registry targets idempotently with read-back verification, then runs the
    read-only zero-copy and Edge policy audit. Exit 0 when mpv.conf is applied
    and verified with no failed writes, 1 on failure.

.PARAMETER Restore
    Restores the original mpv.conf bytes from the backup JSON (or removes the
    generated file and empty mpv folder when no original existed) and
    restores every original registry value from the backup JSON. Exit 0 on
    success, 1 on failure.

.PARAMETER MpvConfigPath
    Optional override for the mpv config path. Default: %APPDATA%\mpv\mpv.conf

.PARAMETER BackupPath
    Optional override for the JSON backup path. Default:
    C:\ProgramData\CaihongDailyPolish\4K60Players_backup.json

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Configure4K60Players.ps1 -CheckOnly

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Configure4K60Players.ps1 -Apply

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Configure4K60Players.ps1 -Restore

.NOTES
    Version 1.1.0. Exit codes: 0 = success or compliant, 1 = drift or failure,
    2 = usage error. Pure ASCII, PowerShell 5.1 compatible, idempotent,
    reversible via JSON.
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Apply,
    [switch]$Restore,
    [string]$MpvConfigPath = '',
    [string]$BackupPath = 'C:\ProgramData\CaihongDailyPolish\4K60Players_backup.json'
)

$ErrorActionPreference = 'Stop'

$script:ToolName = 'Configure4K60Players.ps1'
$script:ToolVersion = '1.1.0'
$script:SchemaVersion = 2
$script:BackupPath = $BackupPath
$script:MpvConfigPath = $MpvConfigPath
if ([string]::IsNullOrWhiteSpace($script:MpvConfigPath)) {
    $roamingBase = $env:APPDATA
    if ([string]::IsNullOrWhiteSpace($roamingBase)) {
        $roamingBase = [Environment]::GetFolderPath('ApplicationData')
    }
    $script:MpvConfigPath = Join-Path -Path $roamingBase -ChildPath 'mpv\mpv.conf'
}

# Managed mpv.conf lines: Adreno 750 gpu-next D3D11 plus QcomIris zero-copy.
$script:MpvConfigLines = @(
    '# Caihong 4K60 mpv config - managed by Configure4K60Players.ps1 v1.1.0',
    '# Target: OnePlus Pad Pro (OPD2404 / caihong) - Adreno 750 + QcomIris zero-copy, 144 Hz panel',
    '# Video output: gpu-next on D3D11 with d3d11va zero-copy decode (AV1/HEVC/VP9/H264)',
    'vo=gpu-next',
    'gpu-api=d3d11',
    'hwdec=d3d11va',
    'hwdec-codecs=all',
    'video-sync=display-resample',
    'interpolation=yes',
    'tscale=oversample',
    'd3d11-output-csp=auto',
    'tone-mapping=bt.2446a',
    'cache=yes',
    'demuxer-max-bytes=256MiB',
    'demuxer-max-back-bytes=128MiB',
    'ytdl-format=bestvideo[height<=2160]+bestaudio/best'
)

# QcomIris Hardware Video Decoder MFT identity (matches QcomIris 2.6.9.5 INF).
$script:QcomIrisDecoderClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'
$script:QcomIrisDecoderFriendlyName = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder'
$script:QcomIrisDecoderTransformKey = 'SOFTWARE\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}'
$script:QcomIrisDecoderCategoryKey = 'SOFTWARE\Classes\MediaFoundation\Transforms\Categories\{D6C02D4B-6833-45B4-971A-05A4B04BAB91}\{7a85501d-3c14-4f90-b217-5348454e4701}'
$script:QcomIrisClsidNativeKey = 'SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32'
$script:QcomIrisClsidWow64Key = 'SOFTWARE\Classes\WOW6432Node\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32'

# Media Foundation preferred decoder subtype GUIDs (FOURCC + standard Base 0 GUID).
$script:PreferredDecoders = @(
    @{ Codec = 'H264'; SubtypeGuid = '{34363248-0000-0010-8000-00AA00389B71}'; Label = 'H.264' },
    @{ Codec = 'HEVC'; SubtypeGuid = '{43564548-0000-0010-8000-00AA00389B71}'; Label = 'HEVC' },
    @{ Codec = 'VP9'; SubtypeGuid = '{30395056-0000-0010-8000-00AA00389B71}'; Label = 'VP9' },
    @{ Codec = 'AV1'; SubtypeGuid = '{31305641-0000-0010-8000-00AA00389B71}'; Label = 'AV1' }
)

# Transforms\Preferred registry views: native ARM64 plus both WOW64 views.
$script:PreferredViews = @(
    @{ Name = 'native'; Key = 'SOFTWARE\Classes\MediaFoundation\Transforms\Preferred' },
    @{ Name = 'wow6432'; Key = 'SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred' },
    @{ Name = 'wow_sw'; Key = 'SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred' }
)

# Zero-copy environment variables audited read-only across Process, User, Machine.
$script:ZeroCopyEnvVars = @(
    @{ Name = 'ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE'; Expected = '1'; Purpose = 'Enable QcomIris D3D11VA zero-copy decode' },
    @{ Name = 'ADRENO_D3D11_VIDEO_ZC'; Expected = '1'; Purpose = 'Enable Adreno D3D11 zero-copy surfaces' },
    @{ Name = 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA'; Expected = '1'; Purpose = 'Enable AV1 DXVA hardware decode' }
)

# Edge GPU hardware-decode policy (also managed as a registry target below).
$script:EdgePolicyKey = 'SOFTWARE\Policies\Microsoft\Edge'
$script:EdgePolicyName = 'HardwareAccelerationModeEnabled'
$script:EdgePolicyExpected = 1

# PotPlayer 64-bit settings key (detected read-only; never created by this script).
$script:PotPlayerBaseKey = 'Software\Daum\PotPlayerMini64'
$script:PotPlayerSettingsKey = 'Software\Daum\PotPlayerMini64\Settings'

# Values this script must NEVER target or touch (protection invariants).
$script:ForbiddenTargetNames = @(
    'EnableRuntimeIfpc',
    'DisplayEnhancementService'
)

# 17 managed registry targets: 12 MF preferred decoder values (3 views x 4 codecs),
# 1 Edge GPU policy DWORD and 4 PotPlayer DXVA decode DWORDs.
$script:RegistryTargets = @(
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\MediaFoundation\Transforms\Preferred'; Name = '{34363248-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'H264 preferred decoder -> QcomIris MFT (native view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\MediaFoundation\Transforms\Preferred'; Name = '{43564548-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'HEVC preferred decoder -> QcomIris MFT (native view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\MediaFoundation\Transforms\Preferred'; Name = '{30395056-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'VP9 preferred decoder -> QcomIris MFT (native view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\MediaFoundation\Transforms\Preferred'; Name = '{31305641-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'AV1 preferred decoder -> QcomIris MFT (native view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred'; Name = '{34363248-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'H264 preferred decoder -> QcomIris MFT (WOW64 Classes view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred'; Name = '{43564548-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'HEVC preferred decoder -> QcomIris MFT (WOW64 Classes view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred'; Name = '{30395056-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'VP9 preferred decoder -> QcomIris MFT (WOW64 Classes view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred'; Name = '{31305641-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'AV1 preferred decoder -> QcomIris MFT (WOW64 Classes view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred'; Name = '{34363248-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'H264 preferred decoder -> QcomIris MFT (WOW6432Node SOFTWARE view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred'; Name = '{43564548-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'HEVC preferred decoder -> QcomIris MFT (WOW6432Node SOFTWARE view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred'; Name = '{30395056-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'VP9 preferred decoder -> QcomIris MFT (WOW6432Node SOFTWARE view)' },
    @{ Group = 'MfPreferred'; Hive = 'HKLM'; Key = 'SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred'; Name = '{31305641-0000-0010-8000-00AA00389B71}'; Kind = 'String'; Value = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, {7A85501D-3C14-4F90-B217-5348454E4701}'; Purpose = 'AV1 preferred decoder -> QcomIris MFT (WOW6432Node SOFTWARE view)' },
    @{ Group = 'EdgePolicy'; Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Edge'; Name = 'HardwareAccelerationModeEnabled'; Kind = 'DWord'; Value = 1; Purpose = 'Enable Edge GPU hardware acceleration and hardware video decode' },
    @{ Group = 'PotPlayer'; Hive = 'HKCU'; Key = 'Software\Daum\PotPlayerMini64\Settings'; Name = 'IntDXVAUseMode'; Kind = 'DWord'; Value = 1; Purpose = 'PotPlayer built-in DXVA hardware decode enabled' },
    @{ Group = 'PotPlayer'; Hive = 'HKCU'; Key = 'Software\Daum\PotPlayerMini64\Settings'; Name = 'IntDXVAVP9'; Kind = 'DWord'; Value = 1; Purpose = 'PotPlayer VP9 DXVA hardware decode enabled' },
    @{ Group = 'PotPlayer'; Hive = 'HKCU'; Key = 'Software\Daum\PotPlayerMini64\Settings'; Name = 'IntDXVAMPEG4'; Kind = 'DWord'; Value = 1; Purpose = 'PotPlayer HEVC/MPEG4 DXVA hardware decode enabled' },
    @{ Group = 'PotPlayer'; Hive = 'HKCU'; Key = 'Software\Daum\PotPlayerMini64\Settings'; Name = 'IntDXVAFFmpeg'; Kind = 'DWord'; Value = 1; Purpose = 'PotPlayer FFmpeg DXVA hardware decode enabled' }
)

function Show-Usage {
    Write-Host ('Usage: ' + $script:ToolName + ' -CheckOnly | -Apply | -Restore [-MpvConfigPath <path>] [-BackupPath <json>]')
    Write-Host '  -CheckOnly  Read-only audit of mpv.conf, MF preferred decoders, QcomIris MFT, PotPlayer and Edge GPU policy.'
    Write-Host '  -Apply      Backup existing mpv.conf and registry values first, then apply and verify the optimal 4K60 config.'
    Write-Host '  -Restore    Restore original mpv.conf bytes and registry values (or remove generated file) from the JSON backup.'
}

function Test-IsAdministrator {
    try {
        $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object System.Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Test-AccessDeniedException {
    param($ErrorRecord)
    if ($null -eq $ErrorRecord) { return $false }
    $ex = $ErrorRecord.Exception
    while ($null -ne $ex) {
        if ($ex -is [System.UnauthorizedAccessException]) { return $true }
        if ($ex -is [System.Security.SecurityException]) { return $true }
        $ex = $ex.InnerException
    }
    return $false
}

function Assert-ProtectedInvariants {
    foreach ($required in @('EnableRuntimeIfpc', 'DisplayEnhancementService')) {
        $found = $false
        foreach ($forbidden in $script:ForbiddenTargetNames) {
            if ([string]::Equals([string]$forbidden, [string]$required, [System.StringComparison]::OrdinalIgnoreCase)) {
                $found = $true
                break
            }
        }
        if (-not $found) {
            throw ('Forbidden target guard list is missing: ' + [string]$required)
        }
    }
    foreach ($target in $script:RegistryTargets) {
        $tHive = [string]$target.Hive
        $tKey = [string]$target.Key
        $tName = [string]$target.Name
        if (($tHive -ne 'HKLM') -and ($tHive -ne 'HKCU')) {
            throw ('Refusing unsupported registry hive: ' + $tHive)
        }
        foreach ($forbidden in $script:ForbiddenTargetNames) {
            if ([string]::Equals($tName, [string]$forbidden, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw ('Refusing to modify forbidden registry value: ' + $tName)
            }
            if ($tKey.IndexOf([string]$forbidden, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) {
                throw ('Refusing to modify forbidden registry key: ' + $tKey)
            }
        }
        if ($tKey.IndexOf('CurrentControlSet', [System.StringComparison]::OrdinalIgnoreCase) -ge 0) {
            throw ('Refusing to modify a service control registry key: ' + $tKey)
        }
        if ($tKey.IndexOf('\Services\', [System.StringComparison]::OrdinalIgnoreCase) -ge 0) {
            throw ('Refusing to modify a services registry key: ' + $tKey)
        }
    }
    return $script:RegistryTargets.Count
}

function Write-Utf8NoBomFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [string]$Text = ''
    )
    $parent = Split-Path -Path $Path -Parent
    if (-not [string]::IsNullOrEmpty($parent)) {
        if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
            New-Item -ItemType Directory -Path $parent -Force | Out-Null
        }
    }
    $utf8 = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
    $tempPath = $Path + '.tmp'
    [System.IO.File]::WriteAllText($tempPath, $Text, $utf8)
    [System.IO.File]::Copy($tempPath, $Path, $true)
    if (Test-Path -LiteralPath $tempPath -PathType Leaf) {
        [System.IO.File]::Delete($tempPath)
    }
}

function Get-Utf8TextFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    $utf8 = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
    return [System.IO.File]::ReadAllText($Path, $utf8)
}

function Get-BytesSha256 {
    param(
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][byte[]]$Bytes
    )
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $hash = $sha.ComputeHash($Bytes)
        return ([System.BitConverter]::ToString($hash).Replace('-', '').ToLowerInvariant())
    } finally {
        $sha.Dispose()
    }
}

function Get-MpvGeneratedContent {
    return (($script:MpvConfigLines -join "`r`n") + "`r`n")
}

function Get-MpvRequiredDirectives {
    $map = [ordered]@{}
    foreach ($line in $script:MpvConfigLines) {
        $trim = ([string]$line).Trim()
        if ($trim.Length -eq 0) { continue }
        if ($trim.StartsWith('#')) { continue }
        $eq = $trim.IndexOf('=')
        if ($eq -lt 1) { continue }
        $key = $trim.Substring(0, $eq).Trim().ToLowerInvariant()
        $val = $trim.Substring($eq + 1).Trim()
        if (-not $map.Contains($key)) {
            $map[$key] = $val
        }
    }
    return $map
}

function Get-MpvConfigSnapshot {
    param([Parameter(Mandatory = $true)][string]$Path)
    $existed = Test-Path -LiteralPath $Path -PathType Leaf
    $parent = Split-Path -Path $Path -Parent
    $dirExisted = $false
    if (-not [string]::IsNullOrEmpty($parent)) {
        $dirExisted = Test-Path -LiteralPath $parent -PathType Container
    }
    $snapshot = [ordered]@{
        Path = $Path
        Existed = $false
        DirectoryExisted = $dirExisted
        OriginalBase64 = ''
        OriginalSha256 = ''
        OriginalLength = 0
    }
    if ($existed) {
        $bytes = [System.IO.File]::ReadAllBytes($Path)
        $snapshot.Existed = $true
        $snapshot.OriginalBase64 = [Convert]::ToBase64String($bytes)
        $snapshot.OriginalSha256 = Get-BytesSha256 -Bytes $bytes
        $snapshot.OriginalLength = $bytes.Length
    }
    return $snapshot
}

function New-EmptyPlayerBackup {
    $now = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    return [ordered]@{
        SchemaVersion = $script:SchemaVersion
        Tool = $script:ToolName
        ToolVersion = $script:ToolVersion
        CreatedUtc = $now
        UpdatedUtc = $now
        ComputerName = $env:COMPUTERNAME
        BackupPath = $script:BackupPath
        MpvConfig = $null
        RegistryValues = @()
        GeneratedSha256 = ''
    }
}

function Read-PlayerBackupFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    $text = Get-Utf8TextFile -Path $Path
    if ([string]::IsNullOrWhiteSpace($text)) {
        throw ('Existing backup file is empty; refusing to continue: ' + $Path)
    }
    $loaded = $null
    try {
        $loaded = ConvertFrom-Json -InputObject $text
    } catch {
        throw ('Existing backup file is not valid JSON; refusing to overwrite: ' + $Path + ' (' + $_.Exception.Message + ')')
    }
    if ($null -eq $loaded) {
        throw ('Existing backup file parsed to null; refusing to continue: ' + $Path)
    }
    return $loaded
}

function Save-PlayerBackup {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)]$Backup
    )
    $json = ConvertTo-Json -InputObject $Backup -Depth 12
    Write-Utf8NoBomFile -Path $Path -Text ($json + "`r`n")
}

function Write-MpvConfigFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    $parent = Split-Path -Path $Path -Parent
    if (-not [string]::IsNullOrEmpty($parent)) {
        if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
            New-Item -ItemType Directory -Path $parent -Force | Out-Null
        }
    }
    $content = Get-MpvGeneratedContent
    Write-Utf8NoBomFile -Path $Path -Text $content
    $actual = Get-Utf8TextFile -Path $Path
    if (-not [string]::Equals($actual, $content, [System.StringComparison]::Ordinal)) {
        throw ('mpv.conf read-back verification failed: ' + $Path)
    }
    return 'WrittenAndVerified'
}

function Restore-MpvConfigFromBackup {
    param([Parameter(Mandatory = $true)]$Backup)
    if ($null -eq $Backup.MpvConfig) {
        throw 'Backup JSON does not contain an MpvConfig section.'
    }
    $entry = $Backup.MpvConfig
    $targetPath = [string]$entry.Path
    if ([string]::IsNullOrWhiteSpace($targetPath)) {
        throw 'Backup MpvConfig section is missing Path.'
    }
    if ([bool]$entry.Existed) {
        $parent = Split-Path -Path $targetPath -Parent
        if (-not [string]::IsNullOrEmpty($parent)) {
            if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
                New-Item -ItemType Directory -Path $parent -Force | Out-Null
            }
        }
        $base64 = [string]$entry.OriginalBase64
        $bytes = [byte[]]@()
        if (-not [string]::IsNullOrEmpty($base64)) {
            $bytes = [Convert]::FromBase64String($base64)
        }
        [System.IO.File]::WriteAllBytes($targetPath, $bytes)
        $restoredSha = Get-BytesSha256 -Bytes $bytes
        $expectedSha = ([string]$entry.OriginalSha256).ToLowerInvariant()
        if (-not [string]::Equals($restoredSha, $expectedSha, [System.StringComparison]::OrdinalIgnoreCase)) {
            throw ('Restored mpv.conf SHA-256 mismatch for ' + $targetPath)
        }
        $onDisk = [System.IO.File]::ReadAllBytes($targetPath)
        $onDiskSha = Get-BytesSha256 -Bytes $onDisk
        if (-not [string]::Equals($onDiskSha, $expectedSha, [System.StringComparison]::OrdinalIgnoreCase)) {
            throw ('On-disk mpv.conf SHA-256 mismatch after restore for ' + $targetPath)
        }
        return 'RestoredOriginalBytes'
    }
    if (Test-Path -LiteralPath $targetPath -PathType Leaf) {
        Remove-Item -LiteralPath $targetPath -Force
    }
    if (-not [bool]$entry.DirectoryExisted) {
        $parent = Split-Path -Path $targetPath -Parent
        if (-not [string]::IsNullOrEmpty($parent)) {
            if (Test-Path -LiteralPath $parent -PathType Container) {
                $remaining = @(Get-ChildItem -LiteralPath $parent -Force)
                if ($remaining.Count -eq 0) {
                    Remove-Item -LiteralPath $parent -Force
                }
            }
        }
    }
    return 'RemovedCreatedFile'
}

function Get-RegistryHiveRoot {
    param([Parameter(Mandatory = $true)][string]$Hive)
    switch ($Hive.ToUpperInvariant()) {
        'HKLM' { return [Microsoft.Win32.Registry]::LocalMachine }
        'HKCU' { return [Microsoft.Win32.Registry]::CurrentUser }
        default { throw ('Unsupported registry hive: ' + $Hive) }
    }
}

function Get-RegistryValueSnapshot {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key,
        [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Name
    )
    $root = Get-RegistryHiveRoot -Hive $Hive
    $sub = $null
    $keyExisted = $false
    $existed = $false
    $kindName = 'None'
    $value = $null
    $valueBase64 = $null
    try {
        $sub = $root.OpenSubKey($Key, $false)
        if ($null -ne $sub) {
            $keyExisted = $true
            foreach ($candidate in @($sub.GetValueNames())) {
                if ([string]::Equals([string]$candidate, $Name, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $existed = $true
                    $valueName = [string]$candidate
                    $raw = $sub.GetValue($valueName, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                    $kind = $sub.GetValueKind($valueName)
                    $kindName = [string]$kind
                    if ($kind -eq [Microsoft.Win32.RegistryValueKind]::Binary) {
                        if ($null -ne $raw) {
                            $valueBase64 = [Convert]::ToBase64String([byte[]]$raw)
                        } else {
                            $valueBase64 = ''
                        }
                    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::MultiString) {
                        $value = @([string[]]$raw)
                    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
                        $value = [int]$raw
                    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
                        $value = [long]$raw
                    } else {
                        $value = [string]$raw
                    }
                    break
                }
            }
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return [ordered]@{
        Hive = $Hive
        Key = $Key
        Name = $Name
        KeyExisted = $keyExisted
        Existed = $existed
        Kind = $kindName
        Value = $value
        ValueBase64 = $valueBase64
    }
}

function Get-RegistryDwordValue {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key,
        [Parameter(Mandatory = $true)][string]$Name
    )
    $root = $null
    switch ($Hive.ToUpperInvariant()) {
        'HKLM' { $root = [Microsoft.Win32.Registry]::LocalMachine }
        'HKCU' { $root = [Microsoft.Win32.Registry]::CurrentUser }
        default { throw ('Unsupported registry hive: ' + $Hive) }
    }
    $sub = $null
    $result = [ordered]@{ Existed = $false; Value = $null; Kind = 'None' }
    try {
        $sub = $root.OpenSubKey($Key, $false)
        if ($null -ne $sub) {
            foreach ($candidate in @($sub.GetValueNames())) {
                if ([string]::Equals([string]$candidate, $Name, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $valueName = [string]$candidate
                    $kind = $sub.GetValueKind($valueName)
                    $raw = $sub.GetValue($valueName, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                    $result.Existed = $true
                    $result.Kind = [string]$kind
                    if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
                        $result.Value = [int]$raw
                    } else {
                        $result.Value = [string]$raw
                    }
                    break
                }
            }
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return $result
}

function Get-RegistryDefaultString {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key
    )
    $snap = Get-RegistryValueSnapshot -Hive $Hive -Key $Key -Name ''
    if (-not [bool]$snap.Existed) { return '' }
    return [string]$snap.Value
}

function ConvertTo-RegistryValueKind {
    param([Parameter(Mandatory = $true)][string]$KindName)
    switch ($KindName) {
        'String'       { return [Microsoft.Win32.RegistryValueKind]::String }
        'ExpandString' { return [Microsoft.Win32.RegistryValueKind]::ExpandString }
        'Binary'       { return [Microsoft.Win32.RegistryValueKind]::Binary }
        'DWord'        { return [Microsoft.Win32.RegistryValueKind]::DWord }
        'MultiString'  { return [Microsoft.Win32.RegistryValueKind]::MultiString }
        'QWord'        { return [Microsoft.Win32.RegistryValueKind]::QWord }
        default        { throw ('Unsupported registry value kind in backup: ' + $KindName) }
    }
}

function Test-RegistryTargetCompliant {
    param([Parameter(Mandatory = $true)]$Target)
    $snap = Get-RegistryValueSnapshot -Hive ([string]$Target.Hive) -Key ([string]$Target.Key) -Name ([string]$Target.Name)
    if (-not [bool]$snap.Existed) { return $false }
    if ([string]$snap.Kind -ne [string]$Target.Kind) { return $false }
    if ([string]$Target.Kind -eq 'DWord') {
        return ([int]$snap.Value -eq [int]$Target.Value)
    }
    return ([string]::Equals([string]$snap.Value, [string]$Target.Value, [System.StringComparison]::Ordinal))
}

function Set-RegistryTargetValue {
    param([Parameter(Mandatory = $true)]$Target)
    $root = Get-RegistryHiveRoot -Hive ([string]$Target.Hive)
    $sub = $null
    try {
        $sub = $root.CreateSubKey([string]$Target.Key)
        if ($null -eq $sub) {
            throw ('Unable to create or open registry key: ' + [string]$Target.Key)
        }
        if ([string]$Target.Kind -eq 'DWord') {
            $sub.SetValue([string]$Target.Name, [int]$Target.Value, [Microsoft.Win32.RegistryValueKind]::DWord)
        } else {
            $sub.SetValue([string]$Target.Name, [string]$Target.Value, [Microsoft.Win32.RegistryValueKind]::String)
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
}

function Remove-RegistryValueIfPresent {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key,
        [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Name
    )
    $root = Get-RegistryHiveRoot -Hive $Hive
    $sub = $null
    try {
        $sub = $root.OpenSubKey($Key, $true)
        if ($null -ne $sub) {
            foreach ($candidate in @($sub.GetValueNames())) {
                if ([string]::Equals([string]$candidate, $Name, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $sub.DeleteValue([string]$candidate, $false)
                    break
                }
            }
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
}

function Merge-RegistryBackupEntries {
    param($Existing, $Captured)
    $result = New-Object System.Collections.ArrayList
    $seen = @{}
    foreach ($entry in @($Existing)) {
        if ($null -eq $entry) { continue }
        $marker = ([string]$entry.Hive + '|' + [string]$entry.Key + '|' + [string]$entry.Name).ToLowerInvariant()
        if (-not $seen.ContainsKey($marker)) {
            $seen[$marker] = $true
            [void]$result.Add($entry)
        }
    }
    foreach ($entry in @($Captured)) {
        if ($null -eq $entry) { continue }
        $marker = ([string]$entry.Hive + '|' + [string]$entry.Key + '|' + [string]$entry.Name).ToLowerInvariant()
        if (-not $seen.ContainsKey($marker)) {
            $seen[$marker] = $true
            [void]$result.Add($entry)
        }
    }
    return @($result.ToArray())
}

function Restore-RegistryBackupEntry {
    param([Parameter(Mandatory = $true)]$Entry)
    $hive = [string]$Entry.Hive
    $key = [string]$Entry.Key
    $name = [string]$Entry.Name
    $existed = [bool]$Entry.Existed
    if (-not $existed) {
        $current = Get-RegistryValueSnapshot -Hive $hive -Key $key -Name $name
        if (-not [bool]$current.Existed) { return 'AlreadyAbsent' }
        Remove-RegistryValueIfPresent -Hive $hive -Key $key -Name $name
        return 'RemovedValue'
    }
    $kind = ConvertTo-RegistryValueKind -KindName ([string]$Entry.Kind)
    if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
        $current = Get-RegistryValueSnapshot -Hive $hive -Key $key -Name $name
        if ([bool]$current.Existed -and ([string]$current.Kind -eq 'DWord') -and ([int]$current.Value -eq [int]$Entry.Value)) {
            return 'AlreadyOriginal'
        }
    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::String) {
        $current = Get-RegistryValueSnapshot -Hive $hive -Key $key -Name $name
        if ([bool]$current.Existed -and ([string]$current.Kind -eq 'String') -and [string]::Equals([string]$current.Value, [string]$Entry.Value, [System.StringComparison]::Ordinal)) {
            return 'AlreadyOriginal'
        }
    }
    $value = $null
    if ($kind -eq [Microsoft.Win32.RegistryValueKind]::Binary) {
        $base64 = [string]$Entry.ValueBase64
        if ([string]::IsNullOrEmpty($base64)) {
            $value = [byte[]]@()
        } else {
            $value = [Convert]::FromBase64String($base64)
        }
    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
        $value = [int]$Entry.Value
    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
        $value = [long]$Entry.Value
    } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::MultiString) {
        $value = [string[]]@($Entry.Value)
    } else {
        $value = [string]$Entry.Value
    }
    $root = Get-RegistryHiveRoot -Hive $hive
    $sub = $null
    try {
        $sub = $root.CreateSubKey($key)
        if ($null -eq $sub) {
            throw ('Unable to open registry key for restore: ' + $key)
        }
        $sub.SetValue($name, $value, $kind)
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return 'RestoredValue'
}

function Remove-CreatedEmptyRegistryKeys {
    param($Entries)
    $created = New-Object System.Collections.ArrayList
    $seenKeys = @{}
    foreach ($entry in @($Entries)) {
        if ($null -eq $entry) { continue }
        if (-not [bool]$entry.KeyExisted) {
            $marker = ([string]$entry.Hive + '|' + [string]$entry.Key).ToLowerInvariant()
            if (-not $seenKeys.ContainsKey($marker)) {
                $seenKeys[$marker] = $true
                [void]$created.Add($entry)
            }
        }
    }
    $sorted = @($created | Sort-Object -Property @{ Expression = { ([string]$_.Key).Length }; Descending = $true })
    $removed = 0
    foreach ($entry in $sorted) {
        $root = Get-RegistryHiveRoot -Hive ([string]$entry.Hive)
        $keyPath = [string]$entry.Key
        try {
            $sub = $root.OpenSubKey($keyPath, $false)
            if ($null -ne $sub) {
                $valueCount = @($sub.GetValueNames()).Count
                $subKeyCount = @($sub.GetSubKeyNames()).Count
                $sub.Close()
                if ($valueCount -eq 0 -and $subKeyCount -eq 0) {
                    $root.DeleteSubKey($keyPath, $false)
                    $removed++
                }
            }
        } catch {
            Write-Host ('[WARN] Could not remove created registry key ' + [string]$entry.Hive + '\' + $keyPath + ': ' + $_.Exception.Message) -ForegroundColor Yellow
        }
    }
    return $removed
}

function Test-PotPlayerInstalled {
    $snap = Get-RegistryValueSnapshot -Hive 'HKCU' -Key $script:PotPlayerBaseKey -Name 'IntDXVAUseMode'
    return [bool]$snap.KeyExisted
}

function Get-PeMachine {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return 'Missing' }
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
        if ($machine -eq 0xAA64) { return 'ARM64' }
        if ($machine -eq 0x014C) { return 'x86' }
        if ($machine -eq 0x8664) { return 'x64' }
        if ($machine -eq 0x01C4) { return 'ARMNT' }
        return ('0x' + $machine.ToString('X4'))
    } catch {
        return ('Error: ' + $_.Exception.Message)
    } finally {
        if ($null -ne $br) { $br.Close() }
        elseif ($null -ne $fs) { $fs.Close() }
    }
}

function Show-MfPreferredAudit {
    Write-Host ''
    Write-Host '--- Windows Media Foundation preferred decoders (H.264 / HEVC / VP9 / AV1, read-only) ---'
    $issues = 0
    $clsidBare = ([string]$script:QcomIrisDecoderClsid).Trim('{', '}').ToLowerInvariant()
    $friendlyLower = ([string]$script:QcomIrisDecoderFriendlyName).ToLowerInvariant()
    foreach ($codec in $script:PreferredDecoders) {
        $codecName = [string]$codec.Codec
        $guid = [string]$codec.SubtypeGuid
        $viewParts = New-Object System.Collections.ArrayList
        $allOk = $true
        foreach ($view in $script:PreferredViews) {
            $viewName = [string]$view.Name
            $snap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key ([string]$view.Key) -Name $guid
            $ok = $false
            $state = 'MISSING'
            if ([bool]$snap.Existed) {
                if ([string]$snap.Kind -eq 'String') {
                    $valLower = ([string]$snap.Value).ToLowerInvariant()
                    if (($valLower.IndexOf($clsidBare) -ge 0) -and ($valLower.IndexOf($friendlyLower) -ge 0)) {
                        $ok = $true
                        $state = 'PASS'
                    } else {
                        $state = 'MISMATCH'
                    }
                } else {
                    $state = ('KIND=' + [string]$snap.Kind)
                }
            }
            if (-not $ok) { $allOk = $false }
            [void]$viewParts.Add($viewName + '=' + $state)
        }
        if ($allOk) {
            Write-Host ('[PASS] [MF-PREF] ' + $codecName + ' ' + $guid + ' -> QcomIris MFT (' + (@($viewParts.ToArray()) -join ', ') + ')') -ForegroundColor Green
        } else {
            $issues++
            Write-Host ('[WARN] [MF-PREF] ' + $codecName + ' ' + $guid + ' expected QcomIris decoder MFT (' + (@($viewParts.ToArray()) -join ', ') + ')') -ForegroundColor Yellow
            Write-Host ('       Hint: Run -Apply to write Transforms\Preferred value: ' + [string]$script:QcomIrisDecoderFriendlyName + ', ' + [string]$script:QcomIrisDecoderClsid)
        }
    }
    return $issues
}

function Show-MfRegistrationAudit {
    Write-Host ''
    Write-Host '--- QcomIris Media Foundation MFT registration (read-only) ---'
    $issues = 0
    $sys32 = Join-Path $env:SystemRoot 'System32'
    $sysWow = Join-Path $env:SystemRoot 'SysWOW64'
    $nativeDll = Join-Path $sys32 'WinQcomIrisMft.dll'
    $x86Dll = Join-Path $sysWow 'WinQcomIrisMft_x86.dll'
    $nativeArch = Get-PeMachine -Path $nativeDll
    if ($nativeArch -eq 'ARM64') {
        Write-Host ('[PASS] [MFT] ARM64 DLL: ' + $nativeDll + ' (arch=ARM64)') -ForegroundColor Green
    } else {
        $issues++
        Write-Host ('[WARN] [MFT] ARM64 DLL missing or wrong arch: ' + $nativeDll + ' (arch=' + $nativeArch + ', expected ARM64)') -ForegroundColor Yellow
        Write-Host '       Hint: Install the QcomIris 2.6.9.5 driver package (copies WinQcomIrisMft.dll to System32).'
    }
    $x86Arch = Get-PeMachine -Path $x86Dll
    if ($x86Arch -eq 'x86') {
        Write-Host ('[PASS] [MFT] WOW64 DLL: ' + $x86Dll + ' (arch=x86)') -ForegroundColor Green
    } else {
        $issues++
        Write-Host ('[WARN] [MFT] WOW64 DLL missing or wrong arch: ' + $x86Dll + ' (arch=' + $x86Arch + ', expected x86)') -ForegroundColor Yellow
        Write-Host '       Hint: Install the QcomIris 2.6.9.5 driver package (copies WinQcomIrisMft_x86.dll to SysWOW64).'
    }
    $nativeServer = (Get-RegistryDefaultString -Hive 'HKLM' -Key $script:QcomIrisClsidNativeKey).Trim('"')
    $nativeLeaf = ''
    if (-not [string]::IsNullOrWhiteSpace($nativeServer)) {
        $nativeLeaf = [System.IO.Path]::GetFileName($nativeServer.Replace('/', '\'))
    }
    $nativeThread = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:QcomIrisClsidNativeKey -Name 'ThreadingModel'
    $nativeThreadOk = [bool]$nativeThread.Existed -and [string]::Equals([string]$nativeThread.Value, 'Both', [System.StringComparison]::OrdinalIgnoreCase)
    if (($nativeLeaf -ieq 'WinQcomIrisMft.dll') -and $nativeThreadOk) {
        Write-Host ('[PASS] [MFT] Native COM CLSID InprocServer32 -> ' + $nativeServer + ' (ThreadingModel=Both)') -ForegroundColor Green
    } else {
        $issues++
        $srvText = 'missing'
        if (-not [string]::IsNullOrWhiteSpace($nativeServer)) { $srvText = $nativeServer }
        Write-Host ('[WARN] [MFT] Native COM CLSID InprocServer32=' + $srvText + ' ThreadingModel=' + [string]$nativeThread.Value + ' (expected WinQcomIrisMft.dll, Both)') -ForegroundColor Yellow
        Write-Host '       Hint: Re-register with: regsvr32.exe /s C:\Windows\System32\WinQcomIrisMft.dll'
    }
    $wowServer = (Get-RegistryDefaultString -Hive 'HKLM' -Key $script:QcomIrisClsidWow64Key).Trim('"')
    $wowLeaf = ''
    if (-not [string]::IsNullOrWhiteSpace($wowServer)) {
        $wowLeaf = [System.IO.Path]::GetFileName($wowServer.Replace('/', '\'))
    }
    if ($wowLeaf -ieq 'WinQcomIrisMft_x86.dll') {
        Write-Host ('[PASS] [MFT] WOW64 COM CLSID InprocServer32 -> ' + $wowServer) -ForegroundColor Green
    } else {
        $issues++
        $srvText = 'missing'
        if (-not [string]::IsNullOrWhiteSpace($wowServer)) { $srvText = $wowServer }
        Write-Host ('[WARN] [MFT] WOW64 COM CLSID InprocServer32=' + $srvText + ' (expected WinQcomIrisMft_x86.dll)') -ForegroundColor Yellow
        Write-Host '       Hint: Re-register with: C:\Windows\SysWOW64\regsvr32.exe /s C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll'
    }
    $trFriendly = Get-RegistryDefaultString -Hive 'HKLM' -Key $script:QcomIrisDecoderTransformKey
    $trFlags = Get-RegistryDwordValue -Hive 'HKLM' -Key $script:QcomIrisDecoderTransformKey -Name 'MFTFlags'
    $trFlagsOk = [bool]$trFlags.Existed -and ([string]$trFlags.Kind -eq 'DWord') -and ([int]$trFlags.Value -eq 1)
    if ((-not [string]::IsNullOrWhiteSpace($trFriendly)) -and $trFlagsOk) {
        Write-Host ('[PASS] [MFT] Decoder transform registered: ' + $trFriendly + ' (MFTFlags=1)') -ForegroundColor Green
    } else {
        $issues++
        Write-Host ('[WARN] [MFT] Decoder transform registry incomplete (FriendlyName=' + $trFriendly + ', MFTFlags=' + [string]$trFlags.Value + ', expected MFTFlags=1)') -ForegroundColor Yellow
        Write-Host '       Hint: Reinstall the QcomIris 2.6.9.5 driver so WinQcomIrisMft registers its Transforms CLSID.'
    }
    $catSnap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:QcomIrisDecoderCategoryKey -Name 'MFTFlags'
    if ([bool]$catSnap.KeyExisted) {
        Write-Host '[PASS] [MFT] Decoder category {D6C02D4B-...} contains QcomIris CLSID' -ForegroundColor Green
    } else {
        $issues++
        Write-Host '[WARN] [MFT] Decoder category {D6C02D4B-...} registration missing' -ForegroundColor Yellow
        Write-Host '       Hint: Reinstall the QcomIris 2.6.9.5 driver package.'
    }
    return $issues
}

function Show-PotPlayerAudit {
    Write-Host ''
    Write-Host '--- PotPlayer 4K60 hardware decode settings (read-only) ---'
    if (-not (Test-PotPlayerInstalled)) {
        Write-Host '[SKIP] [POTPLAYER] HKCU\Software\Daum\PotPlayerMini64 key not found; PotPlayer settings untouched.'
        return 0
    }
    $issues = 0
    foreach ($target in $script:RegistryTargets) {
        if ([string]$target.Group -ne 'PotPlayer') { continue }
        $lineName = ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
        if (Test-RegistryTargetCompliant -Target $target) {
            Write-Host ('[PASS] [POTPLAYER] ' + $lineName + ' = ' + [string]$target.Value) -ForegroundColor Green
        } else {
            $issues++
            $snap = Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name)
            $curText = 'MISSING'
            if ([bool]$snap.Existed) { $curText = ([string]$snap.Value + ' (' + [string]$snap.Kind + ')') }
            Write-Host ('[WARN] [POTPLAYER] ' + $lineName + ' expected ' + [string]$target.Value + ' current ' + $curText) -ForegroundColor Yellow
            Write-Host '       Hint: Run -Apply (close PotPlayer first so it does not overwrite settings on exit).'
        }
    }
    return $issues
}

function Get-ZeroCopyAudit {
    $results = New-Object System.Collections.ArrayList
    foreach ($envTarget in $script:ZeroCopyEnvVars) {
        $envName = [string]$envTarget.Name
        $expected = [string]$envTarget.Expected
        $processVal = [Environment]::GetEnvironmentVariable($envName, 'Process')
        $userVal = [Environment]::GetEnvironmentVariable($envName, 'User')
        $machineVal = [Environment]::GetEnvironmentVariable($envName, 'Machine')
        $effective = ''
        $source = 'Missing'
        if (-not [string]::IsNullOrEmpty($processVal)) {
            $effective = [string]$processVal
            $source = 'Process'
        } elseif (-not [string]::IsNullOrEmpty($userVal)) {
            $effective = [string]$userVal
            $source = 'User'
        } elseif (-not [string]::IsNullOrEmpty($machineVal)) {
            $effective = [string]$machineVal
            $source = 'Machine'
        }
        $isOk = [string]::Equals($effective, $expected, [System.StringComparison]::OrdinalIgnoreCase)
        $hint = 'Set environment variable ' + $envName + '=' + $expected + ' in User or Machine scope for QcomIris D3D11VA zero-copy.'
        [void]$results.Add([ordered]@{
            Kind = 'EnvironmentVariable'
            Name = $envName
            Expected = $expected
            Effective = $effective
            Source = $source
            Process = [string]$processVal
            User = [string]$userVal
            Machine = [string]$machineVal
            Ok = $isOk
            Hint = $hint
        })
    }
    $edge = Get-RegistryDwordValue -Hive 'HKLM' -Key $script:EdgePolicyKey -Name $script:EdgePolicyName
    $edgeEffective = ''
    if ([bool]$edge.Existed) { $edgeEffective = [string]$edge.Value }
    $edgeExpected = [string]$script:EdgePolicyExpected
    $edgeOk = $false
    if ([bool]$edge.Existed) {
        if (([string]$edge.Kind -eq 'DWord') -and ([int]$edge.Value -eq [int]$script:EdgePolicyExpected)) {
            $edgeOk = $true
        }
    }
    $edgeName = 'HKLM\' + $script:EdgePolicyKey + '\' + $script:EdgePolicyName
    $edgeHint = 'Run -Apply (or set HKLM\SOFTWARE\Policies\Microsoft\Edge HardwareAccelerationModeEnabled REG_DWORD=1) for Edge GPU hardware decode.'
    [void]$results.Add([ordered]@{
        Kind = 'EdgePolicy'
        Name = $edgeName
        Expected = $edgeExpected
        Effective = $edgeEffective
        Source = 'HKLM Policy'
        Process = ''
        User = ''
        Machine = ''
        Ok = $edgeOk
        Hint = $edgeHint
    })
    return @($results.ToArray())
}

function Show-ZeroCopyAudit {
    $issues = 0
    $items = @(Get-ZeroCopyAudit)
    Write-Host ''
    Write-Host '--- Zero-copy environment and Edge GPU policy audit (read-only) ---'
    foreach ($item in $items) {
        if ([bool]$item.Ok) {
            Write-Host ('[PASS] [AUDIT] ' + [string]$item.Name + ' = ' + [string]$item.Expected + ' (source=' + [string]$item.Source + ')') -ForegroundColor Green
        } else {
            $issues++
            Write-Host ('[WARN] [AUDIT] ' + [string]$item.Name + ' expected ' + [string]$item.Expected + ' (source=' + [string]$item.Source + ', effective=' + [string]$item.Effective + ')') -ForegroundColor Yellow
            Write-Host ('       Hint: ' + [string]$item.Hint)
        }
    }
    return $issues
}

function Get-MpvFileStatus {
    param([Parameter(Mandatory = $true)][string]$Path)
    $status = [ordered]@{
        Existed = $false
        Optimal = $false
        MissingDirectives = @()
        ConflictingDirectives = @()
        DuplicateKeys = @()
        MalformedLines = @()
    }
    $required = Get-MpvRequiredDirectives
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        $missingAll = New-Object System.Collections.ArrayList
        foreach ($reqKey in @($required.Keys)) {
            [void]$missingAll.Add([string]$reqKey)
        }
        $status.MissingDirectives = @($missingAll.ToArray())
        return $status
    }
    $status.Existed = $true
    $content = Get-Utf8TextFile -Path $Path
    $generated = Get-MpvGeneratedContent
    $status.Optimal = [string]::Equals($content, $generated, [System.StringComparison]::Ordinal)
    $seen = @{}
    $values = @{}
    $missing = New-Object System.Collections.ArrayList
    $conflicting = New-Object System.Collections.ArrayList
    $duplicates = New-Object System.Collections.ArrayList
    $malformed = New-Object System.Collections.ArrayList
    $normalized = $content.Replace("`r`n", "`n").Replace("`r", "`n")
    foreach ($line in @($normalized -split "`n")) {
        $trim = ([string]$line).Trim()
        if ($trim.Length -eq 0) { continue }
        if ($trim.StartsWith('#')) { continue }
        $eq = $trim.IndexOf('=')
        if ($eq -lt 1) {
            [void]$malformed.Add($trim)
            continue
        }
        $key = $trim.Substring(0, $eq).Trim().ToLowerInvariant()
        $val = $trim.Substring($eq + 1).Trim()
        if ($seen.ContainsKey($key)) {
            $seen[$key] = [int]$seen[$key] + 1
        } else {
            $seen[$key] = 1
            $values[$key] = $val
        }
    }
    foreach ($reqKey in @($required.Keys)) {
        $keyText = [string]$reqKey
        if (-not $seen.ContainsKey($keyText)) {
            [void]$missing.Add($keyText)
        } else {
            if ([int]$seen[$keyText] -gt 1) { [void]$duplicates.Add($keyText) }
            if (-not [string]::Equals([string]$values[$keyText], [string]$required[$keyText], [System.StringComparison]::Ordinal)) {
                [void]$conflicting.Add($keyText + '=' + [string]$values[$keyText] + ' expected ' + [string]$required[$keyText])
            }
        }
    }
    foreach ($seenKey in @($seen.Keys)) {
        if ([int]$seen[$seenKey] -gt 1) {
            if ($duplicates -notcontains [string]$seenKey) {
                [void]$duplicates.Add([string]$seenKey)
            }
        }
    }
    $status.MissingDirectives = @($missing.ToArray())
    $status.ConflictingDirectives = @($conflicting.ToArray())
    $status.DuplicateKeys = @($duplicates.ToArray())
    $status.MalformedLines = @($malformed.ToArray())
    return $status
}

function Invoke-CheckOnly {
    Write-Host '=== Caihong 4K60 Player Config Audit (CheckOnly, read-only) ===' -ForegroundColor Cyan
    [void](Assert-ProtectedInvariants)
    Write-Host ('[MPV] Path: ' + $script:MpvConfigPath)
    $status = Get-MpvFileStatus -Path $script:MpvConfigPath
    $issues = 0
    if ([bool]$status.Optimal) {
        Write-Host '[MPV] Status: OPTIMAL (matches managed 4K60 gpu-next plus d3d11va zero-copy config)' -ForegroundColor Green
    } else {
        $issues++
        if (-not [bool]$status.Existed) {
            Write-Host '[MPV] Status: MISSING (run -Apply to generate optimal mpv.conf)' -ForegroundColor Yellow
        } else {
            Write-Host '[MPV] Status: DRIFT (run -Apply to update managed mpv.conf)' -ForegroundColor Yellow
        }
    }
    if (@($status.MissingDirectives).Count -gt 0) {
        Write-Host ('[MPV] Missing directives: ' + (@($status.MissingDirectives) -join ', ')) -ForegroundColor Yellow
    }
    if (@($status.ConflictingDirectives).Count -gt 0) {
        Write-Host ('[MPV] Conflicting directives: ' + (@($status.ConflictingDirectives) -join ' ; ')) -ForegroundColor Yellow
    }
    if (@($status.DuplicateKeys).Count -gt 0) {
        Write-Host ('[MPV] Duplicate keys: ' + (@($status.DuplicateKeys) -join ', ')) -ForegroundColor Yellow
    }
    if (@($status.MalformedLines).Count -gt 0) {
        Write-Host ('[MPV] Malformed lines: ' + (@($status.MalformedLines) -join ' ; ')) -ForegroundColor Yellow
    }
    $required = Get-MpvRequiredDirectives
    Write-Host ('[MPV] Required directives: ' + @($required.Keys).Count)
    $mfIssues = Show-MfPreferredAudit
    $mftIssues = Show-MfRegistrationAudit
    $ppIssues = Show-PotPlayerAudit
    $auditIssues = Show-ZeroCopyAudit
    Write-Host '[INFO] Edge optional per-shortcut GPU flags (not modified): --ignore-gpu-blocklist --enable-gpu-rasterization --enable-zero-copy --enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder'
    Write-Host ''
    Write-Host '[PROTECTED] Read-only audit; never touches DisplayEnhancementService or EnableRuntimeIfpc (Adreno750) or any Windows service; zero registry, file or service writes.'
    Write-Host ('[SUMMARY] mpv_issues=' + $issues + ' mf_preferred_issues=' + $mfIssues + ' mft_issues=' + $mftIssues + ' potplayer_issues=' + $ppIssues + ' audit_warnings=' + $auditIssues)
    if (($issues -eq 0) -and ($mfIssues -eq 0) -and ($mftIssues -eq 0) -and ($ppIssues -eq 0) -and ($auditIssues -eq 0)) {
        Write-Host '[RESULT] 4K60 PLAYER CONFIG COMPLIANT.' -ForegroundColor Green
        return 0
    }
    Write-Host '[RESULT] ATTENTION NEEDED - see [MPV]/[WARN] lines above.' -ForegroundColor Yellow
    return 1
}

function Invoke-Apply {
    Write-Host '=== Caihong 4K60 Player Config Apply ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -Apply (HKLM Media Foundation and Edge policy updates).' -ForegroundColor Red
        return 1
    }
    [void](Assert-ProtectedInvariants)
    Write-Host '[PROTECTED] Guard active; never touching DisplayEnhancementService, EnableRuntimeIfpc or any Windows service.'
    Write-Host ('[MPV] Target: ' + $script:MpvConfigPath)
    $potPlayerPresent = Test-PotPlayerInstalled
    $activeTargets = New-Object System.Collections.ArrayList
    foreach ($target in $script:RegistryTargets) {
        if ([string]$target.Group -eq 'PotPlayer' -and (-not $potPlayerPresent)) { continue }
        [void]$activeTargets.Add($target)
    }
    $existingBackup = Read-PlayerBackupFile -Path $script:BackupPath
    $backup = New-EmptyPlayerBackup
    if ($null -ne $existingBackup) {
        if ($null -ne $existingBackup.CreatedUtc) { $backup.CreatedUtc = [string]$existingBackup.CreatedUtc }
        if ($null -ne $existingBackup.BackupPath) { $backup.BackupPath = [string]$existingBackup.BackupPath }
    }

    # Step 1: capture existing mpv.conf bytes and registry values BEFORE any write.
    $snapshot = Get-MpvConfigSnapshot -Path $script:MpvConfigPath
    $preserved = $false
    if ($null -ne $existingBackup) {
        if ($null -ne $existingBackup.MpvConfig) {
            $backup.MpvConfig = $existingBackup.MpvConfig
            $preserved = $true
        }
    }
    if (-not $preserved) {
        $backup.MpvConfig = $snapshot
    }
    $capturedRegistry = New-Object System.Collections.ArrayList
    foreach ($target in $activeTargets) {
        $registrySnapshot = Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name)
        [void]$capturedRegistry.Add($registrySnapshot)
    }
    $existingRegistry = @()
    if ($null -ne $existingBackup) {
        if ($null -ne $existingBackup.RegistryValues) { $existingRegistry = @($existingBackup.RegistryValues) }
    }
    $backup.RegistryValues = @(Merge-RegistryBackupEntries -Existing $existingRegistry -Captured @($capturedRegistry.ToArray()))
    $generated = Get-MpvGeneratedContent
    $generatedBytes = [System.Text.Encoding]::UTF8.GetBytes($generated)
    $backup.GeneratedSha256 = Get-BytesSha256 -Bytes $generatedBytes
    $backup.UpdatedUtc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    if ([bool]$backup.MpvConfig.Existed) {
        Write-Host ('[BACKUP] Existing mpv.conf captured (bytes=' + [string]$backup.MpvConfig.OriginalLength + ', sha256=' + [string]$backup.MpvConfig.OriginalSha256 + ')')
    } else {
        Write-Host '[BACKUP] No existing mpv.conf; recorded non-existence for clean restore.'
    }
    Write-Host ('[BACKUP] Registry snapshots captured: ' + @($capturedRegistry).Count + ' (PotPlayer detected=' + [string]$potPlayerPresent + ')')

    # Step 2: save backup JSON BEFORE overwriting mpv.conf or any registry value.
    Save-PlayerBackup -Path $script:BackupPath -Backup $backup
    Write-Host ('[BACKUP] JSON backup written to ' + $script:BackupPath)

    # Step 3: write managed mpv.conf and verify read-back.
    $writeAction = Write-MpvConfigFile -Path $script:MpvConfigPath
    Write-Host ('[MPV] ' + [string]$writeAction + ': ' + $script:MpvConfigPath)

    # Step 4: apply registry targets idempotently with read-back verification.
    Write-Host ''
    Write-Host '--- Applying registry targets ---'
    $changed = 0
    $alreadyOk = 0
    $denied = 0
    $failed = 0
    foreach ($target in $activeTargets) {
        $lineName = ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
        try {
            if (Test-RegistryTargetCompliant -Target $target) {
                $alreadyOk++
                Write-Host ('[OK]      ' + $lineName + ' already ' + [string]$target.Value)
            } else {
                Set-RegistryTargetValue -Target $target
                if (Test-RegistryTargetCompliant -Target $target) {
                    $changed++
                    Write-Host ('[CHANGED] ' + $lineName + ' = ' + [string]$target.Value)
                } else {
                    $failed++
                    Write-Host ('[FAIL]    ' + $lineName + ' verification mismatch after write') -ForegroundColor Red
                }
            }
        } catch {
            if (Test-AccessDeniedException -ErrorRecord $_) {
                $denied++
                Write-Host ('[DENIED]  ' + $lineName + ' (key protected by TrustedInstaller or ACL; left untouched)') -ForegroundColor Yellow
            } else {
                $failed++
                Write-Host ('[FAIL]    ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
            }
        }
    }

    # Step 5: read-only zero-copy and Edge policy audit after apply.
    $auditIssues = Show-ZeroCopyAudit
    Write-Host ''
    Write-Host ('[SUMMARY] mpv_applied=1 registry_changed=' + $changed + ' registry_already_ok=' + $alreadyOk + ' registry_denied=' + $denied + ' registry_failed=' + $failed + ' generated_sha256=' + [string]$backup.GeneratedSha256 + ' audit_warnings=' + $auditIssues)
    if ($failed -gt 0) {
        Write-Host ('[RESULT] APPLY COMPLETED WITH FAILURES - inspect [FAIL] lines; backup is at ' + $script:BackupPath) -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] MPV 4K60 CONFIG APPLIED AND VERIFIED.' -ForegroundColor Green
    if (($auditIssues -gt 0) -or ($denied -gt 0)) {
        Write-Host '[INFO] Advisory warnings remain (protected preferred-decoder key, env vars or Edge policy); mpv.conf itself is applied.'
    }
    return 0
}

function Invoke-Restore {
    Write-Host '=== Caihong 4K60 Player Config Restore ===' -ForegroundColor Cyan
    [void](Assert-ProtectedInvariants)
    if (-not (Test-Path -LiteralPath $script:BackupPath -PathType Leaf)) {
        Write-Host ('[FAIL] Backup file not found: ' + $script:BackupPath) -ForegroundColor Red
        return 1
    }
    $backup = Read-PlayerBackupFile -Path $script:BackupPath
    if ($null -eq $backup) {
        Write-Host ('[FAIL] Unable to read backup: ' + $script:BackupPath) -ForegroundColor Red
        return 1
    }
    $action = Restore-MpvConfigFromBackup -Backup $backup
    Write-Host ('[RESTORED] ' + [string]$backup.MpvConfig.Path + ' (' + [string]$action + ')')
    $registryEntries = @()
    if ($null -ne $backup.RegistryValues) { $registryEntries = @($backup.RegistryValues) }
    $restored = 0
    $denied = 0
    $failed = 0
    if ($registryEntries.Count -gt 0) {
        Write-Host ''
        Write-Host '--- Restoring registry values ---'
        foreach ($entry in $registryEntries) {
            if ($null -eq $entry) { continue }
            $lineName = ([string]$entry.Hive + '\' + [string]$entry.Key + '\' + [string]$entry.Name)
            try {
                $rAction = Restore-RegistryBackupEntry -Entry $entry
                $restored++
                Write-Host ('[RESTORED] ' + $lineName + ' (' + [string]$rAction + ')')
            } catch {
                if (Test-AccessDeniedException -ErrorRecord $_) {
                    $denied++
                    Write-Host ('[DENIED]   ' + $lineName + ' (protected key; left untouched)') -ForegroundColor Yellow
                } else {
                    $failed++
                    Write-Host ('[FAIL]     ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
                }
            }
        }
        $removedKeys = Remove-CreatedEmptyRegistryKeys -Entries $registryEntries
        if ($removedKeys -gt 0) {
            Write-Host ('[CLEANUP] Removed ' + $removedKeys + ' registry key(s) that did not exist before Apply.')
        }
    }
    Write-Host ''
    Write-Host ('[SUMMARY] restored=' + $restored + ' denied=' + $denied + ' failed=' + $failed)
    if ($failed -gt 0) {
        Write-Host '[RESULT] RESTORE COMPLETED WITH FAILURES - inspect [FAIL] lines.' -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] MPV CONFIG RESTORE SUCCESS.' -ForegroundColor Green
    return 0
}

$modeCount = 0
if ($CheckOnly) { $modeCount++ }
if ($Apply) { $modeCount++ }
if ($Restore) { $modeCount++ }
if ($modeCount -ne 1) {
    Show-Usage
    exit 2
}

try {
    $exitCode = 1
    if ($CheckOnly) {
        $exitCode = Invoke-CheckOnly
    } elseif ($Apply) {
        $exitCode = Invoke-Apply
    } elseif ($Restore) {
        $exitCode = Invoke-Restore
    }
    exit $exitCode
} catch {
    Write-Host ('[FATAL] ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
