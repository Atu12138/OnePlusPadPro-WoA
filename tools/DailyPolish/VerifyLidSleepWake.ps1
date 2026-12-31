<#
.SYNOPSIS
    Audits CaihongPogo / NovatekTouch posture and lid telemetry, Windows Lid
    Close Action, ConsoleLock, Modern Standby (S0ix), and recent sleep/wake
    events on OnePlus Pad Pro (caihong / OPD2404, Windows 11 ARM64).

.DESCRIPTION
    Read-only audit by default. Prints:
      - CaihongPogo PnP/service/version and State telemetry: PogoAttached,
        SlateMode, HallClosed, KeyboardBattery, AttachSeq, plus KeyboardMac and
        HostMacSynced when the installed driver publishes them.
      - NovatekTouch PnP status and driver version.
      - SM_CONVERTIBLESLATEMODE via user32!GetSystemMetrics(0x2003) with a
        registry fallback to HKLM\SYSTEM\CurrentControlSet\Control\PriorityControl.
      - Windows Lid Close Action (powercfg /q SCHEME_CURRENT SUB_BUTTONS LIDACTION)
        for AC and DC, ConsoleLock (require password on wake) and
        VIDEOCONLOCK (console lock display off timeout).
      - powercfg /a Modern Standby (S0 Low Power Idle) capability and notes.
      - Recent System event log Microsoft-Windows-Kernel-Power sleep/wake events
        (IDs 42, 107, 506, 507, 1, 41) and Microsoft-Windows-Power-Troubleshooter
        ID 1, pairing enter/exit events, reporting the last sleep/wake transition
        latency (S0ix 506 -> 507 elapsed time and Power-Troubleshooter
        SleepDuration/WakeDuration/DriverInitDuration/BiosInitDuration in ms),
        plus powercfg /lastwake.

    Optional opt-in actions:
      -ConfigureLidSleep   Requires Administrator. Makes a JSON backup first
                           (an existing backup is never overwritten) and sets
                           AC and DC Lid Close Action = Sleep (1) using
                           powercfg /setacvalueindex + /setdcvalueindex +
                           /setactive SCHEME_CURRENT, then verifies AC=DC=1.
      -Restore             Requires Administrator. Restores AC/DC Lid Close Action
                           from the JSON backup created before first modification.
      -WatchSeconds <N>    Interactive live mode. After the audit, polls
                           HallClosed, PogoAttached, SlateMode and
                           SM_CONVERTIBLESLATEMODE every 250 ms for N seconds so
                           you can physically close/open the magnetic folio lid
                           or detach/attach the keyboard and see live transitions.

.PARAMETER ConfigureLidSleep
    Opt-in: set Lid Close Action = Sleep (1) for both AC and DC (with backup).

.PARAMETER Restore
    Restore Lid Close Action AC/DC values from the JSON backup.

.PARAMETER WatchSeconds
    Live posture watch duration in seconds (0 = disabled, default 0; max 600).
    Polls every 250 ms.

.PARAMETER EventDays
    How many days of System event log sleep/wake history to inspect (1..60,
    default 7).

.PARAMETER BackupPath
    Optional override for the rollback JSON path. Default:
    %ProgramData%\CaihongDailyPolish\LidSleepWake_backup.json

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyLidSleepWake.ps1

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyLidSleepWake.ps1 -WatchSeconds 15

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyLidSleepWake.ps1 -ConfigureLidSleep -WatchSeconds 15

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyLidSleepWake.ps1 -Restore
#>
[CmdletBinding()]
param(
    [switch]$ConfigureLidSleep,
    [switch]$Restore,
    [ValidateRange(0, 600)]
    [int]$WatchSeconds = 0,
    [ValidateRange(1, 60)]
    [int]$EventDays = 7,
    [string]$BackupPath = ''
)

$ErrorActionPreference = 'Continue'

$script:Counts = @{ OK = 0; SET = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }
$script:IsAdmin = $false
$script:BackupReady = $false
$script:AllPnpEntities = $null
$script:AllSignedDrivers = $null
$script:NativeMetricOk = $false
$script:NativeMetricError = ''

$script:PogoStateRegPath = 'SYSTEM\CurrentControlSet\Services\CaihongPogo\State'
$script:PriorityRegPath = 'SYSTEM\CurrentControlSet\Control\PriorityControl'
$script:LidSubGroupGuid = '4f971e89-eebd-4455-a8de-9e59040e7347'
$script:LidSettingGuid = '5ca83367-6e45-459f-a27b-476b1d01c936'
$script:SubNoneGuid = 'fea3413e-7e05-4911-9a71-700331f1c294'
$script:ConsoleLockGuid = '0e796bdb-100d-47d6-a2d5-f7d2daa51f51'
$script:SubVideoGuid = '7516b95f-f776-4464-8c53-06167f40cc99'
$script:VideoConLockGuid = '8ec4b3a5-6868-48c2-be75-4f3044be88a7'
$script:LidActionNames = @('Do nothing', 'Sleep', 'Hibernate', 'Shut down')

if ([string]::IsNullOrEmpty($BackupPath)) {
    if ([string]::IsNullOrEmpty($env:ProgramData)) {
        $BackupPath = 'C:\ProgramData\CaihongDailyPolish\LidSleepWake_backup.json'
    } else {
        $BackupPath = Join-Path $env:ProgramData 'CaihongDailyPolish\LidSleepWake_backup.json'
    }
}

$script:NativeCSharpSource = @'
using System;
using System.Runtime.InteropServices;

namespace CaihongLidSleepWake {
    public static class NativeMethods {
        [DllImport("user32.dll")]
        public static extern int GetSystemMetrics(int nIndex);

        public static int GetConvertibleSlateMode() {
            return GetSystemMetrics(0x2003);
        }
    }
}
'@

# ---------------------------------------------------------------------------
# Generic helpers
# ---------------------------------------------------------------------------

function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('--- ' + $Title + ' ---')
}

function Add-Result {
    param([string]$Status, [string]$Message)
    $key = $Status.ToUpperInvariant()
    if (-not $script:Counts.ContainsKey($key)) { $script:Counts['INFO']++ } else { $script:Counts[$key]++ }
    $tag = '[INFO]'
    if ($key -eq 'OK') { $tag = '[ OK ]' }
    elseif ($key -eq 'SET') { $tag = '[SET ]' }
    elseif ($key -eq 'WARN') { $tag = '[WARN]' }
    elseif ($key -eq 'FAIL') { $tag = '[FAIL]' }
    elseif ($key -eq 'SKIP') { $tag = '[SKIP]' }
    Write-Host ($tag + ' ' + $Message)
}

