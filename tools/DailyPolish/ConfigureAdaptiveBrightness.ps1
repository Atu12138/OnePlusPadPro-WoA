<#
.SYNOPSIS
    Calibrates or disables Windows 11 Adaptive Brightness (ALS lux-to-nits
    curve) and related auto-dimming features for OnePlus Pad Pro
    (caihong / OPD2404) indoor/outdoor viewing comfort.

.DESCRIPTION
    Hardware / OS profile:
      - Panel : 12.1-inch 3000x2120 144 Hz IPS LCD, 600 nits typical, 900 nits peak (HBM)
      - ALS   : exposed by QcomSensors v3.0.1.0 (ACPI\CAIH0008 / ROOT\QcomSensors)
      - OS    : Windows 11 ARM64 (WoA)

    Modes (when neither -CheckOnly nor -Restore is given):
      Default (no -Enable / -Disable):
        Curve calibration only. Writes the smooth 16-point OPD2404 lux-to-nits
        curve + hysteresis LUTs, configures sensor services and unhides the
        Windows Adaptive Brightness toggle, while PRESERVING the user's current
        ADAPTBRIGHT AC/DC ON/OFF state (never forces it ON).
      -Enable:
        Writes the curve + hysteresis (same as default) AND sets ADAPTBRIGHT
        AC=1 DC=1 across ALL power schemes (powercfg /list GUIDs + SCHEME_CURRENT).
      -Disable (alias -ManualOnly):
        Manual-only brightness. Sets ADAPTBRIGHT AC=0 DC=0 across ALL power
        schemes (powercfg /list GUIDs + SCHEME_CURRENT) so switching plans
        (Balanced / Power Saver / High Performance) never silently re-enables
        Windows Adaptive Brightness. Also sets Display Auto-Dimming
        (VIDEODIM / Dim display after 17aaa29b-8b43-4b94-aafe-35f64daaf1ee)
        AC=0 DC=0 across ALL power schemes (= never dim early), and cleanly
        disables Content Adaptive Brightness (CABCOption=0, FeatureTestControl
        bit 0x10 in existing display adapter keys). It NEVER disables or stops
        DisplayEnhancementService (Windows 11 24H2/26100 requires it for the
        taskbar Quick Settings brightness slider to stay interactive) and
        restores it to Manual (demand) + Running if an older script version
        had left it disabled.

    What this script configures (only when neither -CheckOnly nor -Restore is given):
      1. Sensor services:
           - SensrSvc      (Sensor Monitoring Service): ensure not Disabled, Manual start, started
           - SensorService (Sensor Service)           : ensure not Disabled, Manual start
      2. Adaptive Brightness power setting (SUB_VIDEO / ADAPTBRIGHT
         fbd9aa66-9553-4097-ba44-ed6e9d65eab8):
           - default: current AC/DC state preserved; toggle unhidden
           - -Enable : AC=1 DC=1 on all power schemes; toggle unhidden
           - -Disable: AC=0 DC=0 on all power schemes
           - unhide the setting with: powercfg -attributes SUB_VIDEO <GUID> -ATTRIB_HIDE
      3. Registry curve under:
           HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AdaptiveDisplayBrightness\{23B44AF2-78CE-4943-81DF-89817E8D23FD}
         Windows 11 native lux-to-nits curve + hysteresis / transition controls:
           AutobrightnessLuxToNitsCurve        REG_SZ    "lux:nits,lux:nits,..."
           UpperBrightnessHysteresisLut        REG_SZ    "inputMillinits:hysteresisMillinits,..."
           LowerBrightnessHysteresisLut        REG_SZ    "inputMillinits:hysteresisMillinits,..."
           MinBrightnessTransitionNitDelta     REG_DWORD millinits
           DefaultBrightnessTransitionInterval REG_DWORD milliseconds
           MinBrightnessTransitionInterval     REG_DWORD milliseconds
           MaxBrightnessTransitionInterval     REG_DWORD milliseconds
         Legacy percentage fallback curve (for percentage-based or older ALR engines;
         percentage is relative to the display's 600-nit baseline, max 150% = 900 nit HBM):
           ALRPoints                           REG_BINARY 16 points x 8 bytes:
                                               little-endian uint32 [percent], uint32 [lux]
           ALRCurveVersion                     REG_DWORD = 2

      4. Display auto-dimming / Content Adaptive Brightness (-Disable / -ManualOnly):
           - VIDEODIM (Dim display after, 17aaa29b-8b43-4b94-aafe-35f64daaf1ee):
             AC=0 DC=0 on all power schemes (0 seconds = never dim early).
           - CABCOption (HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers): set to 0.
           - FeatureTestControl (existing display adapter class/video keys only):
             set documented adaptive-contrast-disable bit 0x10 (preserves all
             other bits; never creates the value).
           - DisplayEnhancementService: PROTECTED, never disabled or stopped.
             On Windows 11 24H2/26100 this service is required for the taskbar
             Quick Settings brightness slider to stay interactive (disabling
             or stopping it greys out the slider completely). If an older
             version of this script left it Disabled/Stopped, restore
             StartMode=Manual (sc start= demand) and start it so the Win11
             brightness slider immediately recovers.

      5. Backup / rollback:
           Before the first modification, every touched registry value, the power
           setting visibility/AC/DC values (per-scheme for ADAPTBRIGHT + VIDEODIM),
           CABC state and service states are exported to:
             %ProgramData%\CaihongDailyPolish\AdaptiveBrightness_backup.json
           An existing backup is never discarded; if it was created by an older
           version, the new all-scheme + CABC sections are merged in without
           overwriting the original pre-first-run values, so -Restore always
           rolls back to the original pre-first-run state.

.PARAMETER CheckOnly
    Read-only audit. Reports ALS devices, services, powercfg AC/DC values on
    the active scheme and all power schemes, VIDEODIM/dimming state, CABC
    indicators and current registry curve; never writes registry, services,
    powercfg or backup.

.PARAMETER Restore
    Restores registry values, power settings (all schemes when captured),
    CABC state and service start/state from the backup JSON created on first
    apply. Requires Administrator.

.PARAMETER Enable
    Write the curve AND set Windows Adaptive Brightness (ADAPTBRIGHT) AC=1 DC=1
    on every power scheme (including SCHEME_CURRENT). Mutually exclusive with
    -Disable.

.PARAMETER Disable
    Alias: -ManualOnly. Set ADAPTBRIGHT AC=0 DC=0 across ALL power schemes and
    set Display Auto-Dimming (VIDEODIM / Dim display after) AC=0 DC=0 across
    ALL power schemes, plus disable Content Adaptive Brightness (CABCOption=0,
    FeatureTestControl bit 0x10). DisplayEnhancementService is NEVER disabled
    or stopped (Windows 11 24H2+ needs it for the taskbar Quick Settings
    brightness slider); if an older script version disabled it, restore
    StartMode=Manual (demand) and start it so the slider recovers immediately.
    Mutually exclusive with -Enable.

.PARAMETER Profile
    Curve profile (default Comfort):
      Comfort : gentle indoor/outdoor curve, low 5 nits floor, ramps to 900 nits HBM
      Indoor  : dimmer/darker-biased curve for rooms, max 700 nits
      Outdoor : brighter early ramp for bright windows / daylight, max 900 nits

.PARAMETER CustomCurve
    Optional explicit lux:nits list, e.g. "0:5,10:25,100:120,1000:330,30000:900".
    Overrides the -Profile curve; hysteresis/transition tuning still comes from
    the selected profile. Lux values must be strictly increasing; nits in 0..9000.

.PARAMETER BaselineNits
    Panel typical brightness in nits used to scale ALRPoints percentages
    (default 600 for OPD2404; 900 nits HBM = 150%).

.PARAMETER BackupPath
    Override backup JSON path (default %ProgramData%\CaihongDailyPolish\AdaptiveBrightness_backup.json).

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -CheckOnly

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -Profile Comfort

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -Enable

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -Disable

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -ManualOnly

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\ConfigureAdaptiveBrightness.ps1 -Restore
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Restore,
    [switch]$Enable,
    [Alias('ManualOnly')]
    [switch]$Disable,
    [ValidateSet('Comfort', 'Indoor', 'Outdoor')]
    [string]$Profile = 'Comfort',
    [string]$CustomCurve = '',
    [ValidateRange(200, 1500)]
    [int]$BaselineNits = 600,
    [string]$BackupPath = ''
)

$ErrorActionPreference = 'Continue'

$script:CheckOnly = [bool]$CheckOnly
$script:DoRestore = [bool]$Restore
$script:ModeEnable = [bool]$Enable
$script:ModeDisable = [bool]$Disable
$script:ModeConflict = ($script:ModeEnable -and $script:ModeDisable)
$script:IsAdmin = $false
$script:Counts = @{ OK = 0; SET = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }

$script:VideoSubGuid = '7516b95f-f776-4464-8c53-06167f40cc99'
$script:AbGuid = 'fbd9aa66-9553-4097-ba44-ed6e9d65eab8'
$script:DimAfterGuid = '17aaa29b-8b43-4b94-aafe-35f64daaf1ee'
$script:DimBrightnessGuid = 'f1fbfde2-a960-4165-9f88-50667911ce96'
$script:AbRegKey = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AdaptiveDisplayBrightness\{23B44AF2-78CE-4943-81DF-89817E8D23FD}'
$script:PowerSettingsKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\PowerSettings\' + $script:VideoSubGuid + '\' + $script:AbGuid
$script:GraphicsDriversKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\GraphicsDrivers'
$script:DisplayClassKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}'
$script:VideoClassRoot = 'HKLM:\SYSTEM\CurrentControlSet\Control\Video'
# DisplayEnhancementService (Display Enhancement Service): PROTECTED service.
# Windows 11 24H2/26100 requires it for the taskbar Quick Settings brightness
# slider to remain interactive; stopping/disabling it greys out the slider.
# This script only snapshots it for -Restore and, in -Disable/-ManualOnly,
# restores it to Manual (demand) + Running. It is never disabled or stopped.
$script:CabcServiceName = 'DisplayEnhancementService'
$script:FeatureTestControlName = 'FeatureTestControl'
$script:FeatureTestControlBit = 0x10
$script:CachedSchemes = $null
$script:SensorServices = @('SensrSvc', 'SensorService')
$script:ManagedRegNames = @(
    'AutobrightnessLuxToNitsCurve',
    'UpperBrightnessHysteresisLut',
    'LowerBrightnessHysteresisLut',
    'MinBrightnessTransitionNitDelta',
    'DefaultBrightnessTransitionInterval',
    'MinBrightnessTransitionInterval',
    'MaxBrightnessTransitionInterval',
    'ALRPoints',
    'ALRCurveVersion'
)

# OPD2404 calibration profiles (lux : target nits).
$script:Profiles = @{
    Comfort = @{
        Description = 'Balanced indoor/outdoor comfort; 5 nit dark-room floor, up to 900 nits HBM in direct sun'
        Curve = '0:5,1:8,3:12,10:25,25:50,50:80,100:120,200:160,400:210,700:270,1000:330,2000:450,5000:620,10000:760,20000:850,30000:900'
        UpperHysteresis = '10000:5000,50000:12000,100000:20000,200000:35000,400000:60000'
        LowerHysteresis = '10000:3500,50000:8000,100000:15000,200000:25000,400000:45000'
        MinDelta = 5000
        DefaultInterval = 1000
        MinInterval = 300
        MaxInterval = 4000
    }
    Indoor = @{
        Description = 'Dimmer room profile; avoids glare at night, max 700 nits'
        Curve = '0:3,1:5,3:8,10:16,25:32,50:55,100:85,200:115,400:150,700:190,1000:230,2000:320,5000:450,10000:560,20000:650,30000:700'
        UpperHysteresis = '10000:4000,50000:10000,100000:16000,200000:28000,400000:45000'
        LowerHysteresis = '10000:3000,50000:7000,100000:12000,200000:20000,400000:35000'
        MinDelta = 4000
        DefaultInterval = 1200
        MinInterval = 300
        MaxInterval = 5000
    }
    Outdoor = @{
        Description = 'Early bright ramp for daylight/outdoor readability; up to 900 nits HBM'
        Curve = '0:6,1:10,3:15,10:30,25:60,50:95,100:140,200:190,400:250,700:320,1000:400,2000:520,5000:680,10000:800,20000:880,30000:900'
        UpperHysteresis = '10000:6000,50000:14000,100000:22000,200000:40000,400000:65000'
        LowerHysteresis = '10000:4000,50000:9000,100000:16000,200000:28000,400000:50000'
        MinDelta = 6000
        DefaultInterval = 900
        MinInterval = 300
        MaxInterval = 3500
    }
}

if ([string]::IsNullOrEmpty($BackupPath)) {
    if ([string]::IsNullOrEmpty($env:ProgramData)) {
        $BackupPath = 'C:\ProgramData\CaihongDailyPolish\AdaptiveBrightness_backup.json'
    } else {
        $BackupPath = Join-Path $env:ProgramData 'CaihongDailyPolish\AdaptiveBrightness_backup.json'
    }
}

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

function Get-RegValueSnapshot {
    param([string]$Path, [string]$Name)
    $snap = @{ Exists = $false; Kind = ''; String = ''; Dword = 0; Base64 = '' }
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $snap }
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        try {
            $kind = $key.GetValueKind($Name)
        } catch {
            return $snap
        }
        $val = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        $snap.Exists = $true
        $snap.Kind = $kind.ToString()
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
            $snap.String = [string]$val
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
            $snap.Dword = [int]$val
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::Binary) {
            if ($null -ne $val) {
                $snap.Base64 = [Convert]::ToBase64String([byte[]]$val)
            }
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
            $snap.String = [string]$val
        } else {
            $snap.String = [string]$val
        }
    } catch {
    }
    return $snap
}

function Get-RegDword {
    param([string]$Path, [string]$Name)
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $null }
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        $v = $key.GetValue($Name, $null)
        if ($null -eq $v) { return $null }
        return [int]$v
    } catch {
        return $null
    }
}

function Set-RegDword {
    param([string]$Path, [string]$Name, [int]$Value)
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    New-ItemProperty -Path $Path -Name $Name -Value $Value -PropertyType DWord -Force -ErrorAction Stop | Out-Null
}

function Get-ServiceQuickState {
    param([string]$Name)
    $st = @{ Exists = $false; State = ''; StartMode = '' }
    try {
        $filter = "Name='" + $Name + "'"
        $w = Get-CimInstance -ClassName Win32_Service -Filter $filter -ErrorAction Stop
        if ($null -ne $w) {
            $st.Exists = $true
            $st.State = [string]$w.State
            $st.StartMode = [string]$w.StartMode
        }
    } catch {
    }
    return $st
}