function Test-IsAdmin {
    try {
        $id = [System.Security.Principal.WindowsIdentity]::GetCurrent()
        $pr = New-Object -TypeName System.Security.Principal.WindowsPrincipal -ArgumentList $id
        return $pr.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Get-SystemRootSafe {
    if (-not [string]::IsNullOrEmpty($env:SystemRoot)) { return $env:SystemRoot }
    return 'C:\Windows'
}

function Get-ServiceOrDriverInfo {
    param([string]$Name)
    $info = @{ Exists = $false; Kind = ''; State = ''; StartMode = ''; DisplayName = ''; PathName = '' }
    try {
        $rows = @(Get-CimInstance -ClassName Win32_Service -Filter ("Name='" + $Name + "'") -ErrorAction Stop)
        if ($rows.Count -gt 0) {
            $w = $rows[0]
            $info.Exists = $true
            $info.Kind = 'Service'
            $info.State = [string]$w.State
            $info.StartMode = [string]$w.StartMode
            $info.DisplayName = [string]$w.DisplayName
            $info.PathName = [string]$w.PathName
            return $info
        }
    } catch {
    }
    try {
        $rows = @(Get-CimInstance -ClassName Win32_SystemDriver -Filter ("Name='" + $Name + "'") -ErrorAction Stop)
        if ($rows.Count -gt 0) {
            $d = $rows[0]
            $info.Exists = $true
            $info.Kind = 'Driver'
            $info.State = [string]$d.State
            $info.StartMode = [string]$d.StartMode
            $info.DisplayName = [string]$d.DisplayName
            $info.PathName = [string]$d.PathName
            return $info
        }
    } catch {
    }
    return $info
}

function Get-AllPnpEntities {
    if ($null -eq $script:AllPnpEntities) {
        try {
            $script:AllPnpEntities = @(Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop)
        } catch {
            $script:AllPnpEntities = @()
        }
    }
    return $script:AllPnpEntities
}

function Get-PnpDriverVersion {
    param([string]$InstanceId)
    $ver = ''
    try {
        $p = Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction Stop
        if ($null -ne $p -and $null -ne $p.Data) { $ver = [string]$p.Data }
    } catch {
    }
    if ([string]::IsNullOrEmpty($ver)) {
        if ($null -eq $script:AllSignedDrivers) {
            try {
                $script:AllSignedDrivers = @(Get-CimInstance -ClassName Win32_PnPSignedDriver -ErrorAction Stop)
            } catch {
                $script:AllSignedDrivers = @()
            }
        }
        foreach ($sd in $script:AllSignedDrivers) {
            $did = [string]$sd.DeviceID
            if ($did -eq $InstanceId) { $ver = [string]$sd.DriverVersion; break }
            if ($did.StartsWith($InstanceId, [System.StringComparison]::OrdinalIgnoreCase)) { $ver = [string]$sd.DriverVersion; break }
        }
    }
    if ($null -eq $ver) { return '' }
    return $ver
}

# ---------------------------------------------------------------------------
# Formatting helpers
# ---------------------------------------------------------------------------

function Format-ElapsedSpan {
    param([TimeSpan]$Span)
    $ts = $Span
    if ($ts.TotalMilliseconds -lt 0) { $ts = [TimeSpan]::Zero }
    if ($ts.TotalSeconds -lt 60.0) { return ('{0:N3} s' -f $ts.TotalSeconds) }
    if ($ts.TotalMinutes -lt 60.0) {
        return ('{0:d2}:{1:d2}.{2:d3}' -f ([int][Math]::Floor($ts.TotalMinutes)), $ts.Seconds, $ts.Milliseconds)
    }
    return ('{0:d2}:{1:d2}:{2:d2}' -f ([int][Math]::Floor($ts.TotalHours)), $ts.Minutes, $ts.Seconds)
}

function Format-ValueOrUnknown {
    param($V)
    if ($null -eq $V) { return 'unknown' }
    return [string]([int]$V)
}

function Get-LidActionName {
    param($Value)
    if ($null -eq $Value) { return 'unknown/unset' }
    $v = [int]$Value
    if ($v -ge 0 -and $v -lt $script:LidActionNames.Count) { return [string]$script:LidActionNames[$v] }
    return ('Unknown(' + [string]$v + ')')
}

function Get-ConsoleLockMeaning {
    param($Value)
    if ($null -eq $Value) { return 'unknown' }
    $v = [int]$Value
    if ($v -eq 1) { return 'prompt for password on resume / secure sign-in enabled' }
    if ($v -eq 0) { return 'no password prompt on resume' }
    return 'unexpected value'
}

function Format-TriState {
    param($V)
    if ($null -eq $V) { return 'n/a' }
    return [string]([int]$V)
}

function Format-LidText {
    param($V)
    if ($null -eq $V) { return 'unknown' }
    $iv = [int]$V
    if ($iv -eq 1) { return 'Closed' }
    if ($iv -eq 0) { return 'Open' }
    return 'Unexpected'
}

function Format-PostureText {
    param($V)
    if ($null -eq $V) { return 'unknown' }
    if ([int]$V -ne 0) { return 'Desktop/Laptop' }
    return 'Slate/Tablet'
}

function Format-BatteryText {
    param($V)
    if ($null -eq $V) { return 'n/a' }
    $iv = [int]$V
    if ($iv -lt 0 -or $iv -gt 100) { return 'unknown' }
    return ([string]$iv + '%')
}

function Format-PostureSnapshot {
    param($Snap)
    $batt = Format-BatteryText -V $Snap.Battery
    $s = 'HallClosed=' + (Format-TriState -V $Snap.HallClosed) + '(' + (Format-LidText -V $Snap.HallClosed) + ')'
    $s = $s + ' PogoAttached=' + (Format-TriState -V $Snap.PogoAttached)
    $s = $s + ' SlateMode=' + (Format-TriState -V $Snap.SlateMode) + '(' + (Format-PostureText -V $Snap.SlateMode) + ')'
    $s = $s + ' SM_CONVERTIBLESLATEMODE=' + (Format-TriState -V $Snap.SM) + '(' + (Format-PostureText -V $Snap.SM) + ')'
    $s = $s + ' KeyboardBattery=' + $batt
    return $s
}

# ---------------------------------------------------------------------------
# Native SM_CONVERTIBLESLATEMODE probe (C# 5, with registry fallback)
# ---------------------------------------------------------------------------

function Initialize-NativeMetrics {
    if ($script:NativeMetricOk) { return $true }
    try {
        if (-not ('CaihongLidSleepWake.NativeMethods' -as [type])) {
            Add-Type -TypeDefinition $script:NativeCSharpSource -Language CSharp -ErrorAction Stop
        }
        $script:NativeMetricOk = $true
        return $true
    } catch {
        $script:NativeMetricError = $_.Exception.Message
        $script:NativeMetricOk = $false
        return $false
    }
}

function Get-ConvertibleSlateMetric {
    $res = @{ Value = $null; Source = 'Unavailable' }
    if (Initialize-NativeMetrics) {
        try {
            $v = [CaihongLidSleepWake.NativeMethods]::GetConvertibleSlateMode()
            if ($v -ne 0) { $res.Value = 1 } else { $res.Value = 0 }
            $res.Source = 'GetSystemMetrics(0x2003)'
            return $res
        } catch {
        }
    }
    try {
        $k = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($script:PriorityRegPath, $false)
        if ($null -ne $k) {
            try {
                $v = $k.GetValue('ConvertibleSlateMode')
                if ($null -ne $v) {
                    $iv = [int]$v
                    if ($iv -eq 0 -or $iv -eq 1) {
                        $res.Value = $iv
                        $res.Source = 'PriorityControl\ConvertibleSlateMode (registry fallback)'
                    }
                }
            } finally {
                try { $k.Close() } catch { }
            }
        }
    } catch {
    }
    return $res
}

# ---------------------------------------------------------------------------
# CaihongPogo State telemetry
# ---------------------------------------------------------------------------

function Format-MacOrValue {
    param($Raw, [string]$Kind)
    if ($null -eq $Raw) { return '' }
    if ($Raw -is [byte[]]) {
        $b = [byte[]]$Raw
        if ($b.Length -eq 6) {
            $parts = @()
            foreach ($x in $b) { $parts += ([int]$x).ToString('X2') }
            return ($parts -join ':')
        }
        if ($b.Length -gt 0) {
            return ('hex:' + ([BitConverter]::ToString($b) -replace '-', ' ').ToLowerInvariant())
        }
        return '(empty)'
    }
    return [string]$Raw
}

function Get-PogoStateData {
    $res = @{
        KeyExists = $false
        KeyError = ''
        PogoAttached = $null
        SlateMode = $null
        HallClosed = $null
        KeyboardBattery = $null
        AttachSeq = $null
        PogoAttachedKind = ''
        SlateModeKind = ''
        HallClosedKind = ''
        KeyboardBatteryKind = ''
        AttachSeqKind = ''
        KeyboardMacExists = $false
        KeyboardMacText = ''
        HostMacSyncedExists = $false
        HostMacSyncedText = ''
    }
    $key = $null
    try {
        $key = Get-Item -LiteralPath ('HKLM:\' + $script:PogoStateRegPath) -ErrorAction Stop
    } catch {
        $res.KeyError = $_.Exception.Message
        return $res
    }
    $res.KeyExists = $true
    try {
        foreach ($nm in @($key.GetValueNames())) {
            $nameTxt = [string]$nm
            if ([string]::IsNullOrEmpty($nameTxt)) { continue }
            $kind = ''
            try { $kind = $key.GetValueKind($nm).ToString() } catch { }
            $raw = $key.GetValue($nm, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            $intVal = $null
            if ($raw -is [int]) { $intVal = [int]$raw }
            elseif ($raw -is [long]) { $intVal = [int]$raw }
            elseif ($raw -is [string]) {
                $p = 0
                if ([int]::TryParse([string]$raw, [ref]$p)) { $intVal = $p }
            }
            if ($nameTxt -eq 'PogoAttached') {
                if ($null -ne $intVal) { $res.PogoAttached = $intVal }
                $res.PogoAttachedKind = $kind
            } elseif ($nameTxt -eq 'SlateMode') {
                if ($null -ne $intVal) { $res.SlateMode = $intVal }
                $res.SlateModeKind = $kind
            } elseif ($nameTxt -eq 'HallClosed') {
                if ($null -ne $intVal) { $res.HallClosed = $intVal }
                $res.HallClosedKind = $kind
            } elseif ($nameTxt -eq 'KeyboardBattery') {
                if ($null -ne $intVal) { $res.KeyboardBattery = $intVal }
                $res.KeyboardBatteryKind = $kind
            } elseif ($nameTxt -eq 'AttachSeq') {
                if ($null -ne $intVal) { $res.AttachSeq = $intVal }
                $res.AttachSeqKind = $kind
            } elseif ($nameTxt -eq 'KeyboardMac') {
                $res.KeyboardMacExists = $true
                $res.KeyboardMacText = Format-MacOrValue -Raw $raw -Kind $kind
            } elseif ($nameTxt -eq 'HostMacSynced') {
                $res.HostMacSyncedExists = $true
                $res.HostMacSyncedText = Format-MacOrValue -Raw $raw -Kind $kind
            }
        }
    } catch {
        $res.KeyError = $_.Exception.Message
    }
    return $res
}

function Get-PogoStateFast {
    $res = @{ KeyExists = $false; PogoAttached = $null; HallClosed = $null; SlateMode = $null; KeyboardBattery = $null; AttachSeq = $null }
    $k = $null
    try {
        $k = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($script:PogoStateRegPath, $false)
        if ($null -eq $k) { return $res }
        $res.KeyExists = $true
        $v = $k.GetValue('PogoAttached')
        if ($null -ne $v) { $res.PogoAttached = [int]$v }
        $v = $k.GetValue('HallClosed')
        if ($null -ne $v) { $res.HallClosed = [int]$v }
        $v = $k.GetValue('SlateMode')
        if ($null -ne $v) { $res.SlateMode = [int]$v }
        $v = $k.GetValue('KeyboardBattery')
        if ($null -ne $v) { $res.KeyboardBattery = [int]$v }
        $v = $k.GetValue('AttachSeq')
        if ($null -ne $v) { $res.AttachSeq = [int]$v }
    } catch {
    } finally {
        if ($null -ne $k) {
            try { $k.Close() } catch { }
        }
    }
    return $res
}

# ---------------------------------------------------------------------------
# powercfg / event log helpers
# ---------------------------------------------------------------------------

function Get-PowerCfgPath {
    if (-not [string]::IsNullOrEmpty($env:SystemRoot)) {
        $p = Join-Path $env:SystemRoot 'System32\powercfg.exe'
        if (Test-Path -LiteralPath $p) { return $p }
    }
    return 'powercfg.exe'
}

function Get-ActivePowerSchemeGuid {
    try {
        $root = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
        if (Test-Path -LiteralPath $root) {
            $k = Get-Item -LiteralPath $root -ErrorAction Stop
            $v = $k.GetValue('ActivePowerScheme')
            if ($null -ne $v) { return [string]$v }
        }
    } catch {
    }
    return ''
}

function Get-PowerSettingValues {
    param(
        [string]$Label,
        [string]$SubGroupAlias,
        [string]$SettingAlias,
        [string]$SubGroupGuid,
        [string]$SettingGuid
    )
    $res = @{ Ac = $null; Dc = $null; Raw = ''; Source = ''; Rc = -1; Label = $Label }
    try {
        $schemesRoot = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
        if (Test-Path -LiteralPath $schemesRoot) {
            $rootKey = Get-Item -LiteralPath $schemesRoot -ErrorAction Stop
            $active = $rootKey.GetValue('ActivePowerScheme')
            if (-not [string]::IsNullOrEmpty([string]$active)) {
                $sp = $schemesRoot + '\' + [string]$active + '\' + $SubGroupGuid + '\' + $SettingGuid
                if (Test-Path -LiteralPath $sp) {
                    $sk = Get-Item -LiteralPath $sp -ErrorAction Stop
                    $av = $sk.GetValue('ACSettingIndex')
                    $dv = $sk.GetValue('DCSettingIndex')
                    if ($null -ne $av) { $res.Ac = [int]$av }
                    if ($null -ne $dv) { $res.Dc = [int]$dv }
                    if ($null -ne $res.Ac -or $null -ne $res.Dc) { $res.Source = 'active power scheme registry' }
                }
            }
        }
    } catch {
    }
    $pcfg = Get-PowerCfgPath
    $out = ''
    $rc = -1
    try {
        $out = (& $pcfg /q SCHEME_CURRENT $SubGroupAlias $SettingAlias 2>&1 | Out-String)
        $rc = $LASTEXITCODE
        if ($rc -ne 0) {
            $out2 = (& $pcfg /q SCHEME_CURRENT $SubGroupGuid $SettingGuid 2>&1 | Out-String)
            if ($LASTEXITCODE -eq 0) {
                $out = $out2
                $rc = 0
            }
        }
    } catch {
        if ([string]::IsNullOrEmpty($out)) { $out = 'powercfg query failed: ' + $_.Exception.Message }
    }
    $res.Raw = $out
    $res.Rc = $rc
    $acParsed = $null
    $dcParsed = $null
    $generic = @()
    foreach ($ln in @($out -split "\r?\n")) {
        $lineTxt = [string]$ln
        $mHex = [regex]::Match($lineTxt, '0x([0-9A-Fa-f]{1,8})')
        if (-not $mHex.Success) { continue }
        $hexTxt = $mHex.Groups[1].Value
        $parsed = 0
        $okHex = [int]::TryParse($hexTxt, [System.Globalization.NumberStyles]::HexNumber, [System.Globalization.CultureInfo]::InvariantCulture, [ref]$parsed)
        if (-not $okHex) { continue }
        $isCurrent = ($lineTxt -match '(?i)Current|\u5F53\u524D|Actuel|Aktuell')
        $isAc = ($lineTxt -match '(?i)\bAC\b|\u4EA4\u6D41')
        $isDc = ($lineTxt -match '(?i)\bDC\b|\u76F4\u6D41')
        if ($isAc) {
            if ($isCurrent -and $null -eq $acParsed) { $acParsed = $parsed }
        } elseif ($isDc) {
            if ($isCurrent -and $null -eq $dcParsed) { $dcParsed = $parsed }
        } elseif ($isCurrent) {
            $generic += $parsed
        }
    }
    if ($null -eq $acParsed -and $generic.Count -ge 1) { $acParsed = $generic[0] }
    if ($null -eq $dcParsed -and $generic.Count -ge 2) { $dcParsed = $generic[1] }
    if ($null -eq $res.Ac -and $null -ne $acParsed) { $res.Ac = [int]$acParsed }
    if ($null -eq $res.Dc -and $null -ne $dcParsed) { $res.Dc = [int]$dcParsed }
    if ([string]::IsNullOrEmpty($res.Source) -and ($null -ne $res.Ac -or $null -ne $res.Dc)) { $res.Source = 'powercfg /q output' }
    return $res
}

function Get-LidActionState {
    return Get-PowerSettingValues -Label 'Lid close action' -SubGroupAlias 'SUB_BUTTONS' -SettingAlias 'LIDACTION' -SubGroupGuid $script:LidSubGroupGuid -SettingGuid $script:LidSettingGuid
}

function Set-PowerSettingIndex {
    param(
        [ValidateSet('AC', 'DC')]
        [string]$Scope,
        [string]$AliasSub,
        [string]$AliasSetting,
        [string]$SubGuid,
        [string]$SettingGuid,
        [string]$Value
    )
    $pcfg = Get-PowerCfgPath
    $flag = '/setacvalueindex'
    if ($Scope -eq 'DC') { $flag = '/setdcvalueindex' }
    $out = ''
    try {
        $out = (& $pcfg $flag SCHEME_CURRENT $AliasSub $AliasSetting $Value 2>&1 | Out-String)
        if ($LASTEXITCODE -eq 0) {
            return @{ Ok = $true; Output = $out; Rc = 0 }
        }
        $out2 = (& $pcfg $flag SCHEME_CURRENT $SubGuid $SettingGuid $Value 2>&1 | Out-String)
        $rc2 = $LASTEXITCODE
        if ($rc2 -eq 0) {
            return @{ Ok = $true; Output = $out2; Rc = 0 }
        }
        return @{ Ok = $false; Output = ($out + ' ' + $out2); Rc = $rc2 }
    } catch {
        return @{ Ok = $false; Output = $_.Exception.Message; Rc = -1 }
    }
}

function Parse-PowerCfgAvailable {
    param([string[]]$Lines)
    $res = @{ S0 = $null; S0Network = ''; S3 = $null; Hibernate = $null; FastStartup = $null; Hybrid = $null; AvailableLines = @(); UnavailableLines = @() }
    $section = 'unknown'
    $reNotAvail = '(?i)not available|\u4E0D\u53EF\u7528'
    $reAvail = '(?i)are available|\u53EF\u7528'
    $reSleep = '(?i)sleep state|\u7761\u7720\u72B6\u6001|\u4F11\u7720\u72B6\u6001|\u7761\u7720|\u4F11\u7720'
    foreach ($ln in @($Lines)) {
        $t = ([string]$ln).Trim()
        if ($t.Length -eq 0) { continue }
        $isUnavailHdr = $false
        $isAvailHdr = $false
        if ($t -match $reNotAvail) { $isUnavailHdr = $true }
        elseif ($t -match $reAvail) { $isAvailHdr = $true }
        if ($isUnavailHdr -and ($t -match $reSleep)) { $section = 'unavailable'; continue }
        if ($isAvailHdr -and ($t -match $reSleep)) { $section = 'available'; continue }
        if ($section -eq 'available') {
            if (($t -match '(?i)S0') -and ($t -match '(?i)Low Power Idle|\u4F4E\u529F\u8017|\u5F85\u673A')) {
                $res.S0 = $true
                if ($t -match '(?i)Network Connected|\u7F51\u7EDC\u5DF2\u8FDE\u63A5') { $res.S0Network = 'Connected' }
                elseif ($t -match '(?i)Network Disconnected|\u7F51\u7EDC\u5DF2\u65AD\u5F00|\u672A\u8FDE\u63A5') { $res.S0Network = 'Disconnected' }
            } elseif ($t -match '(?i)\(S3\)|\bS3\b|\u5F85\u673A\s*\(S3\)') {
                $res.S3 = $true
            } elseif (($t -match '(?i)Hibernate|\u4F11\u7720') -and (-not ($t -match '(?i)Hybrid|\u6DF7\u5408'))) {
                $res.Hibernate = $true
            } elseif ($t -match '(?i)Fast startup|\u5FEB\u901F\u542F\u52A8') {
                $res.FastStartup = $true
            } elseif ($t -match '(?i)Hybrid Sleep|\u6DF7\u5408\u7761\u7720') {
                $res.Hybrid = $true
            }
            $res.AvailableLines += $t
        } elseif ($section -eq 'unavailable') {
            if (($t -match '(?i)S0') -and ($t -match '(?i)Low Power Idle|\u4F4E\u529F\u8017|\u5F85\u673A')) {
                $res.S0 = $false
                $res.S0Network = 'n/a'
            } elseif ($t -match '(?i)\(S3\)|\bS3\b|\u5F85\u673A\s*\(S3\)') {
                $res.S3 = $false
            } elseif (($t -match '(?i)Hibernate|\u4F11\u7720') -and (-not ($t -match '(?i)Hybrid|\u6DF7\u5408'))) {
                $res.Hibernate = $false
            } elseif ($t -match '(?i)Fast startup|\u5FEB\u901F\u542F\u52A8') {
                $res.FastStartup = $false
            }
            $res.UnavailableLines += $t
        }
    }
    return $res
}

function Get-KernelPowerEventLabel {
    param([int]$EventId)
    if ($EventId -eq 42) { return 'Entering sleep' }
    if ($EventId -eq 107) { return 'Resumed from sleep' }
    if ($EventId -eq 506) { return 'Entering Modern Standby' }
    if ($EventId -eq 507) { return 'Exiting Modern Standby' }
    if ($EventId -eq 1) { return 'Resumed from sleep' }
    if ($EventId -eq 41) { return 'Unexpected shutdown (Kernel-Power 41)' }
    return ('Kernel-Power ' + [string]$EventId)
}

function Get-EventReasonText {
    param($EventRecord)
    $msg = ''
    try { $msg = [string]$EventRecord.Message } catch { return '' }
    if ([string]::IsNullOrEmpty($msg)) { return '' }
    $lines = @()
    foreach ($ln in @($msg -split "\r?\n")) {
        $t = ([string]$ln).Trim()
        if ($t.Length -gt 0) { $lines += $t }
    }
    $picked = @()
    $pattern = '^(Reason|Sleep Reason|Wake Source|Wake Reason|Reason For Exit|\u539F\u56E0|\u7761\u7720\u539F\u56E0|\u5524\u9192\u6E90|\u5524\u9192\u6765\u6E90|\u5524\u9192\u539F\u56E0)\s*[:\uFF1A]\s*(.+)$'
    foreach ($ln in $lines) {
        $m = [regex]::Match([string]$ln, $pattern, [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
        if ($m.Success) {
            $picked += ($m.Groups[1].Value + ': ' + $m.Groups[2].Value.Trim())
            if ($picked.Count -ge 2) { break }
        }
    }
    if ($picked.Count -gt 0) {
        $joined = $picked -join ' ; '
        if ($joined.Length -gt 140) { $joined = $joined.Substring(0, 140) + '...' }
        return $joined
    }
    if ($lines.Count -gt 0) {
        $first = [string]$lines[0]
        if ($first.Length -gt 140) { $first = $first.Substring(0, 140) + '...' }
        return $first
    }
    return ''
}

function Get-PowerTroubleshooterInfo {
    param($EventRecord)
    $info = @{
        SleepTimeLocal = $null
        WakeTimeLocal = $null
        SleepDurationMs = $null
        WakeDurationMs = $null
        DriverInitDurationMs = $null
        BiosInitDurationMs = $null
        WakeSourceText = ''
        TargetState = $null
        EffectiveState = $null
    }
    $map = @{}
    try {
        [xml]$x = $EventRecord.ToXml()
        foreach ($d in @($x.Event.EventData.Data)) {
            if ($null -eq $d) { continue }
            $nm = ''
            try { $nm = [string]$d.GetAttribute('Name') } catch { $nm = '' }
            if ([string]::IsNullOrEmpty($nm)) {
                try { $nm = [string]$d.Name } catch { $nm = '' }
            }
            if ([string]::IsNullOrEmpty($nm)) { continue }
            $val = ''
            try { $val = [string]$d.'#text' } catch { $val = '' }
            if ([string]::IsNullOrEmpty($val)) {
                try { $val = [string]$d.InnerText } catch { $val = '' }
            }
            $map[$nm] = $val
        }
    } catch {
        return $info
    }
    if ($map.ContainsKey('SleepTime')) {
        $v = [string]$map['SleepTime']
        if (-not [string]::IsNullOrEmpty($v)) {
            try {
                $dto = [DateTimeOffset]::Parse($v, [System.Globalization.CultureInfo]::InvariantCulture)
                $info.SleepTimeLocal = $dto.LocalDateTime
            } catch {
            }
        }
    }
    if ($map.ContainsKey('WakeTime')) {
        $v = [string]$map['WakeTime']
        if (-not [string]::IsNullOrEmpty($v)) {
            try {
                $dto = [DateTimeOffset]::Parse($v, [System.Globalization.CultureInfo]::InvariantCulture)
                $info.WakeTimeLocal = $dto.LocalDateTime
            } catch {
            }
        }
    }
    $num = 0
    if ($map.ContainsKey('SleepDuration')) {
        if ([int]::TryParse([string]$map['SleepDuration'], [ref]$num)) { $info.SleepDurationMs = $num }
    }
    if ($map.ContainsKey('WakeDuration')) {
        if ([int]::TryParse([string]$map['WakeDuration'], [ref]$num)) { $info.WakeDurationMs = $num }
    }
    if ($map.ContainsKey('DriverInitDuration')) {
        if ([int]::TryParse([string]$map['DriverInitDuration'], [ref]$num)) { $info.DriverInitDurationMs = $num }
    }
    if ($map.ContainsKey('BiosInitDuration')) {
        if ([int]::TryParse([string]$map['BiosInitDuration'], [ref]$num)) { $info.BiosInitDurationMs = $num }
    }
    if ($map.ContainsKey('TargetState')) {
        if ([int]::TryParse([string]$map['TargetState'], [ref]$num)) { $info.TargetState = $num }
    }
    if ($map.ContainsKey('EffectiveState')) {
        if ([int]::TryParse([string]$map['EffectiveState'], [ref]$num)) { $info.EffectiveState = $num }
    }
    if ($map.ContainsKey('WakeSourceText')) { $info.WakeSourceText = [string]$map['WakeSourceText'] }
    return $info
}

# ---------------------------------------------------------------------------
# Backup / restore / apply for Lid Close Action
# ---------------------------------------------------------------------------

function Ensure-LidBackup {
    param($LidState)
    if ($script:BackupReady) { return $true }
    if (Test-Path -LiteralPath $BackupPath) {
        Add-Result 'INFO' ('Existing rollback backup kept (never overwritten): ' + $BackupPath)
        $script:BackupReady = $true
        return $true
    }
    try {
        $dir = Split-Path -Parent $BackupPath
        if (-not [string]::IsNullOrEmpty($dir) -and (-not (Test-Path -LiteralPath $dir))) {
            New-Item -ItemType Directory -Path $dir -Force -ErrorAction Stop | Out-Null
        }
        $acVal = $null
        $dcVal = $null
        if ($null -ne $LidState) {
            if ($null -ne $LidState.Ac) { $acVal = [int]$LidState.Ac }
            if ($null -ne $LidState.Dc) { $dcVal = [int]$LidState.Dc }
        }
        $backup = [ordered]@{
            SchemaVersion = 1
            Script = 'VerifyLidSleepWake.ps1'
            CreatedUtc = (Get-Date).ToUniversalTime().ToString('o')
            Computer = [string]$env:COMPUTERNAME
            ActivePowerScheme = (Get-ActivePowerSchemeGuid)
            LidActionAc = $acVal
            LidActionDc = $dcVal
        }
        $json = ConvertTo-Json -InputObject $backup -Depth 4
        $utf8NoBom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
        [System.IO.File]::WriteAllText($BackupPath, $json, $utf8NoBom)
        if (-not (Test-Path -LiteralPath $BackupPath)) {
            Add-Result 'FAIL' 'Backup file was not written; aborting changes.'
            return $false
        }
        Add-Result 'SET' ('Created rollback backup: ' + $BackupPath)
        $script:BackupReady = $true
        return $true
    } catch {
        Add-Result 'FAIL' ('Backup failed; aborting changes: ' + $_.Exception.Message)
        return $false
    }
}

function Invoke-ConfigureLidSleep {
    param($LidState)
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-ConfigureLidSleep requires Administrator privileges. Re-run from an elevated PowerShell.'
        return
    }
    if (-not (Ensure-LidBackup -LidState $LidState)) { return }
    $pcfg = Get-PowerCfgPath
    $ok = $true
    $r1 = Set-PowerSettingIndex -Scope 'AC' -AliasSub 'SUB_BUTTONS' -AliasSetting 'LIDACTION' -SubGuid $script:LidSubGroupGuid -SettingGuid $script:LidSettingGuid -Value '1'
    if (-not [bool]$r1.Ok) {
        Add-Result 'FAIL' ('powercfg /setacvalueindex failed (rc=' + [string]$r1.Rc + '): ' + ([string]$r1.Output).Trim())
        $ok = $false
    }
    $r2 = Set-PowerSettingIndex -Scope 'DC' -AliasSub 'SUB_BUTTONS' -AliasSetting 'LIDACTION' -SubGuid $script:LidSubGroupGuid -SettingGuid $script:LidSettingGuid -Value '1'
    if (-not [bool]$r2.Ok) {
        Add-Result 'FAIL' ('powercfg /setdcvalueindex failed (rc=' + [string]$r2.Rc + '): ' + ([string]$r2.Output).Trim())
        $ok = $false
    }
    try {
        $o3 = (& $pcfg /setactive SCHEME_CURRENT 2>&1 | Out-String)
        if ($LASTEXITCODE -ne 0) {
            Add-Result 'FAIL' ('powercfg /setactive SCHEME_CURRENT failed (rc=' + [string]$LASTEXITCODE + '): ' + ([string]$o3).Trim())
            $ok = $false
        }
    } catch {
        Add-Result 'FAIL' ('-ConfigureLidSleep failed: ' + $_.Exception.Message)
        $ok = $false
    }
    if ($ok) {
        $after = Get-LidActionState
        if (($null -ne $after.Ac) -and ($null -ne $after.Dc) -and ([int]$after.Ac -eq 1) -and ([int]$after.Dc -eq 1)) {
            Add-Result 'SET' 'Applied and verified: Lid Close Action = Sleep (1) for both AC and DC.'
            Add-Result 'OK' 'Closing the magnetic folio lid (CaihongPogo HallClosed=1) now triggers Sleep (Modern Standby S0ix when available) and opening wakes the system.'
            Add-Result 'INFO' 'Tip: run with -WatchSeconds 15 to watch HallClosed/PogoAttached/SlateMode/SM_CONVERTIBLESLATEMODE live while closing and opening the lid.'
        } else {
            $aTxt = Format-ValueOrUnknown -V $after.Ac
            $dTxt = Format-ValueOrUnknown -V $after.Dc
            Add-Result 'FAIL' ('Verification failed after apply: AC=' + $aTxt + ' DC=' + $dTxt + ' (expected 1/1).')
        }
    }
}

function Invoke-LidRestore {
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-Restore requires Administrator privileges. Re-run from an elevated PowerShell.'
        return
    }
    if (-not (Test-Path -LiteralPath $BackupPath)) {
        Add-Result 'FAIL' ('Backup file not found: ' + $BackupPath)
        return
    }
    $b = $null
    try {
        $rawJson = Get-Content -LiteralPath $BackupPath -Raw -ErrorAction Stop
        $b = ConvertFrom-Json -InputObject $rawJson -ErrorAction Stop
    } catch {
        Add-Result 'FAIL' ('Backup JSON parse failed: ' + $_.Exception.Message)
        return
    }
    Add-Result 'INFO' ('Restoring Lid Close Action from: ' + $BackupPath)
    $pcfg = Get-PowerCfgPath
    $acOrig = $null
    $dcOrig = $null
    if ($null -ne $b.PSObject.Properties['LidActionAc']) {
        if ($null -ne $b.LidActionAc) { $acOrig = [int]$b.LidActionAc }
    }
    if ($null -ne $b.PSObject.Properties['LidActionDc']) {
        if ($null -ne $b.LidActionDc) { $dcOrig = [int]$b.LidActionDc }
    }
    $didAny = $false
    $ok = $true
    if ($null -ne $acOrig) {
        $rAc = Set-PowerSettingIndex -Scope 'AC' -AliasSub 'SUB_BUTTONS' -AliasSetting 'LIDACTION' -SubGuid $script:LidSubGroupGuid -SettingGuid $script:LidSettingGuid -Value ([string]$acOrig)
        if ([bool]$rAc.Ok) {
            Add-Result 'SET' ('Restored Lid Close Action (AC) = ' + [string]$acOrig + ' (' + (Get-LidActionName -Value $acOrig) + ').')
            $didAny = $true
        } else {
            Add-Result 'FAIL' ('powercfg restore AC failed (rc=' + [string]$rAc.Rc + '): ' + ([string]$rAc.Output).Trim())
            $ok = $false
        }
    } else {
        Add-Result 'WARN' 'Backup has no original AC Lid Close Action value; skipped AC restore.'
    }
    if ($null -ne $dcOrig) {
        $rDc = Set-PowerSettingIndex -Scope 'DC' -AliasSub 'SUB_BUTTONS' -AliasSetting 'LIDACTION' -SubGuid $script:LidSubGroupGuid -SettingGuid $script:LidSettingGuid -Value ([string]$dcOrig)
        if ([bool]$rDc.Ok) {
            Add-Result 'SET' ('Restored Lid Close Action (DC) = ' + [string]$dcOrig + ' (' + (Get-LidActionName -Value $dcOrig) + ').')
            $didAny = $true
        } else {
            Add-Result 'FAIL' ('powercfg restore DC failed (rc=' + [string]$rDc.Rc + '): ' + ([string]$rDc.Output).Trim())
            $ok = $false
        }
    } else {
        Add-Result 'WARN' 'Backup has no original DC Lid Close Action value; skipped DC restore.'
    }
    if ($ok -and $didAny) {
        try {
            $oa = (& $pcfg /setactive SCHEME_CURRENT 2>&1 | Out-String)
            if ($LASTEXITCODE -ne 0) {
                Add-Result 'FAIL' ('powercfg /setactive SCHEME_CURRENT failed (rc=' + [string]$LASTEXITCODE + '): ' + ([string]$oa).Trim())
                $ok = $false
            }
        } catch {
            Add-Result 'FAIL' ('powercfg /setactive failed: ' + $_.Exception.Message)
            $ok = $false
        }
    }
    if ($ok -and $didAny) {
        $after = Get-LidActionState
        $mismatch = @()
        if ($null -ne $acOrig) {
            if ($null -eq $after.Ac -or [int]$after.Ac -ne $acOrig) { $mismatch += ('AC expected ' + [string]$acOrig) }
        }
        if ($null -ne $dcOrig) {
            if ($null -eq $after.Dc -or [int]$after.Dc -ne $dcOrig) { $mismatch += ('DC expected ' + [string]$dcOrig) }
        }
        if ($mismatch.Count -eq 0) {
            Add-Result 'OK' 'Restore verified: Lid Close Action matches the original backup values.'
        } else {
            Add-Result 'FAIL' ('Restore verification mismatch: ' + ($mismatch -join '; '))
        }
    } elseif ($ok -and (-not $didAny)) {
        Add-Result 'WARN' 'Nothing was restored (backup contained no original AC/DC values).'
    }
}

# ---------------------------------------------------------------------------
# Live posture watch
# ---------------------------------------------------------------------------

function Invoke-LivePostureWatch {
    param([int]$Seconds, [int]$IntervalMs = 250)
    if ($Seconds -le 0) { return }
    if (-not (Initialize-NativeMetrics)) {
        Add-Result 'INFO' 'GetSystemMetrics P/Invoke unavailable; SM_CONVERTIBLESLATEMODE falls back to PriorityControl\ConvertibleSlateMode registry value.'
    }
    $stateKeyPs = 'HKLM:\' + $script:PogoStateRegPath
    $hasStateKey = $false
    try { $hasStateKey = Test-Path -LiteralPath $stateKeyPs } catch { $hasStateKey = $false }
    if (-not $hasStateKey) {
        Add-Result 'WARN' ('CaihongPogo State key not found (' + $stateKeyPs + '); live watch will report n/a until the driver publishes it.')
    }
    Add-Result 'INFO' ('Polling HallClosed, PogoAttached, SlateMode and SM_CONVERTIBLESLATEMODE every ' + [string]$IntervalMs + ' ms for ' + [string]$Seconds + ' s.')
    Add-Result 'INFO' 'Close/open the magnetic folio lid or detach/attach the Pogo keyboard now to observe live transitions.'
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $totalMs = $Seconds * 1000
    $samples = 0
    $transitions = 0
    $maxGapMs = 0
    $lastSampleMs = 0
    $nextHeartbeatMs = 0
    $prev = $null
    while ($sw.ElapsedMilliseconds -lt $totalMs) {
        $sampleStart = $sw.ElapsedMilliseconds
        if ($samples -gt 0) {
            $gap = $sampleStart - $lastSampleMs
            if ($gap -gt $maxGapMs) { $maxGapMs = $gap }
        }
        $lastSampleMs = $sampleStart
        $pogo = Get-PogoStateFast
        $sm = Get-ConvertibleSlateMetric
        $smVal = $null
        if ($null -ne $sm.Value) { $smVal = [int]$sm.Value }
        $cur = @{
            HallClosed = $pogo.HallClosed
            PogoAttached = $pogo.PogoAttached
            SlateMode = $pogo.SlateMode
            SM = $smVal
            Battery = $pogo.KeyboardBattery
        }
        $samples++
        $elapsedSec = [double]$sampleStart / 1000.0
        if ($null -eq $prev) {
            Write-Host ('[INIT ] +' + ('{0,7:N3}' -f $elapsedSec) + 's  ' + (Format-PostureSnapshot -Snap $cur))
        } else {
            $changed = $false
            $bits = @()
            if ($prev.HallClosed -ne $cur.HallClosed) {
                $bits += ('HallClosed ' + (Format-TriState -V $prev.HallClosed) + ' -> ' + (Format-TriState -V $cur.HallClosed) + ' (' + (Format-LidText -V $cur.HallClosed) + ')')
                $changed = $true
            }
            if ($prev.PogoAttached -ne $cur.PogoAttached) {
                $bits += ('PogoAttached ' + (Format-TriState -V $prev.PogoAttached) + ' -> ' + (Format-TriState -V $cur.PogoAttached))
                $changed = $true
            }
            if ($prev.SlateMode -ne $cur.SlateMode) {
                $bits += ('SlateMode ' + (Format-TriState -V $prev.SlateMode) + ' -> ' + (Format-TriState -V $cur.SlateMode) + ' (' + (Format-PostureText -V $cur.SlateMode) + ')')
                $changed = $true
            }
            if ($prev.SM -ne $cur.SM) {
                $bits += ('SM_CONVERTIBLESLATEMODE ' + (Format-TriState -V $prev.SM) + ' -> ' + (Format-TriState -V $cur.SM) + ' (' + (Format-PostureText -V $cur.SM) + ')')
                $changed = $true
            }
            if ($changed) {
                $transitions++
                Write-Host ('[TRANS] +' + ('{0,7:N3}' -f $elapsedSec) + 's  ' + ($bits -join ' ; ') + ' | now: ' + (Format-PostureSnapshot -Snap $cur))
            } elseif ($sampleStart -ge $nextHeartbeatMs) {
                Write-Host ('[STATE] +' + ('{0,7:N3}' -f $elapsedSec) + 's  ' + (Format-PostureSnapshot -Snap $cur))
                $nextHeartbeatMs = $sampleStart + 1000
            }
        }
        $prev = $cur
        $nowMs = $sw.ElapsedMilliseconds
        $nextTick = ([int][Math]::Floor([double]$nowMs / [double]$IntervalMs) + 1) * $IntervalMs
        $sleepMs = $nextTick - $nowMs
        if ($sleepMs -lt 1) { $sleepMs = 1 }
        if ($sleepMs -gt $IntervalMs) { $sleepMs = $IntervalMs }
        if (($nowMs + $sleepMs) -gt $totalMs) {
            $rem = $totalMs - $nowMs
            if ($rem -ge 1) { $sleepMs = [int]$rem } else { $sleepMs = 1 }
        }
        Start-Sleep -Milliseconds $sleepMs
    }
    $sw.Stop()
    if ($samples -gt 0) {
        $tailGap = [int]($sw.ElapsedMilliseconds - $lastSampleMs)
        if ($tailGap -gt $maxGapMs) {
            $maxGapMs = $tailGap
        }
    }
    Add-Result 'INFO' ('Watch summary: samples=' + [string]$samples + ', elapsed=' + ('{0:N3}' -f $sw.Elapsed.TotalSeconds) + ' s, transitions=' + [string]$transitions + ', max sample gap=' + [string]$maxGapMs + ' ms')
    if ($transitions -gt 0) {
        Add-Result 'OK' ('Detected ' + [string]$transitions + ' posture transition(s) across HallClosed / PogoAttached / SlateMode / SM_CONVERTIBLESLATEMODE.')
    } else {
        Add-Result 'INFO' 'No posture transitions observed. Close/open the folio lid or attach/detach the keyboard during the watch window and re-run.'
    }
    if ($maxGapMs -gt 1500) {
        Add-Result 'INFO' ('Large poll gap detected (' + [string]$maxGapMs + ' ms) - the system may have entered sleep (S0ix) or the process was suspended during the watch window.')
    }
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

$script:IsAdmin = Test-IsAdmin

$actionBits = @()
if ($Restore) { $actionBits += 'Restore' }
if ($ConfigureLidSleep) { $actionBits += 'ConfigureLidSleep' }
if ($WatchSeconds -gt 0) { $actionBits += ('WatchSeconds=' + [string]$WatchSeconds) }
$modeText = 'AUDIT (read-only)'
if ($actionBits.Count -gt 0) { $modeText = 'ACTION [' + ($actionBits -join ', ') + ']' }

Write-Section '1. Environment'
Add-Result 'INFO' ('Script: VerifyLidSleepWake.ps1 | Mode: ' + $modeText)
$osCaption = ''
$osVersion = ''
$osBuild = ''
$osArch = ''
try {
    $os = Get-CimInstance -ClassName Win32_OperatingSystem -ErrorAction Stop
    $osCaption = [string]$os.Caption
    $osVersion = [string]$os.Version
    $osBuild = [string]$os.BuildNumber
    $osArch = [string]$os.OSArchitecture
} catch {
}
Add-Result 'INFO' ('Computer: ' + [string]$env:COMPUTERNAME + ' | User: ' + [string]$env:USERNAME + ' | Admin: ' + [string]$script:IsAdmin)
Add-Result 'INFO' ('OS: ' + $osCaption + ' | Version ' + $osVersion + ' | Build ' + $osBuild + ' | ' + $osArch)
try {
    if ($PSVersionTable -and $PSVersionTable.PSVersion) {
        Add-Result 'INFO' ('PowerShell: ' + [string]$PSVersionTable.PSVersion.ToString())
    }
} catch {
}
Add-Result 'INFO' ('Rollback backup path: ' + $BackupPath)

Write-Section '2. CaihongPogo, NovatekTouch and Lid/Posture Telemetry'
$allPnp = @(Get-AllPnpEntities)
$pogoNodes = @($allPnp | Where-Object {
    $nodeId = [string]$_.PNPDeviceID
    ($nodeId -like 'ACPI\CAIH0004*') -or ($nodeId -like 'ROOT\CAIHPOGO*') -or ([string]$_.Service -eq 'CaihongPogo')
})
if ($pogoNodes.Count -eq 0) {
    Add-Result 'FAIL' 'CaihongPogo PnP device not found (expected ACPI\CAIH0004 or ROOT\CAIHPOGO).'
} else {
    foreach ($n in $pogoNodes) {
        $inst = [string]$n.PNPDeviceID
        $ver = Get-PnpDriverVersion -InstanceId $inst
        if ([string]::IsNullOrEmpty($ver)) { $ver = 'unknown' }
        $st = [string]$n.Status
        $prob = [int]$n.ConfigManagerErrorCode
        $line = 'PnP: ' + [string]$n.Name + ' | Instance=' + $inst + ' | Status=' + $st + ' | Problem=' + [string]$prob + ' | DriverVersion=' + $ver
        if ($st -eq 'OK' -and $prob -eq 0) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'FAIL' $line
        }
    }
}
$pogoSvc = Get-ServiceOrDriverInfo -Name 'CaihongPogo'
if ($pogoSvc.Exists) {
    $svcLine = 'Service: CaihongPogo (' + $pogoSvc.Kind + ') | State=' + $pogoSvc.State + ' | StartMode=' + $pogoSvc.StartMode + ' | Path=' + $pogoSvc.PathName
    if ($pogoSvc.State -eq 'Running') {
        Add-Result 'OK' $svcLine
    } else {
        Add-Result 'WARN' $svcLine
    }
} else {
    Add-Result 'FAIL' 'Service: CaihongPogo is not registered.'
}
$touchNodes = @($allPnp | Where-Object {
    $nodeId = [string]$_.PNPDeviceID
    ($nodeId -like 'ACPI\NVTK3653*') -or ([string]$_.Service -eq 'NovatekTouch')
})
if ($touchNodes.Count -eq 0) {
    Add-Result 'FAIL' 'NovatekTouch PnP device not found (expected ACPI\NVTK3653).'
} else {
    foreach ($n in $touchNodes) {
        $inst = [string]$n.PNPDeviceID
        $ver = Get-PnpDriverVersion -InstanceId $inst
        if ([string]::IsNullOrEmpty($ver)) {
            $tDrv = Join-Path (Join-Path (Get-SystemRootSafe) 'System32\drivers') 'NovatekTouch.sys'
            if (Test-Path -LiteralPath $tDrv) {
                try { $ver = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($tDrv).FileVersion } catch { }
            }
        }
        if ([string]::IsNullOrEmpty($ver)) { $ver = 'unknown' }
        $st = [string]$n.Status
        $prob = [int]$n.ConfigManagerErrorCode
        $line = 'PnP: ' + [string]$n.Name + ' | Instance=' + $inst + ' | Status=' + $st + ' | Problem=' + [string]$prob + ' | DriverVersion=' + $ver
        if ($st -eq 'OK' -and $prob -eq 0) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'FAIL' $line
        }
    }
}
$touchSvc = Get-ServiceOrDriverInfo -Name 'NovatekTouch'
if ($touchSvc.Exists) {
    $svcLine = 'Service: NovatekTouch (' + $touchSvc.Kind + ') | State=' + $touchSvc.State + ' | StartMode=' + $touchSvc.StartMode + ' | Path=' + $touchSvc.PathName
    if ($touchSvc.State -eq 'Running') {
        Add-Result 'OK' $svcLine
    } else {
        Add-Result 'WARN' $svcLine
    }
} else {
    Add-Result 'WARN' 'Service: NovatekTouch is not registered.'
}
$st = Get-PogoStateData
if (-not [bool]$st.KeyExists) {
    Add-Result 'WARN' ('CaihongPogo State registry key not found: HKLM\' + $script:PogoStateRegPath)
    if (-not [string]::IsNullOrEmpty([string]$st.KeyError)) {
        Add-Result 'INFO' ('State read note: ' + [string]$st.KeyError)
    }
} else {
    Add-Result 'INFO' ('CaihongPogo State key: HKLM\' + $script:PogoStateRegPath)
    if ($null -ne $st.HallClosed) {
        Add-Result 'OK' ('HallClosed = ' + [string]$st.HallClosed + ' (' + (Format-LidText -V $st.HallClosed) + ') [' + [string]$st.HallClosedKind + ']')
    } else {
        Add-Result 'WARN' 'HallClosed = n/a (missing in State; hall/folio lid sensor not published by installed driver).'
    }
    if ($null -ne $st.PogoAttached) {
        Add-Result 'INFO' ('PogoAttached = ' + [string]$st.PogoAttached + ' (1=keyboard attached, 0=detached) [' + [string]$st.PogoAttachedKind + ']')
    } else {
        Add-Result 'WARN' 'PogoAttached = n/a (missing in State).'
    }
    if ($null -ne $st.SlateMode) {
        Add-Result 'INFO' ('SlateMode = ' + [string]$st.SlateMode + ' (' + (Format-PostureText -V $st.SlateMode) + ') [' + [string]$st.SlateModeKind + ']')
    } else {
        Add-Result 'WARN' 'SlateMode = n/a (missing in State).'
    }
    if ($null -ne $st.KeyboardBattery) {
        $battTxt = Format-BatteryText -V $st.KeyboardBattery
        $rawTxt = [string]$st.KeyboardBattery
        $iv = [int]$st.KeyboardBattery
        if ($iv -lt 0 -or $iv -gt 100) { $rawTxt = $rawTxt + ' (0xFFFFFFFF = unknown)' }
        Add-Result 'INFO' ('KeyboardBattery = ' + $rawTxt + ' -> ' + $battTxt + ' [' + [string]$st.KeyboardBatteryKind + ']')
    } else {
        Add-Result 'INFO' 'KeyboardBattery = n/a (missing in State).'
    }
    if ($null -ne $st.AttachSeq) {
        Add-Result 'INFO' ('AttachSeq = ' + [string]$st.AttachSeq + ' (telemetry)')
    }
    if ([bool]$st.KeyboardMacExists) {
        Add-Result 'INFO' ('KeyboardMac = ' + [string]$st.KeyboardMacText)
    } else {
        Add-Result 'INFO' 'KeyboardMac = (not present in State; installed CaihongPogo build may not publish it yet)'
    }
    if ([bool]$st.HostMacSyncedExists) {
        Add-Result 'INFO' ('HostMacSynced = ' + [string]$st.HostMacSyncedText)
    } else {
        Add-Result 'INFO' 'HostMacSynced = (not present in State; installed CaihongPogo build may not publish it yet)'
    }
}
$sm = Get-ConvertibleSlateMetric
if ($null -ne $sm.Value) {
    Add-Result 'OK' ('SM_CONVERTIBLESLATEMODE = ' + [string]$sm.Value + ' (' + (Format-PostureText -V $sm.Value) + ') [source: ' + [string]$sm.Source + ']')
} else {
    Add-Result 'WARN' 'SM_CONVERTIBLESLATEMODE could not be read (GetSystemMetrics failed and PriorityControl\ConvertibleSlateMode is absent).'
    if (-not [string]::IsNullOrEmpty($script:NativeMetricError)) {
        Add-Result 'INFO' ('GetSystemMetrics note: ' + $script:NativeMetricError)
    }
}
$pcKey = 'HKLM:\' + $script:PriorityRegPath
if (Test-Path -LiteralPath $pcKey) {
    try {
        $pk = Get-Item -LiteralPath $pcKey -ErrorAction Stop
        $csm = $pk.GetValue('ConvertibleSlateMode')
        $cen = $pk.GetValue('ConvertibilityEnabled')
        $csmTxt = 'n/a'
        $cenTxt = 'n/a'
        if ($null -ne $csm) { $csmTxt = [string]$csm }
        if ($null -ne $cen) { $cenTxt = [string]$cen }
        Add-Result 'INFO' ('PriorityControl: ConvertibleSlateMode=' + $csmTxt + ' | ConvertibilityEnabled=' + $cenTxt)
    } catch {
    }
}
if (($null -ne $st.SlateMode) -and ($null -ne $sm.Value)) {
    if ([int]$st.SlateMode -ne [int]$sm.Value) {
        Add-Result 'WARN' ('Mismatch: CaihongPogo SlateMode=' + [string]$st.SlateMode + ' vs SM_CONVERTIBLESLATEMODE=' + [string]$sm.Value + ' (posture change may not have propagated to the shell yet, or convertibility is disabled).')
    } else {
        Add-Result 'OK' ('CaihongPogo SlateMode and SM_CONVERTIBLESLATEMODE agree (' + [string]$st.SlateMode + ').')
    }
}

Write-Section '3. Windows Lid Close Action and ConsoleLock (powercfg)'
$lidState = Get-LidActionState
Add-Result 'INFO' 'powercfg /q SCHEME_CURRENT SUB_BUTTONS LIDACTION:'
if ((-not [string]::IsNullOrEmpty([string]$lidState.Raw)) -and (([string]$lidState.Raw).Trim().Length -gt 0)) {
    foreach ($ln in @(([string]$lidState.Raw) -split "\r?\n")) {
        if ($ln.Trim().Length -gt 0) { Write-Host ('    ' + $ln.TrimEnd()) }
    }
} else {
    Add-Result 'WARN' 'powercfg /q returned no output for LIDACTION.'
}
if ($null -eq $lidState.Ac -or $null -eq $lidState.Dc) {
    Add-Result 'WARN' ('Lid Close Action could not be fully parsed (AC=' + (Format-ValueOrUnknown -V $lidState.Ac) + ', DC=' + (Format-ValueOrUnknown -V $lidState.Dc) + '); inspect raw powercfg output above.')
} elseif (([int]$lidState.Ac -eq 1) -and ([int]$lidState.Dc -eq 1)) {
    Add-Result 'OK' 'Lid Close Action: AC=1 (Sleep), DC=1 (Sleep) -> closing the lid sleeps immediately and opening wakes.'
} else {
    Add-Result 'WARN' ('Lid Close Action: AC=' + [string]$lidState.Ac + ' (' + (Get-LidActionName -Value $lidState.Ac) + '), DC=' + [string]$lidState.Dc + ' (' + (Get-LidActionName -Value $lidState.Dc) + '). Expected 1 (Sleep) for both. Run -ConfigureLidSleep (elevated) to apply.')
}
Add-Result 'INFO' ('Lid Close Action parsed via: ' + [string]$lidState.Source)

$clState = Get-PowerSettingValues -Label 'ConsoleLock (require password on wake)' -SubGroupAlias 'SUB_NONE' -SettingAlias 'CONSOLELOCK' -SubGroupGuid $script:SubNoneGuid -SettingGuid $script:ConsoleLockGuid
Add-Result 'INFO' 'powercfg /q SCHEME_CURRENT SUB_NONE CONSOLELOCK:'
if ((-not [string]::IsNullOrEmpty([string]$clState.Raw)) -and (([string]$clState.Raw).Trim().Length -gt 0)) {
    foreach ($ln in @(([string]$clState.Raw) -split "\r?\n")) {
        if ($ln.Trim().Length -gt 0) { Write-Host ('    ' + $ln.TrimEnd()) }
    }
}
if ($null -ne $clState.Ac -or $null -ne $clState.Dc) {
    $acTxt = Format-ValueOrUnknown -V $clState.Ac
    $dcTxt = Format-ValueOrUnknown -V $clState.Dc
    $acMeaning = ''
    $dcMeaning = ''
    if ($null -ne $clState.Ac) { $acMeaning = ' (' + (Get-ConsoleLockMeaning -Value $clState.Ac) + ')' }
    if ($null -ne $clState.Dc) { $dcMeaning = ' (' + (Get-ConsoleLockMeaning -Value $clState.Dc) + ')' }
    Add-Result 'INFO' ('ConsoleLock (prompt for password on resume): AC=' + $acTxt + $acMeaning + ', DC=' + $dcTxt + $dcMeaning)
    Add-Result 'INFO' 'ConsoleLock governs resume authentication after sleep; it is separate from Lid Close Action.'
} else {
    Add-Result 'WARN' 'ConsoleLock values could not be parsed from powercfg output.'
}

$vclState = Get-PowerSettingValues -Label 'Console lock display off timeout' -SubGroupAlias 'SUB_VIDEO' -SettingAlias 'VIDEOCONLOCK' -SubGroupGuid $script:SubVideoGuid -SettingGuid $script:VideoConLockGuid
if ($null -ne $vclState.Ac -or $null -ne $vclState.Dc) {
    $acV = Format-ValueOrUnknown -V $vclState.Ac
    $dcV = Format-ValueOrUnknown -V $vclState.Dc
    $acS = ''
    $dcS = ''
    if ($null -ne $vclState.Ac) { $acS = ' s' }
    if ($null -ne $vclState.Dc) { $dcS = ' s' }
    Add-Result 'INFO' ('Console lock display off timeout (VIDEOCONLOCK): AC=' + $acV + $acS + ', DC=' + $dcV + $dcS + ' (seconds; 0 = never). This is the lock-screen display timeout, not CONSOLELOCK.')
} else {
    Add-Result 'INFO' 'Console lock display off timeout (VIDEOCONLOCK): not exposed or not parsed on this system.'
}

Write-Section '4. Modern Standby (S0ix) Capability (powercfg /a)'
$pcfg = Get-PowerCfgPath
$paRaw = ''
try {
    $paRaw = (& $pcfg /a 2>&1 | Out-String)
} catch {
    $paRaw = 'powercfg /a failed: ' + $_.Exception.Message
}
$paLines = @()
foreach ($ln in @($paRaw -split "\r?\n")) {
    $t = ([string]$ln).TrimEnd()
    if ($t.Trim().Length -gt 0) {
        $paLines += $t
        Write-Host ('    ' + $t)
    }
}
$pa = Parse-PowerCfgAvailable -Lines $paLines
if ($null -eq $pa.S0) {
    Add-Result 'INFO' 'Modern Standby S0ix: could not classify powercfg /a text (inspect raw output above).'
} elseif ([bool]$pa.S0) {
    $netTxt = ''
    if ([string]$pa.S0Network -ne '') { $netTxt = ' | Network: ' + [string]$pa.S0Network }
    Add-Result 'OK' ('Modern Standby S0ix: AVAILABLE - Standby (S0 Low Power Idle)' + $netTxt)
} else {
    Add-Result 'WARN' 'Modern Standby S0ix: NOT AVAILABLE (see reasons in powercfg /a output above). Lid Sleep falls back to the deepest available sleep state.'
}
if ($null -eq $pa.Hibernate) { Add-Result 'INFO' 'Hibernate: unknown' }
elseif ([bool]$pa.Hibernate) { Add-Result 'OK' 'Hibernate: AVAILABLE' }
else { Add-Result 'INFO' 'Hibernate: not available' }
if ($null -eq $pa.S3) { Add-Result 'INFO' 'Standby (S3): unknown' }
elseif ([bool]$pa.S3) { Add-Result 'INFO' 'Standby (S3): AVAILABLE' }
else { Add-Result 'INFO' 'Standby (S3): not available' }
if ($null -eq $pa.FastStartup) { Add-Result 'INFO' 'Fast startup: unknown' }
elseif ([bool]$pa.FastStartup) { Add-Result 'INFO' 'Fast startup: AVAILABLE' }
else { Add-Result 'INFO' 'Fast startup: not available' }

Write-Section ('5. Recent Sleep/Wake Events and Transition Latency (last ' + [string]$EventDays + ' day(s))')
$since = (Get-Date).AddDays(-1.0 * [double]$EventDays)
$kpEvents = @()
$ptEvents = @()
$queryNotes = @()
try {
    $kpEvents = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-Power'; StartTime = $since } -MaxEvents 250 -ErrorAction Stop)
} catch {
    if ($_.FullyQualifiedErrorId -notlike 'NoMatchingEventsFound*') {
        $queryNotes += ('Kernel-Power query error: ' + $_.Exception.Message)
    }
}
try {
    $ptEvents = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Power-Troubleshooter'; Id = 1; StartTime = $since } -MaxEvents 40 -ErrorAction Stop)
} catch {
    if ($_.FullyQualifiedErrorId -notlike 'NoMatchingEventsFound*') {
        $queryNotes += ('Power-Troubleshooter query error: ' + $_.Exception.Message)
    }
}
foreach ($q in $queryNotes) { Add-Result 'WARN' [string]$q }
$kpSwIds = @(42, 107, 506, 507, 1, 41)
$kpSW = @()
foreach ($evt in $kpEvents) {
    try {
        $eid = [int]$evt.Id
        if ($kpSwIds -contains $eid) { $kpSW += $evt }
    } catch {
    }
}
$kpSW = @($kpSW | Sort-Object TimeCreated)
$ptSorted = @($ptEvents | Sort-Object TimeCreated)

if ($kpSW.Count -eq 0) {
    Add-Result 'INFO' ('No Kernel-Power sleep/wake events (IDs 42, 107, 506, 507, 1, 41) found in the last ' + [string]$EventDays + ' day(s).')
} else {
    $recent = @($kpSW | Select-Object -Last 12)
    Add-Result 'INFO' ('Showing last ' + [string]$recent.Count + ' of ' + [string]$kpSW.Count + ' Kernel-Power sleep/wake event(s) (oldest first):')
    foreach ($evt in $recent) {
        $reason = Get-EventReasonText -EventRecord $evt
        $line = ('{0:MM-dd HH:mm:ss.fff}  ID={1,-3}  {2}' -f $evt.TimeCreated, [int]$evt.Id, (Get-KernelPowerEventLabel -EventId ([int]$evt.Id)))
        if (-not [string]::IsNullOrEmpty($reason)) { $line = $line + ' | ' + $reason }
        Write-Host ('    ' + $line)
    }
}
$lastPt = $null
if ($ptSorted.Count -gt 0) {
    $lastPt = $ptSorted[$ptSorted.Count - 1]
    $lastPtInfo = Get-PowerTroubleshooterInfo -EventRecord $lastPt
    $ptLine = 'Last Power-Troubleshooter event (' + $lastPt.TimeCreated.ToString('yyyy-MM-dd HH:mm:ss') + '):'
    if ($null -ne $lastPtInfo.SleepTimeLocal) { $ptLine = $ptLine + ' SleepTime=' + $lastPtInfo.SleepTimeLocal.ToString('yyyy-MM-dd HH:mm:ss') }
    if ($null -ne $lastPtInfo.WakeTimeLocal) { $ptLine = $ptLine + ' WakeTime=' + $lastPtInfo.WakeTimeLocal.ToString('yyyy-MM-dd HH:mm:ss') }
    if (-not [string]::IsNullOrEmpty([string]$lastPtInfo.WakeSourceText)) { $ptLine = $ptLine + ' WakeSource="' + [string]$lastPtInfo.WakeSourceText + '"' }
    Add-Result 'INFO' $ptLine
}
$timeline = @()
foreach ($evt in $kpSW) {
    $timeline += [PSCustomObject]@{ Time = $evt.TimeCreated; Id = [int]$evt.Id; Kind = 'KP'; EventRecord = $evt }
}
foreach ($evt in $ptSorted) {
    $timeline += [PSCustomObject]@{ Time = $evt.TimeCreated; Id = [int]$evt.Id; Kind = 'PT'; EventRecord = $evt }
}
$timeline = @($timeline | Sort-Object Time, @{ Expression = { if ($_.Kind -eq 'PT') { 0 } else { 1 } } })
$cycles = @()
$pendingS0 = $null
$pendingSleep = $null
foreach ($item in $timeline) {
    if ($item.Kind -eq 'KP') {
        if ($item.Id -eq 506) {
            $pendingS0 = $item.EventRecord
        } elseif ($item.Id -eq 507) {
            if ($null -ne $pendingS0) {
                $dur = $item.EventRecord.TimeCreated - $pendingS0.TimeCreated
                if ($dur.TotalMilliseconds -ge 0) {
                    $cycles += [PSCustomObject]@{ Kind = 'S0ix'; EnterTime = $pendingS0.TimeCreated; ExitTime = $item.EventRecord.TimeCreated; Duration = $dur; EnterEvent = $pendingS0; ExitEvent = $item.EventRecord; PT = $null }
                }
                $pendingS0 = $null
            }
        } elseif ($item.Id -eq 42) {
            $pendingSleep = $item.EventRecord
        } elseif ($item.Id -eq 107 -or $item.Id -eq 1) {
            if ($null -ne $pendingSleep) {
                $dur = $item.EventRecord.TimeCreated - $pendingSleep.TimeCreated
                if ($dur.TotalMilliseconds -ge 0) {
                    $cycles += [PSCustomObject]@{ Kind = 'Sx'; EnterTime = $pendingSleep.TimeCreated; ExitTime = $item.EventRecord.TimeCreated; Duration = $dur; EnterEvent = $pendingSleep; ExitEvent = $item.EventRecord; PT = $null }
                }
                $pendingSleep = $null
            }
        }
    } elseif ($item.Kind -eq 'PT') {
        if ($item.Id -eq 1 -and $null -ne $pendingSleep) {
            $info = Get-PowerTroubleshooterInfo -EventRecord $item.EventRecord
            $enterT = $pendingSleep.TimeCreated
            $exitT = $item.EventRecord.TimeCreated
            if ($null -ne $info.SleepTimeLocal) { $enterT = $info.SleepTimeLocal }
            if ($null -ne $info.WakeTimeLocal) { $exitT = $info.WakeTimeLocal }
            $dur = $exitT - $enterT
            if ($dur.TotalMilliseconds -ge 0) {
                $cycles += [PSCustomObject]@{ Kind = 'Sx'; EnterTime = $enterT; ExitTime = $exitT; Duration = $dur; EnterEvent = $pendingSleep; ExitEvent = $item.EventRecord; PT = $info }
            }
            $pendingSleep = $null
        }
    }
}
foreach ($c in $cycles) {
    if (([string]$c.Kind -eq 'Sx') -and ($null -eq $c.PT)) {
        $bestPt = $null
        $bestDelta = 999999.0
        foreach ($ptEvt in $ptSorted) {
            $delta = ($ptEvt.TimeCreated - $c.ExitTime).TotalSeconds
            if ($delta -ge -2.0 -and $delta -le 30.0) {
                $absDelta = [Math]::Abs($delta)
                if ($absDelta -lt $bestDelta) {
                    $bestDelta = $absDelta
                    $bestPt = $ptEvt
                }
            }
        }
        if ($null -ne $bestPt) {
            $c.PT = Get-PowerTroubleshooterInfo -EventRecord $bestPt
        }
    }
}
if ($cycles.Count -eq 0) {
    if ($kpSW.Count -eq 0 -and $ptSorted.Count -eq 0) {
        Add-Result 'INFO' ('No sleep/wake history in the last ' + [string]$EventDays + ' day(s) (log cleared or no sleep since install).')
    } else {
        Add-Result 'INFO' 'No complete sleep enter -> wake exit pair found in the event window.'
    }
    if ($null -ne $pendingS0) { Add-Result 'WARN' 'Unpaired Modern Standby enter event (506): no matching 507 exit in the log window.' }
    if ($null -ne $pendingSleep) { Add-Result 'WARN' 'Unpaired sleep enter event (42): no matching resume event (107/1/Power-Troubleshooter 1) in the log window.' }
} else {
    $cyclesSorted = @($cycles | Sort-Object ExitTime)
    Add-Result 'OK' ('Paired sleep/wake cycles found: ' + [string]$cyclesSorted.Count)
    $showCycles = @($cyclesSorted | Select-Object -Last 5)
    foreach ($c in $showCycles) {
        $kindTxt = 'Sleep (Sx)'
        if ([string]$c.Kind -eq 'S0ix') { $kindTxt = 'Modern Standby (S0ix)' }
        $durTxt = Format-ElapsedSpan -Span $c.Duration
        $line = $kindTxt + ': ' + $c.EnterTime.ToString('yyyy-MM-dd HH:mm:ss.fff') + ' -> ' + $c.ExitTime.ToString('HH:mm:ss.fff') + ' | asleep ' + $durTxt
        $enterReason = Get-EventReasonText -EventRecord $c.EnterEvent
        $exitReason = Get-EventReasonText -EventRecord $c.ExitEvent
        if (-not [string]::IsNullOrEmpty($enterReason)) { $line = $line + ' | enter: ' + $enterReason }
        if (-not [string]::IsNullOrEmpty($exitReason)) { $line = $line + ' | wake: ' + $exitReason }
        Add-Result 'INFO' $line
    }
    $lastCycle = $cyclesSorted[$cyclesSorted.Count - 1]
    $lastDurTxt = Format-ElapsedSpan -Span $lastCycle.Duration
    $lastMs = $lastCycle.Duration.TotalMilliseconds
    if ([string]$lastCycle.Kind -eq 'S0ix') {
        Add-Result 'OK' ('Last sleep/wake transition latency: ' + $lastDurTxt + ' (' + ('{0:N0}' -f $lastMs) + ' ms) [Modern Standby 506 enter -> 507 exit, ' + $lastCycle.EnterTime.ToString('HH:mm:ss.fff') + ' -> ' + $lastCycle.ExitTime.ToString('HH:mm:ss.fff') + ']')
    } else {
        $latTxt = ''
        if ($null -ne $lastCycle.PT) {
            $parts = @()
            if ($null -ne $lastCycle.PT.SleepDurationMs) { $parts += ('SleepDuration=' + [string]$lastCycle.PT.SleepDurationMs + ' ms') }
            if ($null -ne $lastCycle.PT.WakeDurationMs) { $parts += ('WakeDuration=' + [string]$lastCycle.PT.WakeDurationMs + ' ms') }
            if ($null -ne $lastCycle.PT.DriverInitDurationMs) { $parts += ('DriverInitDuration=' + [string]$lastCycle.PT.DriverInitDurationMs + ' ms') }
            if ($null -ne $lastCycle.PT.BiosInitDurationMs) { $parts += ('BiosInitDuration=' + [string]$lastCycle.PT.BiosInitDurationMs + ' ms') }
            if (-not [string]::IsNullOrEmpty([string]$lastCycle.PT.WakeSourceText)) { $parts += ('WakeSource="' + [string]$lastCycle.PT.WakeSourceText + '"') }
            if ($parts.Count -gt 0) { $latTxt = ' | ' + ($parts -join ', ') }
        }
        Add-Result 'OK' ('Last sleep/wake transition latency: ' + $lastDurTxt + ' (' + ('{0:N0}' -f $lastMs) + ' ms) asleep' + $latTxt + ' [' + $lastCycle.EnterTime.ToString('yyyy-MM-dd HH:mm:ss') + ' -> ' + $lastCycle.ExitTime.ToString('HH:mm:ss') + ']')
    }
    if (($null -ne $lastPt) -and ($null -eq $lastCycle.PT)) {
        $pti = Get-PowerTroubleshooterInfo -EventRecord $lastPt
        $pParts = @()
        if ($null -ne $pti.SleepDurationMs) { $pParts += ('SleepDuration=' + [string]$pti.SleepDurationMs + ' ms') }
        if ($null -ne $pti.WakeDurationMs) { $pParts += ('WakeDuration=' + [string]$pti.WakeDurationMs + ' ms') }
        if ($null -ne $pti.DriverInitDurationMs) { $pParts += ('DriverInitDuration=' + [string]$pti.DriverInitDurationMs + ' ms') }
        if ($null -ne $pti.BiosInitDurationMs) { $pParts += ('BiosInitDuration=' + [string]$pti.BiosInitDurationMs + ' ms') }
        if ($pParts.Count -gt 0) {
            Add-Result 'INFO' ('Power-Troubleshooter transition timings (latest wake event): ' + ($pParts -join ', '))
        }
    }
}
Add-Result 'INFO' 'powercfg /lastwake:'
try {
    $lw = (& $pcfg /lastwake 2>&1 | Out-String)
    $lwLines = @()
    foreach ($ln in @($lw -split "\r?\n")) {
        if ($ln.Trim().Length -gt 0) { $lwLines += $ln.TrimEnd() }
    }
    if ($lwLines.Count -eq 0) {
        Add-Result 'INFO' '(no output)'
    } else {
        $printed = 0
        foreach ($ln in $lwLines) {
            Write-Host ('    ' + $ln)
            $printed++
            if ($printed -ge 12) { break }
        }
        if ($lwLines.Count -gt 12) {
            Add-Result 'INFO' ('... ' + [string]($lwLines.Count - 12) + ' more line(s) omitted')
        }
    }
} catch {
    Add-Result 'WARN' ('powercfg /lastwake failed: ' + $_.Exception.Message)
}

Write-Section '6. Actions / Restore'
if ($Restore) {
    if ($ConfigureLidSleep) { Add-Result 'INFO' 'Restore mode: -ConfigureLidSleep is ignored.' }
    Invoke-LidRestore
} elseif ($ConfigureLidSleep) {
    Invoke-ConfigureLidSleep -LidState $lidState
} else {
    Add-Result 'SKIP' 'Audit-only mode: no powercfg or registry changes were made.'
}

if ($WatchSeconds -gt 0) {
    Write-Section ('7. Live Lid / Keyboard Posture Watch (' + [string]$WatchSeconds + ' s, 250 ms poll)')
    Invoke-LivePostureWatch -Seconds $WatchSeconds -IntervalMs 250
} else {
    Add-Result 'INFO' 'Live watch not requested (pass -WatchSeconds 15 to poll HallClosed/PogoAttached/SlateMode/SM_CONVERTIBLESLATEMODE every 250 ms).'
}

Write-Section '8. Summary'
Add-Result 'INFO' ('Result: OK=' + [string]$script:Counts['OK'] + ' SET=' + [string]$script:Counts['SET'] + ' WARN=' + [string]$script:Counts['WARN'] + ' FAIL=' + [string]$script:Counts['FAIL'] + ' INFO=' + [string]$script:Counts['INFO'] + ' SKIP=' + [string]$script:Counts['SKIP'])
Add-Result 'INFO' ('Mode: ' + $modeText + ' | Rollback backup: ' + $BackupPath)
if ($script:Counts['FAIL'] -gt 0) {
    Write-Host '[FAIL] One or more checks failed. Review the [FAIL]/[WARN] lines above.'
    exit 1
}
Write-Host '[ OK ] Verification finished without hard failures.'
exit 0