function Get-PowerSettingRegKey {
    param([string]$Guid)
    return ('HKLM:\SYSTEM\CurrentControlSet\Control\Power\PowerSettings\' + $script:VideoSubGuid + '\' + $Guid)
}

function Get-AllPowerSchemeGuids {
    if ($null -ne $script:CachedSchemes) { return $script:CachedSchemes }
    $list = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    $emptyGuid = '00000000-0000-0000-0000-000000000000'
    # 1. Parse GUIDs from powercfg /list (locale-independent GUID regex).
    try {
        $out = (& powercfg.exe /list 2>&1 | Out-String)
        foreach ($m in [regex]::Matches($out, '[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}')) {
            $g = $m.Value.ToLowerInvariant()
            if ($g -eq $emptyGuid) { continue }
            if (-not $seen.ContainsKey($g)) {
                $seen[$g] = $true
                $list.Add($g)
            }
        }
    } catch {
    }
    # 2. Also enumerate saved schemes from the registry in case powercfg /list is filtered.
    try {
        $root = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
        if (Test-Path -LiteralPath $root) {
            foreach ($k in @(Get-ChildItem -LiteralPath $root -ErrorAction SilentlyContinue)) {
                $n = [string]$k.PSChildName
                if ($n -match '^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$') {
                    $g = $n.ToLowerInvariant()
                    if ($g -ne $emptyGuid -and (-not $seen.ContainsKey($g))) {
                        $seen[$g] = $true
                        $list.Add($g)
                    }
                }
            }
        }
    } catch {
    }
    # SCHEME_CURRENT is always included (tested first) so the active plan is
    # updated even if powercfg /list output could not be parsed.
    $result = New-Object System.Collections.Generic.List[string]
    $result.Add('SCHEME_CURRENT')
    foreach ($g in $list) { $result.Add($g) }
    $script:CachedSchemes = $result.ToArray()
    return $script:CachedSchemes
}

function Get-PowerSettingState {
    param(
        [string]$Guid,
        [string]$Scheme = 'SCHEME_CURRENT'
    )
    $st = @{ Available = $false; Ac = $null; Dc = $null; HasAc = $false; HasDc = $false; Raw = '' }
    $sub = $script:VideoSubGuid
    # Prefer power scheme registry values (locale-independent).
    try {
        $schemesRoot = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
        $target = ''
        if ($Scheme -eq 'SCHEME_CURRENT') {
            if (Test-Path -LiteralPath $schemesRoot) {
                $target = [string](Get-ItemProperty -LiteralPath $schemesRoot -Name 'ActivePowerScheme' -ErrorAction Stop).ActivePowerScheme
            }
        } else {
            $target = $Scheme
        }
        if (-not [string]::IsNullOrEmpty($target)) {
            $settingPath = $schemesRoot + '\' + $target + '\' + $sub + '\' + $Guid
            $acVal = Get-RegDword -Path $settingPath -Name 'ACSettingIndex'
            $dcVal = Get-RegDword -Path $settingPath -Name 'DCSettingIndex'
            if ($null -ne $acVal) { $st.Ac = [int]$acVal; $st.HasAc = $true }
            if ($null -ne $dcVal) { $st.Dc = [int]$dcVal; $st.HasDc = $true }
            if ($null -ne $st.Ac -or $null -ne $st.Dc) {
                $st.Available = $true
                $st.Raw = ("registry target=" + $target)
                return $st
            }
        }
    } catch {
    }
    # Fallback: parse English powercfg output (locale dependent).
    try {
        $out = (& powercfg.exe /query $Scheme SUB_VIDEO $Guid 2>&1 | Out-String)
        $st.Raw = $out
        if ($out -match 'Current AC Power Setting Index:\s+0x([0-9A-Fa-f]+)') {
            $st.Ac = [Convert]::ToInt32($Matches[1], 16)
            $st.HasAc = $true
        }
        if ($out -match 'Current DC Power Setting Index:\s+0x([0-9A-Fa-f]+)') {
            $st.Dc = [Convert]::ToInt32($Matches[1], 16)
            $st.HasDc = $true
        }
        if ($null -ne $st.Ac -or $null -ne $st.Dc) { $st.Available = $true }
    } catch {
    }
    return $st
}

function Get-AdaptiveBrightnessPowerState {
    param([string]$Guid)
    return (Get-PowerSettingState -Guid $Guid -Scheme 'SCHEME_CURRENT')
}

function Get-AllSchemesPowerSnapshot {
    param([string]$SettingGuid)
    $snap = @{}
    foreach ($sg in @(Get-AllPowerSchemeGuids)) {
        if ($sg -eq 'SCHEME_CURRENT') { continue }
        $st = Get-PowerSettingState -Guid $SettingGuid -Scheme $sg
        $snap[$sg] = @{
            HasAc = [bool]$st.HasAc
            HasDc = [bool]$st.HasDc
            Ac = $st.Ac
            Dc = $st.Dc
        }
    }
    return $snap
}

function Restore-PowerSettingSnapshot {
    param([string]$SettingGuid, [object]$SnapObj)
    $applied = 0
    $failed = 0
    if ($null -eq $SnapObj) { return @{ Ok = $true; Applied = 0; Failed = 0 } }
    $schemesRoot = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
    foreach ($prop in $SnapObj.PSObject.Properties) {
        $scheme = [string]$prop.Name
        $vals = $prop.Value
        if ($null -eq $vals) { continue }
        $acVal = $null
        $dcVal = $null
        $hasAc = $false
        $hasDc = $false
        $acProp = $vals.PSObject.Properties['Ac']
        $dcProp = $vals.PSObject.Properties['Dc']
        $hasAcProp = $vals.PSObject.Properties['HasAc']
        $hasDcProp = $vals.PSObject.Properties['HasDc']
        if ($null -ne $acProp -and $null -ne $acProp.Value) { $acVal = [int]$acProp.Value }
        if ($null -ne $dcProp -and $null -ne $dcProp.Value) { $dcVal = [int]$dcProp.Value }
        if ($null -ne $hasAcProp) { $hasAc = [bool]$hasAcProp.Value }
        if ($null -ne $hasDcProp) { $hasDc = [bool]$hasDcProp.Value }
        $settingPath = $schemesRoot + '\' + $scheme + '\' + $script:VideoSubGuid + '\' + $SettingGuid
        if ($hasAc -and $null -ne $acVal) {
            $null = & powercfg.exe /setacvalueindex $scheme SUB_VIDEO $SettingGuid ([string]$acVal) 2>&1 | Out-String
            if ($LASTEXITCODE -eq 0) { $applied++ } else { $failed++ }
        } elseif ($null -ne $hasAcProp -and (-not $hasAc)) {
            # Originally absent: remove the value created by powercfg so the
            # scheme inherits its default again.
            try {
                if (Test-Path -LiteralPath $settingPath) {
                    $key = Get-Item -LiteralPath $settingPath -ErrorAction Stop
                    if ($null -ne $key.GetValue('ACSettingIndex', $null)) {
                        Remove-ItemProperty -Path $settingPath -Name 'ACSettingIndex' -ErrorAction Stop
                        $applied++
                    }
                }
            } catch {
                $failed++
            }
        }
        if ($hasDc -and $null -ne $dcVal) {
            $null = & powercfg.exe /setdcvalueindex $scheme SUB_VIDEO $SettingGuid ([string]$dcVal) 2>&1 | Out-String
            if ($LASTEXITCODE -eq 0) { $applied++ } else { $failed++ }
        } elseif ($null -ne $hasDcProp -and (-not $hasDc)) {
            try {
                if (Test-Path -LiteralPath $settingPath) {
                    $key = Get-Item -LiteralPath $settingPath -ErrorAction Stop
                    if ($null -ne $key.GetValue('DCSettingIndex', $null)) {
                        Remove-ItemProperty -Path $settingPath -Name 'DCSettingIndex' -ErrorAction Stop
                        $applied++
                    }
                }
            } catch {
                $failed++
            }
        }
    }
    return @{ Ok = ($failed -eq 0); Applied = $applied; Failed = $failed }
}

function Set-PowerSettingAllSchemes {
    param([string]$SettingGuid, [int]$AcValue, [int]$DcValue)
    $schemes = @(Get-AllPowerSchemeGuids)
    $failed = 0
    $okCount = 0
    foreach ($sg in $schemes) {
        $outAc = (& powercfg.exe /setacvalueindex $sg SUB_VIDEO $SettingGuid ([string]$AcValue) 2>&1 | Out-String)
        $rcAc = $LASTEXITCODE
        $outDc = (& powercfg.exe /setdcvalueindex $sg SUB_VIDEO $SettingGuid ([string]$DcValue) 2>&1 | Out-String)
        $rcDc = $LASTEXITCODE
        if ($rcAc -eq 0 -and $rcDc -eq 0) {
            $okCount++
        } else {
            $failed++
            Add-Result 'WARN' ("powercfg set {0} on scheme {1} failed (rc={2}/{3}) {4} {5}" -f $SettingGuid, $sg, $rcAc, $rcDc, $outAc.Trim(), $outDc.Trim())
        }
    }
    $outAct = (& powercfg.exe /setactive SCHEME_CURRENT 2>&1 | Out-String)
    $rcAct = $LASTEXITCODE
    return @{
        Ok = ($failed -eq 0 -and $rcAct -eq 0)
        Failed = $failed
        OkCount = $okCount
        Count = $schemes.Count
        ActivateRc = $rcAct
        ActivateOut = $outAct.Trim()
    }
}

function Test-PowerSettingAllSchemes {
    param([string]$SettingGuid, [int]$ExpectAc, [int]$ExpectDc)
    $schemes = @(Get-AllPowerSchemeGuids)
    $mismatches = @()
    $checked = 0
    foreach ($sg in $schemes) {
        $st = Get-PowerSettingState -Guid $SettingGuid -Scheme $sg
        if ($sg -eq 'SCHEME_CURRENT' -and (-not $st.Available)) { continue }
        $checked++
        if ($st.Ac -ne $ExpectAc -or $st.Dc -ne $ExpectDc) {
            $mismatches += ("{0}: AC={1} DC={2}" -f $sg, [string]$st.Ac, [string]$st.Dc)
        }
    }
    return @{ Ok = ($mismatches.Count -eq 0 -and $checked -gt 0); Checked = $checked; Mismatches = $mismatches }
}

function Convert-CurveStringToPoints {
    param([string]$Curve)
    $pts = @()
    foreach ($part in ($Curve -split ',')) {
        $p = $part.Trim()
        if ($p -eq '') { continue }
        if ($p -match '^(\d+)\s*:\s*(\d+)$') {
            $pts += [PSCustomObject]@{ Lux = [int]$Matches[1]; Nits = [int]$Matches[2] }
        } else {
            throw ("Invalid curve point '{0}' (expected lux:nits)" -f $p)
        }
    }
    if ($pts.Count -lt 2) {
        throw 'Curve needs at least 2 points'
    }
    $lastLux = -1
    foreach ($pt in $pts) {
        if ($pt.Lux -le $lastLux) {
            throw ("Curve lux values must be strictly increasing (got {0} after {1})" -f $pt.Lux, $lastLux)
        }
        if ($pt.Nits -lt 0 -or $pt.Nits -gt 9000) {
            throw ("Curve nits {0} out of range 0..9000" -f $pt.Nits)
        }
        $lastLux = $pt.Lux
    }
    return $pts
}

function Convert-PointsToAlrBytes {
    param([object[]]$Points, [int]$Baseline)
    $bytes = New-Object System.Collections.Generic.List[byte]
    foreach ($pt in $Points) {
        $pct = [int][Math]::Round(([double]$pt.Nits / [double]$Baseline) * 100.0)
        if ($pct -lt 1) { $pct = 1 }
        if ($pct -gt 150) { $pct = 150 }
        $pctBytes = [System.BitConverter]::GetBytes([uint32]$pct)
        $luxBytes = [System.BitConverter]::GetBytes([uint32]$pt.Lux)
        foreach ($b in $pctBytes) { $bytes.Add($b) }
        foreach ($b in $luxBytes) { $bytes.Add($b) }
    }
    return $bytes.ToArray()
}

function Get-AlrPercentPreview {
    param([object[]]$Points, [int]$Baseline)
    $items = @()
    foreach ($pt in $Points) {
        $pct = [int][Math]::Round(([double]$pt.Nits / [double]$Baseline) * 100.0)
        if ($pct -lt 1) { $pct = 1 }
        if ($pct -gt 150) { $pct = 150 }
        $items += ("{0}lx={1}%" -f $pt.Lux, $pct)
    }
    return ($items -join ',')
}

function Get-AlsDeviceInfo {
    $found = @()
    try {
        $devs = Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop | Where-Object {
            ($_.DeviceID -match 'CAIH0008') -or ($_.DeviceID -match 'QcomSensors') -or ($_.Name -match 'QcomSensors')
        }
        foreach ($d in $devs) {
            $found += ("{0} [{1}] status={2}" -f $d.Name, $d.DeviceID, $d.Status)
        }
    } catch {
    }
    return $found
}

function Test-JsonProperty {
    param([object]$Obj, [string]$Name)
    if ($null -eq $Obj) { return $false }
    $prop = $Obj.PSObject.Properties[$Name]
    return ($null -ne $prop)
}

function ConvertTo-PsRegPath {
    param([string]$NativePath)
    if ([string]::IsNullOrEmpty($NativePath)) { return '' }
    $p = $NativePath
    $idx = $p.IndexOf('Registry::')
    if ($idx -ge 0) { $p = $p.Substring($idx + 10) }
    if ($p -match '^HKEY_LOCAL_MACHINE\\(.*)$') { return ('HKLM:\' + $Matches[1]) }
    if ($p -match '^HKEY_CURRENT_USER\\(.*)$') { return ('HKCU:\' + $Matches[1]) }
    return $p
}

function Get-FeatureTestControlEntries {
    $entries = @()
    $seen = @{}
    $candidateDirs = @()
    # 1. Display adapter class instances: ...\Control\Class\{4d36e968-...}\0000..000N
    try {
        if (Test-Path -LiteralPath $script:DisplayClassKey) {
            foreach ($k in @(Get-ChildItem -LiteralPath $script:DisplayClassKey -ErrorAction SilentlyContinue)) {
                if ([string]$k.PSChildName -match '^\d{4}$') {
                    $native = [string]$k.PSPath
                    if ($native -eq '') { $native = [string]$k.Name }
                    $p = ConvertTo-PsRegPath -NativePath $native
                    if ($p -ne '') { $candidateDirs += $p }
                }
            }
        }
    } catch {
    }
    # 2. Per-adapter video keys: ...\Control\Video\{adapter-guid}\0000..000N
    try {
        if (Test-Path -LiteralPath $script:VideoClassRoot) {
            foreach ($adapter in @(Get-ChildItem -LiteralPath $script:VideoClassRoot -ErrorAction SilentlyContinue)) {
                try {
                    foreach ($k in @(Get-ChildItem -LiteralPath $adapter.PSPath -ErrorAction SilentlyContinue)) {
                        if ([string]$k.PSChildName -match '^\d{4}$') {
                            $native = [string]$k.PSPath
                            if ($native -eq '') { $native = [string]$k.Name }
                            $p = ConvertTo-PsRegPath -NativePath $native
                            if ($p -ne '') { $candidateDirs += $p }
                        }
                    }
                } catch {
                }
            }
        }
    } catch {
    }
    foreach ($dir in $candidateDirs) {
        $keyLower = $dir.ToLowerInvariant()
        if ($seen.ContainsKey($keyLower)) { continue }
        $seen[$keyLower] = $true
        $snap = Get-RegValueSnapshot -Path $dir -Name $script:FeatureTestControlName
        if ($snap.Exists) {
            $entries += @{
                Path = $dir
                Name = $script:FeatureTestControlName
                Snap = $snap
            }
        }
    }
    return $entries
}

function Get-NewBackupSectionsV2 {
    $sections = @{
        PowerSnapshots = @{
            AdaptBright = (Get-AllSchemesPowerSnapshot -SettingGuid $script:AbGuid)
            DimAfter = (Get-AllSchemesPowerSnapshot -SettingGuid $script:DimAfterGuid)
        }
        Cabc = @{
            GraphicsDriversKey = $script:GraphicsDriversKey
            CabcOption = (Get-RegValueSnapshot -Path $script:GraphicsDriversKey -Name 'CABCOption')
            FeatureTestControls = @(Get-FeatureTestControlEntries)
            # Snapshot for -Restore / -CheckOnly only; normal runs never disable
            # DisplayEnhancementService (Win11 brightness slider dependency).
            DisplayEnhancementService = (Get-ServiceQuickState -Name $script:CabcServiceName)
        }
    }
    return $sections
}

function Invoke-CabcDisable {
    # Content Adaptive Brightness Control (CABC) knobs, all reversible via backup:
    #   1. CABCOption under GraphicsDrivers (Windows 11 content-based brightness, 0 = off).
    #   2. FeatureTestControl bit 0x10 in existing display adapter driver keys
    #      (documented adaptive-contrast/DPST disable bit; other bits preserved).
    #   3. DisplayEnhancementService is PROTECTED and NEVER disabled or stopped:
    #      Windows 11 24H2/26100 needs this service for the taskbar Quick Settings
    #      brightness slider to stay interactive (disabling/stopping it greys out
    #      the brightness slider completely). If an older version of this script
    #      left it Disabled (or Stopped), restore StartMode=Manual (sc start=
    #      demand) and start it so the Win11 brightness slider recovers immediately.
    $optSnap = Get-RegValueSnapshot -Path $script:GraphicsDriversKey -Name 'CABCOption'
    try {
        if ($optSnap.Exists -and $optSnap.Kind -eq 'DWord' -and $optSnap.Dword -eq 0) {
            Add-Result 'OK' "CABC CABCOption already 0 (off)"
        } else {
            Set-RegDword -Path $script:GraphicsDriversKey -Name 'CABCOption' -Value 0
            $optAfter = Get-RegDword -Path $script:GraphicsDriversKey -Name 'CABCOption'
            if ($optAfter -eq 0) {
                Add-Result 'SET' ("CABC CABCOption set to 0 (off) at {0}; original state saved in backup" -f $script:GraphicsDriversKey)
            } else {
                Add-Result 'FAIL' "CABC CABCOption verify failed"
            }
        }
    } catch {
        Add-Result 'FAIL' ("CABC CABCOption update failed: " + $_.Exception.Message)
    }

    $ftcEntries = @(Get-FeatureTestControlEntries)
    if ($ftcEntries.Count -eq 0) {
        Add-Result 'INFO' "CABC FeatureTestControl: not present under display adapter keys (no change; state saved in backup)"
    } else {
        foreach ($e in $ftcEntries) {
            $path = [string]$e.Path
            $snap = $e.Snap
            if ([string]$snap.Kind -ne 'DWord') {
                Add-Result 'WARN' ("CABC FeatureTestControl at {0}: kind={1}, left untouched (non-destructive)" -f $path, $snap.Kind)
                continue
            }
            $val = [int]$snap.Dword
            if (($val -band $script:FeatureTestControlBit) -ne 0) {
                Add-Result 'OK' ("CABC FeatureTestControl at {0}: {1} (adaptive contrast disable bit 0x10 already set)" -f $path, $val)
            } else {
                $newVal = ($val -bor $script:FeatureTestControlBit)
                try {
                    Set-RegDword -Path $path -Name $script:FeatureTestControlName -Value $newVal
                    $after = Get-RegDword -Path $path -Name $script:FeatureTestControlName
                    if ($after -eq $newVal) {
                        Add-Result 'SET' ("CABC FeatureTestControl at {0}: {1} -> {2} (set bit 0x10; original saved in backup)" -f $path, $val, $newVal)
                    } else {
                        Add-Result 'FAIL' ("CABC FeatureTestControl verify mismatch at {0}" -f $path)
                    }
                } catch {
                    Add-Result 'FAIL' ("CABC FeatureTestControl update failed at {0}: {1}" -f $path, $_.Exception.Message)
                }
            }
        }
    }

    # DisplayEnhancementService protection / recovery: NEVER disable or stop it.
    # Win11 24H2/26100 requires DisplayEnhancementService for the taskbar Quick
    # Settings brightness slider; an older version of this script disabled it,
    # greying out the slider. Restore Manual (demand) and make sure it is Running.
    $svc = Get-ServiceQuickState -Name $script:CabcServiceName
    if (-not $svc.Exists) {
        Add-Result 'INFO' ("CABC helper service {0}: not installed (no change; state saved in backup)" -f $script:CabcServiceName)
        return
    }
    $svcRecovered = $false
    if ($svc.StartMode -eq 'Disabled') {
        $rCfg = Invoke-ServiceStartModeConfig -Name $script:CabcServiceName -ScStartValue 'demand' -ExpectedStartMode 'Manual'
        if ($rCfg.Ok) {
            $svcRecovered = $true
            Add-Result 'SET' ("CABC helper service {0}: StartMode Disabled -> Manual (demand) restored; Win11 Quick Settings brightness slider requires this service" -f $script:CabcServiceName)
        } else {
            Add-Result 'WARN' ("CABC helper service {0}: StartMode Disabled -> Manual restore failed ({1})" -f $script:CabcServiceName, $rCfg.Detail)
        }
    } elseif ($svc.StartMode -eq 'Manual') {
        Add-Result 'OK' ("CABC helper service {0}: StartMode=Manual kept enabled (Win11 Quick Settings brightness slider requires this service; never disabled)" -f $script:CabcServiceName)
    } else {
        Add-Result 'OK' ("CABC helper service {0}: StartMode={1} kept enabled (never disabled by this script)" -f $script:CabcServiceName, $svc.StartMode)
    }
    if ($svc.State -eq 'Running') {
        Add-Result 'OK' ("CABC helper service {0}: State=Running (Win11 Quick Settings brightness slider active)" -f $script:CabcServiceName)
    } else {
        $rRun = Invoke-ServiceEnsureRunning -Name $script:CabcServiceName
        if ($rRun.Ok) {
            $runVerb = 'started'
            if ($svcRecovered) { $runVerb = 'restored to Manual and started' }
            Add-Result 'SET' ("CABC helper service {0}: {1} ({2}); Win11 Quick Settings brightness slider stays interactive" -f $script:CabcServiceName, $runVerb, $rRun.Detail)
        } else {
            Add-Result 'WARN' ("CABC helper service {0}: could not be started ({1}); Win11 Quick Settings brightness slider may stay greyed out until it runs" -f $script:CabcServiceName, $rRun.Detail)
        }
    }
}

function Restore-ServiceSnapshot {
    param([string]$Name, [object]$Snap)
    if ($null -eq $Snap) { return }
    if (-not [bool]$Snap.Exists) { return }
    $scVal = 'demand'
    $expMode = 'Manual'
    if ($Snap.StartMode -eq 'Auto') { $scVal = 'auto'; $expMode = 'Auto' }
    elseif ($Snap.StartMode -eq 'Disabled') { $scVal = 'disabled'; $expMode = 'Disabled' }
    $rMode = Invoke-ServiceStartModeConfig -Name $Name -ScStartValue $scVal -ExpectedStartMode $expMode
    if ($rMode.Ok) {
        Add-Result 'SET' ("Service {0} start mode restored: {1}" -f $Name, $rMode.Detail)
    } else {
        Add-Result 'FAIL' ("Service {0} start mode restore failed: {1}" -f $Name, $rMode.Detail)
    }
    if ($Snap.State -eq 'Running') {
        $rRun = Invoke-ServiceEnsureRunning -Name $Name
        if ($rRun.Ok) { Add-Result 'SET' ("Service {0} started ({1})" -f $Name, $rRun.Detail) }
        else { Add-Result 'WARN' ("Service {0} could not be started ({1})" -f $Name, $rRun.Detail) }
    } elseif ($Snap.State -eq 'Stopped') {
        try { Stop-Service -Name $Name -Force -ErrorAction SilentlyContinue } catch { }
        Add-Result 'INFO' ("Service {0} restored to Stopped" -f $Name)
    }
}

function Add-MissingBackupSections {
    param([string]$Path)
    try {
        $b = Get-Content -LiteralPath $Path -Raw -ErrorAction Stop | ConvertFrom-Json
    } catch {
        return $false
    }
    if ($null -eq $b) { return $false }
    $v2 = Get-NewBackupSectionsV2
    $changed = $false
    $addedPowerSnapshots = $false
    if (-not (Test-JsonProperty -Obj $b -Name 'PowerSnapshots')) {
        $b | Add-Member -NotePropertyName 'PowerSnapshots' -NotePropertyValue $v2['PowerSnapshots'] -Force
        $addedPowerSnapshots = $true
        $changed = $true
    }
    if (-not (Test-JsonProperty -Obj $b -Name 'Cabc')) {
        $b | Add-Member -NotePropertyName 'Cabc' -NotePropertyValue $v2['Cabc'] -Force
        $changed = $true
    }
    if ($addedPowerSnapshots) {
        # Keep pre-first-run active-scheme ADAPTBRIGHT values from a v1 backup.
        try {
            $psHt = $b.PowerSnapshots
            $abHt = $psHt['AdaptBright']
            if ($null -ne $abHt) {
                $activeGuid = ''
                $root = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes'
                if (Test-Path -LiteralPath $root) {
                    $activeGuid = [string](Get-ItemProperty -LiteralPath $root -Name 'ActivePowerScheme' -ErrorAction Stop).ActivePowerScheme
                    $activeGuid = $activeGuid.ToLowerInvariant()
                }
                if ($activeGuid -ne '' -and $abHt.ContainsKey($activeGuid)) {
                    if ($null -ne $b.PowerAc) {
                        $abHt[$activeGuid]['Ac'] = [int]$b.PowerAc
                        $abHt[$activeGuid]['HasAc'] = $true
                    }
                    if ($null -ne $b.PowerDc) {
                        $abHt[$activeGuid]['Dc'] = [int]$b.PowerDc
                        $abHt[$activeGuid]['HasDc'] = $true
                    }
                }
            }
        } catch {
        }
    }
    if ($changed) {
        if (Test-JsonProperty -Obj $b -Name 'Version') {
            try { $b.Version = 2 } catch { }
        } else {
            $b | Add-Member -NotePropertyName 'Version' -NotePropertyValue 2 -Force
        }
        try {
            $json = $b | ConvertTo-Json -Depth 10
            Set-Content -LiteralPath $Path -Value $json -Encoding UTF8 -ErrorAction Stop
        } catch {
            return $false
        }
    }
    return $true
}

function New-AdaptiveBrightnessBackup {
    param([string]$Path)
    $v2 = Get-NewBackupSectionsV2
    $backup = @{
        Version = 2
        CreatedAt = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
        RegKey = $script:AbRegKey
        RegValues = @{}
        PowerAttr = (Get-RegValueSnapshot -Path $script:PowerSettingsKey -Name 'Attributes')
        PowerAc = $null
        PowerDc = $null
        Services = @{}
        PowerSnapshots = $v2['PowerSnapshots']
        Cabc = $v2['Cabc']
    }
    $pwr = Get-AdaptiveBrightnessPowerState -Guid $script:AbGuid
    if ($null -ne $pwr.Ac) { $backup.PowerAc = [int]$pwr.Ac }
    if ($null -ne $pwr.Dc) { $backup.PowerDc = [int]$pwr.Dc }
    foreach ($n in $script:ManagedRegNames) {
        $backup.RegValues[$n] = Get-RegValueSnapshot -Path $script:AbRegKey -Name $n
    }
    foreach ($svc in $script:SensorServices) {
        $backup.Services[$svc] = Get-ServiceQuickState -Name $svc
    }
    $dir = Split-Path -Parent $Path
    if (-not [string]::IsNullOrEmpty($dir)) {
        if (-not (Test-Path -LiteralPath $dir)) {
            New-Item -ItemType Directory -Path $dir -Force -ErrorAction Stop | Out-Null
        }
    }
    $json = $backup | ConvertTo-Json -Depth 10
    Set-Content -LiteralPath $Path -Value $json -Encoding UTF8 -ErrorAction Stop
}

function Restore-OneRegValue {
    param([string]$Path, [string]$Name, [object]$Snap)
    if ($null -eq $Snap) { return $true }
    $exists = [bool]$Snap.Exists
    if (-not $exists) {
        try {
            if (Test-Path -LiteralPath $Path) {
                $key = Get-Item -LiteralPath $Path -ErrorAction Stop
                if ($key.GetValue($Name, $null) -ne $null) {
                    Remove-ItemProperty -Path $Path -Name $Name -ErrorAction Stop
                }
            }
            return $true
        } catch {
            return $false
        }
    }
    try {
        if (-not (Test-Path -LiteralPath $Path)) {
            New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
        }
        $kind = [string]$Snap.Kind
        if ($kind -eq 'String') {
            New-ItemProperty -Path $Path -Name $Name -Value ([string]$Snap.String) -PropertyType String -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'ExpandString') {
            New-ItemProperty -Path $Path -Name $Name -Value ([string]$Snap.String) -PropertyType ExpandString -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'DWord') {
            New-ItemProperty -Path $Path -Name $Name -Value ([int]$Snap.Dword) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'Binary') {
            $bytes = [Convert]::FromBase64String([string]$Snap.Base64)
            New-ItemProperty -Path $Path -Name $Name -Value $bytes -PropertyType Binary -Force -ErrorAction Stop | Out-Null
        } else {
            Add-Result 'WARN' ("Restore: unsupported kind '{0}' for {1}" -f $kind, $Name)
            return $false
        }
        return $true
    } catch {
        return $false
    }
}

function Invoke-ServiceStartModeConfig {
    param([string]$Name, [string]$ScStartValue, [string]$ExpectedStartMode)
    $out = (& sc.exe config $Name ('start=') $ScStartValue 2>&1 | Out-String)
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        return @{ Ok = $false; Detail = ("sc.exe config rc={0} {1}" -f $rc, $out.Trim()) }
    }
    $st = Get-ServiceQuickState -Name $Name
    $ok = ($st.StartMode -eq $ExpectedStartMode)
    return @{ Ok = $ok; Detail = ("StartMode={0}" -f $st.StartMode) }
}

function Invoke-ServiceEnsureRunning {
    param([string]$Name)
    $st = Get-ServiceQuickState -Name $Name
    if (-not $st.Exists) { return @{ Ok = $false; Detail = 'service not found' } }
    if ($st.State -eq 'Running') { return @{ Ok = $true; Detail = 'already Running' } }
    try {
        Start-Service -Name $Name -ErrorAction Stop
    } catch {
        $null = & sc.exe start $Name 2>&1 | Out-String
        Start-Sleep -Milliseconds 600
    }
    $st2 = Get-ServiceQuickState -Name $Name
    return @{ Ok = ($st2.State -eq 'Running'); Detail = ("State={0}" -f $st2.State) }
}

# --- 1. Environment / privilege ---
$script:IsAdmin = [bool](Test-IsAdmin)
Write-Section "1. Environment"
if ($script:ModeConflict) {
    Add-Result 'FAIL' "-Enable and -Disable (-ManualOnly) are mutually exclusive; choose one mode"
}
if ($script:DoRestore) {
    Add-Result 'INFO' "Requested mode: RESTORE (from backup JSON)"
} elseif ($script:CheckOnly) {
    if ($script:ModeDisable) {
        Add-Result 'INFO' "Requested action: DISABLE / MANUAL-ONLY (read-only audit; no changes will be made)"
    } elseif ($script:ModeEnable) {
        Add-Result 'INFO' "Requested action: ENABLE (read-only audit; no changes will be made)"
    } else {
        Add-Result 'INFO' "Requested action: CALIBRATE (read-only audit; no changes will be made)"
    }
} elseif ($script:ModeDisable) {
    Add-Result 'INFO' "Requested mode: DISABLE / MANUAL-ONLY (ADAPTBRIGHT 0/0 + Dim display after 0/0 on all schemes + CABC knobs; DisplayEnhancementService kept/restored Manual + Running for the Win11 brightness slider)"
} elseif ($script:ModeEnable) {
    Add-Result 'INFO' "Requested mode: ENABLE (curve calibration + ADAPTBRIGHT 1/1 on all schemes)"
} else {
    Add-Result 'INFO' "Requested mode: CALIBRATE (curve calibration; current ADAPTBRIGHT ON/OFF state preserved)"
}
if ($script:IsAdmin) {
    Add-Result 'OK' "Administrator privileges: present"
} elseif ($script:CheckOnly) {
    Add-Result 'INFO' "Administrator privileges: not elevated (-CheckOnly audit still runs read-only)"
} else {
    Add-Result 'FAIL' "Administrator privileges required to modify services/registry/powercfg. Re-run from an elevated Windows PowerShell."
}
Add-Result 'INFO' ("Host: {0} | OS: {1} | PowerShell: {2}" -f $env:COMPUTERNAME, [System.Environment]::OSVersion.VersionString, $PSVersionTable.PSVersion.ToString())

$panelInfo = 'unknown'
try {
    $vcs = @(Get-CimInstance Win32_VideoController -ErrorAction Stop)
    foreach ($vc in $vcs) {
        if ($vc.CurrentHorizontalResolution -and $vc.CurrentVerticalResolution) {
            $panelInfo = ("{0} | mode {1}x{2} @{3}Hz" -f $vc.Name, $vc.CurrentHorizontalResolution, $vc.CurrentVerticalResolution, $vc.CurrentRefreshRate)
        } else {
            $panelInfo = ("{0} | driver {1}" -f $vc.Name, $vc.DriverVersion)
        }
    }
} catch {
}
Add-Result 'INFO' ("Display/GPU: {0} (panel spec: 3000x2120 144Hz IPS, 600 nits typ, 900 nits peak HBM)" -f $panelInfo)

# --- 2. ALS / sensor devices & services ---
Write-Section "2. ALS Device and Sensor Services"
$alsDevices = @(Get-AlsDeviceInfo)
if ($alsDevices.Count -gt 0) {
    foreach ($dev in $alsDevices) {
        Add-Result 'OK' ("ALS/sensor PnP: {0}" -f $dev)
    }
} else {
    Add-Result 'WARN' "No CAIH0008 / QcomSensors PnP device found (install/start QcomSensors v3.0.1.0 ALS driver)"
}

foreach ($svc in $script:SensorServices) {
    $st = Get-ServiceQuickState -Name $svc
    if (-not $st.Exists) {
        Add-Result 'WARN' ("Service {0}: not found" -f $svc)
        continue
    }
    if ($st.StartMode -eq 'Disabled') {
        if ($script:CheckOnly -or $script:DoRestore -or $script:ModeDisable -or $script:ModeConflict) {
            Add-Result 'WARN' ("Service {0}: StartMode=Disabled State={1}" -f $svc, $st.State)
        } else {
            Add-Result 'WARN' ("Service {0}: StartMode=Disabled State={1} (will be set to Manual when applied)" -f $svc, $st.State)
        }
    } elseif ($st.State -eq 'Running') {
        Add-Result 'OK' ("Service {0}: StartMode={1} State=Running" -f $svc, $st.StartMode)
    } else {
        Add-Result 'INFO' ("Service {0}: StartMode={1} State={2}" -f $svc, $st.StartMode, $st.State)
    }
}

# --- 3. Current Adaptive Brightness power setting & registry ---
Write-Section "3. Current Adaptive Brightness State"
$pwrState = Get-AdaptiveBrightnessPowerState -Guid $script:AbGuid
if ($pwrState.Available) {
    $acTxt = 'unknown'
    $dcTxt = 'unknown'
    if ($null -ne $pwrState.Ac) { $acTxt = [string]$pwrState.Ac }
    if ($null -ne $pwrState.Dc) { $dcTxt = [string]$pwrState.Dc }
    if ($pwrState.Ac -eq 1 -and $pwrState.Dc -eq 1) {
        Add-Result 'OK' ("Power ADAPTBRIGHT ({0}): AC={1} DC={2} (Windows adaptive brightness ON)" -f $script:AbGuid, $acTxt, $dcTxt)
    } elseif ($pwrState.Ac -eq 0 -and $pwrState.Dc -eq 0) {
        Add-Result 'OK' ("Power ADAPTBRIGHT ({0}): AC={1} DC={2} (Windows adaptive brightness OFF / manual)" -f $script:AbGuid, $acTxt, $dcTxt)
    } else {
        Add-Result 'INFO' ("Power ADAPTBRIGHT ({0}): AC={1} DC={2} (mixed state)" -f $script:AbGuid, $acTxt, $dcTxt)
    }
} else {
    Add-Result 'WARN' ("Power ADAPTBRIGHT ({0}): unable to query via powercfg (setting may be hidden/unsupported)" -f $script:AbGuid)
}

# Per-scheme ADAPTBRIGHT audit (catches a non-active plan silently re-enabling it).
$allSchemes = @(Get-AllPowerSchemeGuids)
$abOnSchemes = 0
$abOffSchemes = 0
$abMixedSchemes = 0
$abRealCount = 0
foreach ($sg in $allSchemes) {
    if ($sg -eq 'SCHEME_CURRENT') { continue }
    $abRealCount++
    $stS = Get-PowerSettingState -Guid $script:AbGuid -Scheme $sg
    if ($stS.Available) {
        if ($stS.Ac -eq 1 -and $stS.Dc -eq 1) {
            $abOnSchemes++
            Add-Result 'INFO' ("ADAPTBRIGHT scheme {0}: AC={1} DC={2} (ON)" -f $sg, [string]$stS.Ac, [string]$stS.Dc)
        } elseif ($stS.Ac -eq 0 -and $stS.Dc -eq 0) {
            $abOffSchemes++
            Add-Result 'INFO' ("ADAPTBRIGHT scheme {0}: AC={1} DC={2} (OFF)" -f $sg, [string]$stS.Ac, [string]$stS.Dc)
        } else {
            $abMixedSchemes++
            Add-Result 'INFO' ("ADAPTBRIGHT scheme {0}: AC={1} DC={2} (mixed)" -f $sg, [string]$stS.Ac, [string]$stS.Dc)
        }
    } else {
        $abMixedSchemes++
        Add-Result 'INFO' ("ADAPTBRIGHT scheme {0}: not present / unsupported" -f $sg)
    }
}
Add-Result 'INFO' ("ADAPTBRIGHT all schemes: {0} scheme(s), ON(1/1)={1}, OFF(0/0)={2}, mixed/absent={3}" -f $abRealCount, $abOnSchemes, $abOffSchemes, $abMixedSchemes)
if ($abRealCount -gt 1 -and $abOnSchemes -gt 0 -and $abOffSchemes -gt 0) {
    Add-Result 'WARN' "ADAPTBRIGHT differs between power schemes; switching plans can silently toggle Windows Adaptive Brightness (use -Disable or -Enable to align all schemes)"
}

# Display auto-dimming (VIDEODIM: Dim display after, seconds; 0 = never dim early).
$dimState = Get-PowerSettingState -Guid $script:DimAfterGuid -Scheme 'SCHEME_CURRENT'
$dimActiveNonZero = 0
foreach ($sg in $allSchemes) {
    if ($sg -eq 'SCHEME_CURRENT') { continue }
    $dS = Get-PowerSettingState -Guid $script:DimAfterGuid -Scheme $sg
    if ($dS.Available -and (($dS.Ac -ne 0) -or ($dS.Dc -ne 0))) { $dimActiveNonZero++ }
}
if ($dimState.Available) {
    if ($dimState.Ac -eq 0 -and $dimState.Dc -eq 0) {
        Add-Result 'OK' ("Power VIDEODIM/Dim display after ({0}): AC={1} DC={2} (never dim early)" -f $script:DimAfterGuid, [string]$dimState.Ac, [string]$dimState.Dc)
    } else {
        Add-Result 'INFO' ("Power VIDEODIM/Dim display after ({0}): AC={1} DC={2} (non-zero allows early dimming; -Disable sets 0/0)" -f $script:DimAfterGuid, [string]$dimState.Ac, [string]$dimState.Dc)
    }
} else {
    Add-Result 'INFO' ("Power VIDEODIM/Dim display after ({0}): not available through active scheme registry/powercfg" -f $script:DimAfterGuid)
}
if ($dimActiveNonZero -gt 0) {
    Add-Result 'WARN' ("VIDEODIM: {0} power scheme(s) have non-zero Dim display after; use -Disable to clear all schemes" -f $dimActiveNonZero)
}
$dimBrState = Get-PowerSettingState -Guid $script:DimBrightnessGuid -Scheme 'SCHEME_CURRENT'
if ($dimBrState.Available) {
    Add-Result 'INFO' ("Power Dimmed display brightness ({0}): AC={1} DC={2} (applies only when Dim display after fires)" -f $script:DimBrightnessGuid, [string]$dimBrState.Ac, [string]$dimBrState.Dc)
}

# Content Adaptive Brightness (CABC) audit: CABCOption, FeatureTestControl,
# DisplayEnhancementService (protected: never disabled/stopped, because Win11
# 24H2/26100 greys out the taskbar Quick Settings brightness slider if it is).
$cabcOptSnap = Get-RegValueSnapshot -Path $script:GraphicsDriversKey -Name 'CABCOption'
if ($cabcOptSnap.Exists) {
    if ([string]$cabcOptSnap.Kind -eq 'DWord') {
        Add-Result 'INFO' ("CABC CABCOption: {0} at {1}" -f $cabcOptSnap.Dword, $script:GraphicsDriversKey)
    } else {
        Add-Result 'INFO' ("CABC CABCOption: present (Kind={0}) at {1}" -f $cabcOptSnap.Kind, $script:GraphicsDriversKey)
    }
} else {
    Add-Result 'INFO' "CABC CABCOption: <unset> (default OS policy)"
}
$ftcAudit = @(Get-FeatureTestControlEntries)
if ($ftcAudit.Count -eq 0) {
    Add-Result 'INFO' "CABC FeatureTestControl: not present under display adapter registry keys"
} else {
    foreach ($e in $ftcAudit) {
        $snapF = $e.Snap
        if ([string]$snapF.Kind -eq 'DWord') {
            $bitTxt = 'clear'
            if (($snapF.Dword -band $script:FeatureTestControlBit) -ne 0) { $bitTxt = 'set (adaptive contrast disabled)' }
            Add-Result 'INFO' ("CABC FeatureTestControl: {0} = {1} (bit 0x10 {2})" -f $e.Path, $snapF.Dword, $bitTxt)
        } else {
            Add-Result 'INFO' ("CABC FeatureTestControl: {0} = <Kind {1}, non-DWORD>" -f $e.Path, $snapF.Kind)
        }
    }
}
$cabcSvcAudit = Get-ServiceQuickState -Name $script:CabcServiceName
if (-not $cabcSvcAudit.Exists) {
    Add-Result 'INFO' ("CABC helper service {0}: not installed" -f $script:CabcServiceName)
} elseif ($cabcSvcAudit.StartMode -eq 'Disabled') {
    Add-Result 'WARN' ("CABC helper service {0}: StartMode=Disabled State={1} (BREAKS Win11 24H2+ taskbar Quick Settings brightness slider: slider is greyed out; -Disable/-ManualOnly restores Manual + Running, or use -Restore)" -f $script:CabcServiceName, $cabcSvcAudit.State)
} elseif ($cabcSvcAudit.State -eq 'Running') {
    Add-Result 'OK' ("CABC helper service {0}: StartMode={1} State=Running (required for Win11 Quick Settings brightness slider; never disabled by this script)" -f $script:CabcServiceName, $cabcSvcAudit.StartMode)
} else {
    Add-Result 'INFO' ("CABC helper service {0}: StartMode={1} State={2} (not disabled, kept enabled; -Disable/-ManualOnly ensures it is Running)" -f $script:CabcServiceName, $cabcSvcAudit.StartMode, $cabcSvcAudit.State)
}

$attrNow = Get-RegDword -Path $script:PowerSettingsKey -Name 'Attributes'
if ($null -eq $attrNow) {
    Add-Result 'INFO' "Power setting Attributes: not present (default visible)"
} elseif ($attrNow -eq 1) {
    if ($script:ModeDisable) {
        Add-Result 'WARN' "Power setting Attributes=1 (hidden)"
    } else {
        Add-Result 'WARN' "Power setting Attributes=1 (hidden); apply runs powercfg -ATTRIB_HIDE"
    }
} else {
    Add-Result 'OK' ("Power setting Attributes={0} (visible)" -f $attrNow)
}

if (-not (Test-Path -LiteralPath $script:AbRegKey)) {
    Add-Result 'INFO' ("AdaptiveDisplayBrightness key not present yet: {0}" -f $script:AbRegKey)
} else {
    $curCurveSnap = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'AutobrightnessLuxToNitsCurve'
    if ($curCurveSnap.Exists) {
        Add-Result 'INFO' ("Current AutobrightnessLuxToNitsCurve: {0}" -f $curCurveSnap.String)
    } else {
        Add-Result 'INFO' "Current AutobrightnessLuxToNitsCurve: <unset>"
    }
    $curAlrSnap = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'ALRPoints'
    if ($curAlrSnap.Exists) {
        $curLen = 0
        if (-not [string]::IsNullOrEmpty($curAlrSnap.Base64)) { $curLen = ([Convert]::FromBase64String($curAlrSnap.Base64)).Length }
        Add-Result 'INFO' ("Current ALRPoints: present ({0} bytes, Kind={1})" -f $curLen, $curAlrSnap.Kind)
    } else {
        Add-Result 'INFO' "Current ALRPoints: <unset>"
    }
}

$backupExists = Test-Path -LiteralPath $BackupPath
if ($backupExists) {
    Add-Result 'INFO' ("Rollback backup: present at {0}" -f $BackupPath)
} else {
    Add-Result 'INFO' ("Rollback backup: not created yet (will be written to {0})" -f $BackupPath)
}

# --- 4. Restore path ---
if ($script:DoRestore) {
    Write-Section "4. Restore from Backup"
    if (-not $backupExists) {
        Add-Result 'FAIL' ("Backup file not found: {0}" -f $BackupPath)
    } elseif ($script:CheckOnly) {
        Add-Result 'SKIP' "Restore skipped because -CheckOnly was specified"
    } elseif (-not $script:IsAdmin) {
        Add-Result 'FAIL' "Restore requires Administrator privileges"
    } else {
        try {
            $b = Get-Content -LiteralPath $BackupPath -Raw -ErrorAction Stop | ConvertFrom-Json
            $regOk = 0
            $regFail = 0
            if ($null -ne $b.RegValues) {
                foreach ($prop in $b.RegValues.PSObject.Properties) {
                    $okR = Restore-OneRegValue -Path $script:AbRegKey -Name $prop.Name -Snap $prop.Value
                    if ($okR) { $regOk++ } else { $regFail++ }
                }
            }
            if ($regFail -eq 0) {
                Add-Result 'SET' ("Registry values restored: {0}" -f $regOk)
            } else {
                Add-Result 'FAIL' ("Registry restore: {0} ok, {1} failed" -f $regOk, $regFail)
            }
            $attrOk = Restore-OneRegValue -Path $script:PowerSettingsKey -Name 'Attributes' -Snap $b.PowerAttr
            if ($attrOk) {
                Add-Result 'SET' "Power setting Attributes restored"
            } else {
                Add-Result 'FAIL' "Power setting Attributes restore failed"
            }

            if ($null -ne $b.Services) {
                foreach ($prop in $b.Services.PSObject.Properties) {
                    Restore-ServiceSnapshot -Name $prop.Name -Snap $prop.Value
                }
            }

            $psSnap = $null
            if (Test-JsonProperty -Obj $b -Name 'PowerSnapshots') { $psSnap = $b.PowerSnapshots }
            $restoredAbValues = 0
            if ($null -ne $psSnap -and (Test-JsonProperty -Obj $psSnap -Name 'AdaptBright')) {
                $rAb = Restore-PowerSettingSnapshot -SettingGuid $script:AbGuid -SnapObj $psSnap.AdaptBright
                $restoredAbValues = [int]$rAb.Applied
                if ($rAb.Ok -and $rAb.Applied -gt 0) {
                    Add-Result 'SET' ("Power ADAPTBRIGHT restored on saved power schemes ({0} AC/DC values)" -f $rAb.Applied)
                } elseif ($rAb.Ok) {
                    Add-Result 'INFO' "Power ADAPTBRIGHT: no saved per-scheme values in backup"
                } else {
                    Add-Result 'FAIL' ("Power ADAPTBRIGHT per-scheme restore failed: {0} of {1} value(s) failed" -f $rAb.Failed, ($rAb.Applied + $rAb.Failed))
                }
            }
            if ($null -ne $psSnap -and (Test-JsonProperty -Obj $psSnap -Name 'DimAfter')) {
                $rDim = Restore-PowerSettingSnapshot -SettingGuid $script:DimAfterGuid -SnapObj $psSnap.DimAfter
                if ($rDim.Ok -and $rDim.Applied -gt 0) {
                    Add-Result 'SET' ("Power VIDEODIM/Dim display after restored on saved power schemes ({0} AC/DC values)" -f $rDim.Applied)
                } elseif ($rDim.Ok) {
                    Add-Result 'INFO' "Power VIDEODIM/Dim display after: no saved per-scheme values in backup"
                } else {
                    Add-Result 'FAIL' ("Power VIDEODIM/Dim display after restore failed: {0} of {1} value(s) failed" -f $rDim.Failed, ($rDim.Applied + $rDim.Failed))
                }
            }

            if (Test-JsonProperty -Obj $b -Name 'Cabc') {
                $cabcB = $b.Cabc
                if ($null -ne $cabcB) {
                    if (Test-JsonProperty -Obj $cabcB -Name 'CabcOption') {
                        $okOpt = Restore-OneRegValue -Path $script:GraphicsDriversKey -Name 'CABCOption' -Snap $cabcB.CabcOption
                        if ($okOpt) { Add-Result 'SET' "CABC CABCOption restored" }
                        else { Add-Result 'FAIL' "CABC CABCOption restore failed" }
                    }
                    if (Test-JsonProperty -Obj $cabcB -Name 'FeatureTestControls') {
                        $ftcList = @($cabcB.FeatureTestControls)
                        if ($ftcList.Count -gt 0) {
                            $ftcOk = 0
                            $ftcFail = 0
                            foreach ($entry in $ftcList) {
                                if ($null -eq $entry -or $null -eq $entry.Snap) { continue }
                                if ([string]$entry.Snap.Kind -ne 'DWord') { continue }
                                $okF = Restore-OneRegValue -Path ([string]$entry.Path) -Name ([string]$entry.Name) -Snap $entry.Snap
                                if ($okF) { $ftcOk++ } else { $ftcFail++ }
                            }
                            if ($ftcFail -eq 0 -and $ftcOk -gt 0) {
                                Add-Result 'SET' ("CABC FeatureTestControl values restored: {0}" -f $ftcOk)
                            } elseif ($ftcFail -eq 0) {
                                Add-Result 'INFO' "CABC FeatureTestControl: no DWORD values to restore"
                            } else {
                                Add-Result 'FAIL' ("CABC FeatureTestControl restore: {0} ok, {1} failed" -f $ftcOk, $ftcFail)
                            }
                        }
                    }
                    if (Test-JsonProperty -Obj $cabcB -Name 'DisplayEnhancementService') {
                        # Rollback only: -Disable/-ManualOnly never disables this service
                        # (Win11 24H2+ greys out the Quick Settings brightness slider).
                        Restore-ServiceSnapshot -Name $script:CabcServiceName -Snap $cabcB.DisplayEnhancementService
                    }
                }
            }

            if ($restoredAbValues -eq 0) {
                $rcAc = 0
                $rcDc = 0
                $rcAct = 0
                if ($null -ne $b.PowerAc) {
                    $null = & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_VIDEO $script:AbGuid ([string]([int]$b.PowerAc)) 2>&1 | Out-String
                    $rcAc = $LASTEXITCODE
                }
                if ($null -ne $b.PowerDc) {
                    $null = & powercfg.exe /setdcvalueindex SCHEME_CURRENT SUB_VIDEO $script:AbGuid ([string]([int]$b.PowerDc)) 2>&1 | Out-String
                    $rcDc = $LASTEXITCODE
                }
                $null = & powercfg.exe /setactive SCHEME_CURRENT 2>&1 | Out-String
                $rcAct = $LASTEXITCODE
                if ($rcAc -eq 0 -and $rcDc -eq 0 -and $rcAct -eq 0) {
                    Add-Result 'SET' ("Power ADAPTBRIGHT restored: AC={0} DC={1}" -f [string]$b.PowerAc, [string]$b.PowerDc)
                } else {
                    Add-Result 'FAIL' ("powercfg restore failed (rc={0}/{1}/{2})" -f $rcAc, $rcDc, $rcAct)
                }
            } else {
                $null = & powercfg.exe /setactive SCHEME_CURRENT 2>&1 | Out-String
                if ($LASTEXITCODE -eq 0) {
                    Add-Result 'SET' "Active power scheme re-applied after per-scheme restore"
                } else {
                    Add-Result 'WARN' "Active power scheme re-apply returned non-zero after per-scheme restore"
                }
            }
        } catch {
            Add-Result 'FAIL' ("Restore failed: " + $_.Exception.Message)
        }
    }
}

# --- 5. Resolve curve & plan ---
Write-Section "5. Calibration Plan"
$curveValid = $true
if ($script:ModeDisable) {
    Add-Result 'INFO' "-Disable/-ManualOnly mode: curve calibration skipped; disabling Windows Adaptive Brightness and display auto-dimming, turning off CABC knobs (CABCOption=0, FeatureTestControl bit 0x10) while keeping DisplayEnhancementService enabled (Manual + Running) for the Win11 brightness slider"
} else {
    $profileCfg = $script:Profiles[$Profile]
    $curveString = [string]$profileCfg.Curve
    $curveSource = ("Profile={0}" -f $Profile)
    if (-not [string]::IsNullOrWhiteSpace($CustomCurve)) {
        $curveString = $CustomCurve.Trim()
        $curveSource = ("CustomCurve (using {0} hysteresis/transition tuning)" -f $Profile)
    }
    $curvePoints = @()
    try {
        $curvePoints = @(Convert-CurveStringToPoints -Curve $curveString)
    } catch {
        $curveValid = $false
        Add-Result 'FAIL' ("Curve validation failed: " + $_.Exception.Message)
    }
    if ($curveValid) {
        $normalizedCurve = (($curvePoints | ForEach-Object { "{0}:{1}" -f $_.Lux, $_.Nits }) -join ',')
        $alrBytes = Convert-PointsToAlrBytes -Points $curvePoints -Baseline $BaselineNits
        $alrPreview = Get-AlrPercentPreview -Points $curvePoints -Baseline $BaselineNits
        Add-Result 'INFO' ("Curve source: {0} ({1} points, baseline {2} nits)" -f $curveSource, $curvePoints.Count, $BaselineNits)
        Add-Result 'INFO' ("Curve: {0}" -f $profileCfg.Description)
        Add-Result 'INFO' ("AutobrightnessLuxToNitsCurve: {0}" -f $normalizedCurve)
        Add-Result 'INFO' ("ALRPoints ({0} bytes, LE u32 [percent][lux]): {1}" -f $alrBytes.Length, $alrPreview)
        Add-Result 'INFO' ("Hysteresis upper={0} lower={1}" -f $profileCfg.UpperHysteresis, $profileCfg.LowerHysteresis)
        Add-Result 'INFO' ("Transition minDelta={0}mNits default={1}ms min={2}ms max={3}ms" -f $profileCfg.MinDelta, $profileCfg.DefaultInterval, $profileCfg.MinInterval, $profileCfg.MaxInterval)
    }
}

# --- 6. Apply path ---
if (-not $script:DoRestore -and -not $script:CheckOnly -and -not $script:ModeConflict -and $curveValid) {
    Write-Section "6. Apply Adaptive Brightness Configuration"
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' "Apply skipped: Administrator privileges required"
    } else {
        # 6.1 Backup once before any modification (v2 adds all-scheme + CABC snapshots).
        if (-not $backupExists) {
            try {
                New-AdaptiveBrightnessBackup -Path $BackupPath
                if (Test-Path -LiteralPath $BackupPath) {
                    Add-Result 'SET' ("Created rollback backup (v2): {0}" -f $BackupPath)
                } else {
                    Add-Result 'FAIL' "Backup file was not written; aborting registry/service changes"
                }
            } catch {
                Add-Result 'FAIL' ("Backup failed: " + $_.Exception.Message)
            }
        } else {
            $backupReady = Add-MissingBackupSections -Path $BackupPath
            if ($backupReady) {
                Add-Result 'OK' ("Existing rollback backup kept and verified: {0}" -f $BackupPath)
            } else {
                Add-Result 'FAIL' ("Existing rollback backup could not be read/updated: {0}; aborting changes" -f $BackupPath)
            }
        }

        if ($script:Counts['FAIL'] -eq 0) {
            if ($script:ModeDisable) {
                # 6.2D Disable ADAPTBRIGHT on ALL power schemes (AC=0 DC=0).
                $setAbOff = Set-PowerSettingAllSchemes -SettingGuid $script:AbGuid -AcValue 0 -DcValue 0
                if ($setAbOff.Ok) {
                    Add-Result 'SET' ("powercfg ADAPTBRIGHT: AC=0 DC=0 applied on all {0} scheme target(s), active scheme re-applied" -f $setAbOff.Count)
                } else {
                    Add-Result 'FAIL' ("powercfg ADAPTBRIGHT disable failed ({0} scheme target(s) failed, activate rc={1}) {2}" -f $setAbOff.Failed, $setAbOff.ActivateRc, $setAbOff.ActivateOut)
                }
                $verifyAbOff = Test-PowerSettingAllSchemes -SettingGuid $script:AbGuid -ExpectAc 0 -ExpectDc 0
                if ($verifyAbOff.Ok) {
                    Add-Result 'OK' ("Verified ADAPTBRIGHT AC=0 DC=0 on all {0} scheme target(s)" -f $verifyAbOff.Checked)
                } else {
                    Add-Result 'FAIL' ("Verified ADAPTBRIGHT mismatch on {0}/{1} scheme target(s): {2}" -f $verifyAbOff.Mismatches.Count, $verifyAbOff.Checked, ($verifyAbOff.Mismatches -join '; '))
                }

                # 6.3D Display Auto-Dimming: Dim display after (VIDEODIM) = 0 = never dim early, on ALL schemes.
                $setDimOff = Set-PowerSettingAllSchemes -SettingGuid $script:DimAfterGuid -AcValue 0 -DcValue 0
                if ($setDimOff.Ok) {
                    Add-Result 'SET' ("powercfg VIDEODIM (Dim display after): AC=0 DC=0 applied on all {0} scheme target(s), active scheme re-applied" -f $setDimOff.Count)
                } else {
                    Add-Result 'FAIL' ("powercfg VIDEODIM disable failed ({0} scheme target(s) failed, activate rc={1}) {2}" -f $setDimOff.Failed, $setDimOff.ActivateRc, $setDimOff.ActivateOut)
                }
                $verifyDimOff = Test-PowerSettingAllSchemes -SettingGuid $script:DimAfterGuid -ExpectAc 0 -ExpectDc 0
                if ($verifyDimOff.Ok) {
                    Add-Result 'OK' ("Verified VIDEODIM/Dim display after AC=0 DC=0 on all {0} scheme target(s)" -f $verifyDimOff.Checked)
                } else {
                    Add-Result 'FAIL' ("Verified VIDEODIM mismatch on {0}/{1} scheme target(s): {2}" -f $verifyDimOff.Mismatches.Count, $verifyDimOff.Checked, ($verifyDimOff.Mismatches -join '; '))
                }

                # 6.4D Content Adaptive Brightness checks/tweaks (all originals saved in backup).
                Invoke-CabcDisable
            } else {
                # 6.2 Registry curve (default calibration and -Enable).
                try {
                    if (-not (Test-Path -LiteralPath $script:AbRegKey)) {
                        New-Item -Path $script:AbRegKey -Force -ErrorAction Stop | Out-Null
                    }
                    New-ItemProperty -Path $script:AbRegKey -Name 'AutobrightnessLuxToNitsCurve' -Value $normalizedCurve -PropertyType String -Force -ErrorAction Stop | Out-Null
                    New-ItemProperty -Path $script:AbRegKey -Name 'UpperBrightnessHysteresisLut' -Value ([string]$profileCfg.UpperHysteresis) -PropertyType String -Force -ErrorAction Stop | Out-Null
                    New-ItemProperty -Path $script:AbRegKey -Name 'LowerBrightnessHysteresisLut' -Value ([string]$profileCfg.LowerHysteresis) -PropertyType String -Force -ErrorAction Stop | Out-Null
                    Set-RegDword -Path $script:AbRegKey -Name 'MinBrightnessTransitionNitDelta' -Value ([int]$profileCfg.MinDelta)
                    Set-RegDword -Path $script:AbRegKey -Name 'DefaultBrightnessTransitionInterval' -Value ([int]$profileCfg.DefaultInterval)
                    Set-RegDword -Path $script:AbRegKey -Name 'MinBrightnessTransitionInterval' -Value ([int]$profileCfg.MinInterval)
                    Set-RegDword -Path $script:AbRegKey -Name 'MaxBrightnessTransitionInterval' -Value ([int]$profileCfg.MaxInterval)
                    New-ItemProperty -Path $script:AbRegKey -Name 'ALRPoints' -Value ([byte[]]$alrBytes) -PropertyType Binary -Force -ErrorAction Stop | Out-Null
                    Set-RegDword -Path $script:AbRegKey -Name 'ALRCurveVersion' -Value 2

                    # Read back & verify.
                    $vCurve = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'AutobrightnessLuxToNitsCurve'
                    $vAlr = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'ALRPoints'
                    $vVer = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'ALRCurveVersion'
                    $vDelta = Get-RegValueSnapshot -Path $script:AbRegKey -Name 'MinBrightnessTransitionNitDelta'
                    $expectB64 = [Convert]::ToBase64String([byte[]]$alrBytes)
                    if ($vCurve.Exists -and $vCurve.String -eq $normalizedCurve) {
                        Add-Result 'SET' "AutobrightnessLuxToNitsCurve written and verified (REG_SZ)"
                    } else {
                        Add-Result 'FAIL' "AutobrightnessLuxToNitsCurve verify mismatch"
                    }
                    if ($vAlr.Exists -and $vAlr.Kind -eq 'Binary' -and $vAlr.Base64 -eq $expectB64) {
                        Add-Result 'SET' ("ALRPoints written and verified (REG_BINARY, {0} bytes)" -f $alrBytes.Length)
                    } else {
                        Add-Result 'FAIL' "ALRPoints verify mismatch"
                    }
                    if ($vVer.Exists -and $vVer.Dword -eq 2) {
                        Add-Result 'SET' "ALRCurveVersion=2 verified"
                    } else {
                        Add-Result 'FAIL' "ALRCurveVersion verify mismatch"
                    }
                    if ($vDelta.Exists -and $vDelta.Dword -eq [int]$profileCfg.MinDelta) {
                        Add-Result 'SET' ("Hysteresis LUTs and transition DWORDs verified (MinDelta={0}mNits)" -f $vDelta.Dword)
                    } else {
                        Add-Result 'FAIL' "Transition DWORD verify mismatch"
                    }
                } catch {
                    Add-Result 'FAIL' ("Registry apply failed: " + $_.Exception.Message)
                }

                # 6.3 Sensor services.
                foreach ($svc in $script:SensorServices) {
                    $stBefore = Get-ServiceQuickState -Name $svc
                    if (-not $stBefore.Exists) {
                        Add-Result 'WARN' ("Service {0} not installed; skipped" -f $svc)
                        continue
                    }
                    if ($stBefore.StartMode -ne 'Manual') {
                        $rCfg = Invoke-ServiceStartModeConfig -Name $svc -ScStartValue 'demand' -ExpectedStartMode 'Manual'
                        if ($rCfg.Ok) {
                            Add-Result 'SET' ("Service {0}: StartMode {1} -> Manual" -f $svc, $stBefore.StartMode)
                        } else {
                            Add-Result 'FAIL' ("Service {0}: StartMode change failed ({1})" -f $svc, $rCfg.Detail)
                        }
                    } else {
                        Add-Result 'OK' ("Service {0}: StartMode={1}" -f $svc, $stBefore.StartMode)
                    }
                    if ($svc -eq 'SensrSvc') {
                        $rRun = Invoke-ServiceEnsureRunning -Name $svc
                        if ($rRun.Ok) {
                            Add-Result 'SET' ("Service {0}: {1}" -f $svc, $rRun.Detail)
                        } else {
                            Add-Result 'FAIL' ("Service {0}: start failed ({1})" -f $svc, $rRun.Detail)
                        }
                    }
                }

                # 6.4 Unhide the ADAPTBRIGHT power setting toggle.
                $outHide = (& powercfg.exe /attributes SUB_VIDEO $script:AbGuid -ATTRIB_HIDE 2>&1 | Out-String)
                $rcHide = $LASTEXITCODE
                $attrAfter = Get-RegDword -Path $script:PowerSettingsKey -Name 'Attributes'
                if ($attrAfter -eq 1) {
                    try {
                        Set-RegDword -Path $script:PowerSettingsKey -Name 'Attributes' -Value 2
                        $attrAfter = Get-RegDword -Path $script:PowerSettingsKey -Name 'Attributes'
                    } catch {
                    }
                }
                if ($rcHide -eq 0 -and $attrAfter -ne 1) {
                    Add-Result 'SET' ("Power setting unhidden (powercfg rc=0, Attributes={0})" -f $attrAfter)
                } else {
                    Add-Result 'FAIL' ("Power setting visibility failed (powercfg rc={0}, Attributes={1}) {2}" -f $rcHide, $attrAfter, $outHide.Trim())
                }

                # 6.5 ADAPTBRIGHT AC/DC: -Enable writes 1/1 on ALL schemes; default PRESERVES current state.
                if ($script:ModeEnable) {
                    $setAbOn = Set-PowerSettingAllSchemes -SettingGuid $script:AbGuid -AcValue 1 -DcValue 1
                    if ($setAbOn.Ok) {
                        Add-Result 'SET' ("powercfg ADAPTBRIGHT: AC=1 DC=1 applied on all {0} scheme target(s), active scheme re-applied" -f $setAbOn.Count)
                    } else {
                        Add-Result 'FAIL' ("powercfg ADAPTBRIGHT enable failed ({0} scheme target(s) failed, activate rc={1}) {2}" -f $setAbOn.Failed, $setAbOn.ActivateRc, $setAbOn.ActivateOut)
                    }
                    $verifyAbOn = Test-PowerSettingAllSchemes -SettingGuid $script:AbGuid -ExpectAc 1 -ExpectDc 1
                    if ($verifyAbOn.Ok) {
                        Add-Result 'OK' ("Verified ADAPTBRIGHT AC=1 DC=1 on all {0} scheme target(s)" -f $verifyAbOn.Checked)
                    } else {
                        Add-Result 'FAIL' ("Verified ADAPTBRIGHT mismatch on {0}/{1} scheme target(s): {2}" -f $verifyAbOn.Mismatches.Count, $verifyAbOn.Checked, ($verifyAbOn.Mismatches -join '; '))
                    }
                } else {
                    $pwrAfter = Get-AdaptiveBrightnessPowerState -Guid $script:AbGuid
                    if ($pwrAfter.Available) {
                        Add-Result 'OK' ("ADAPTBRIGHT state preserved (not forced): AC={0} DC={1} (use -Enable or -Disable to change)" -f $pwrAfter.Ac, $pwrAfter.Dc)
                    } else {
                        Add-Result 'WARN' "Unable to re-query ADAPTBRIGHT via powercfg after apply (state was not modified)"
                    }
                }
            }
        }
    }
} elseif (-not $script:DoRestore -and $script:ModeConflict) {
    Add-Result 'SKIP' "Apply skipped: -Enable and -Disable are mutually exclusive"
} elseif (-not $script:DoRestore -and $script:CheckOnly) {
    Add-Result 'SKIP' "Check-only mode: no registry, service, powercfg or backup changes were made"
}

# --- 7. Summary ---
Write-Section "7. Summary"
Write-Host ("Counts: OK={0}  SET={1}  WARN={2}  FAIL={3}  INFO={4}  SKIP={5}" -f `
    $script:Counts['OK'], $script:Counts['SET'], $script:Counts['WARN'], `
    $script:Counts['FAIL'], $script:Counts['INFO'], $script:Counts['SKIP'])
if ($script:DoRestore) {
    Write-Host "Mode: RESTORE (from backup JSON)."
} elseif ($script:CheckOnly) {
    if ($script:ModeDisable) {
        Write-Host "Mode: CHECK-ONLY (read-only audit; -Disable/-ManualOnly would disable ADAPTBRIGHT + display auto-dimming + CABC knobs, while keeping/restoring DisplayEnhancementService Manual + Running for the Win11 brightness slider)."
    } elseif ($script:ModeEnable) {
        Write-Host "Mode: CHECK-ONLY (read-only audit; -Enable would write curve + enable ADAPTBRIGHT AC=1 DC=1 on all schemes)."
    } else {
        Write-Host "Mode: CHECK-ONLY (read-only audit)."
    }
} elseif ($script:ModeConflict) {
    Write-Host "Mode: INVALID (-Enable and -Disable are mutually exclusive)."
} elseif ($script:ModeDisable) {
    Write-Host "Mode: DISABLE / MANUAL-ONLY (ADAPTBRIGHT=0/0 + VIDEODIM=0/0 on all schemes + CABC knobs; DisplayEnhancementService protected Manual + Running)."
} elseif ($script:ModeEnable) {
    Write-Host ("Mode: ENABLE (Profile={0}; curve written + ADAPTBRIGHT AC=1 DC=1 on all schemes)." -f $Profile)
} else {
    Write-Host ("Mode: CALIBRATE (Profile={0}; curve written, current ADAPTBRIGHT ON/OFF state preserved)." -f $Profile)
}
Write-Host "Notes:"
Write-Host "  - Default (no -Enable/-Disable): calibrates the 16-point OPD2404 curve + hysteresis and unhides the toggle,"
Write-Host "    but PRESERVES the current ADAPTBRIGHT ON/OFF state instead of forcing Windows Adaptive Brightness ON."
Write-Host "  - Use -Enable to write the curve AND set ADAPTBRIGHT AC=1 DC=1 on every power scheme."
Write-Host "  - Use -Disable (alias -ManualOnly) to set ADAPTBRIGHT AC=0 DC=0 and VIDEODIM/Dim display after AC=0 DC=0"
Write-Host "    on every power scheme (never dim early), and to turn off Content Adaptive Brightness (CABCOption=0,"
Write-Host "    FeatureTestControl bit 0x10); all original values/states are saved in backup."
Write-Host "  - DisplayEnhancementService is NEVER disabled or stopped (Win11 24H2/26100 needs it for the taskbar Quick"
Write-Host "    Settings brightness slider; disabling it greys out the slider). If an older script version left it"
Write-Host "    disabled, -Disable/-ManualOnly restores StartMode=Manual (demand) and starts it so the slider recovers."
Write-Host "  - Windows 11 uses AutobrightnessLuxToNitsCurve (lux:nits) when nits brightness control is available;"
Write-Host "    ALRPoints (percent curve, ALRCurveVersion=2) is written as a legacy percentage-based fallback."
Write-Host "  - If brightness does not react, confirm QcomSensors ALS (ACPI\CAIH0008) is present and SensrSvc is Running;"
Write-Host "    a reboot or disabling/re-enabling Adaptive Brightness in Settings > System > Display can reload the curve."
Write-Host "  - Rollback: run this script with -Restore (elevated) to restore the pre-first-run state."

if ($script:Counts['FAIL'] -gt 0) {
    exit 1
}
exit 0