<#
.SYNOPSIS
    Windows 11 ARM64 OnePlus Pad Pro (OPD2404 / SM8650 / caihong) Modern Standby (S0ix) Optimizer.

.DESCRIPTION
    Audits and (optionally) hardens Modern Standby / S0 Low Power Idle behavior without touching any
    service and without enabling hibernate:
      1. Reads powercfg /a (confirms S0 Low Power Idle), powercfg /requests,
         powercfg /devicequery wake_armed, and powercfg /sleepstudy /xml /duration 3.
      2. Parses SleepStudy XML: ScenarioInstance / TopOffender nodes (Top DRIPS offenders) and the
         overnight drain rate in mWh/h and %/h.
      3. -Apply (Administrator, full JSON backup first):
         - SUB_NONE / CONNECTIVITYINSTANDBY: DC = 0 (no network wake during Modern Standby on battery);
           AC = 1 by default (configurable with -AcConnectivityStandby 0|1).
         - SUB_SLEEP / RTCWAKE AC = 0 DC = 0 (wake timers disabled).
         - HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Schedule\Maintenance\WakeUp = 0
           (Automatic Maintenance wake disabled).
         - WCN7850 Wi-Fi (qcwlan / FastConnect 7800): *WakeOnMagicPacket = 0, *WakeOnPattern = 0,
           wowEnable = 0 and Set-NetAdapterPowerManagement WoWLAN disabled. The WCN7850 PCIe ASPM
           opt-out under Enum\PCI\VEN_17CB&DEV_1107*\...\Device Parameters is NEVER modified; it is
           only read before/after and verified unchanged.
         - SUB_BUTTONS / LIDACTION AC = 1 DC = 1 (lid close = Sleep, never Hibernate).
         - SUB_SLEEP / STANDBYIDLE safe defaults (default 300 s AC / 120 s DC; 0 = never).
         - SUB_SLEEP / HIBERNATEIDLE AC = 0 DC = 0 (doze-to-hibernate disabled). Hibernate is NEVER
           enabled by this script (never runs 'powercfg /h on' and never writes HibernateEnabled).
      4. Protected services are audited read-only and NEVER disabled, stopped or reconfigured:
         DisplayEnhancementService, SensrSvc, SensorService, CaihongPogo.
      5. -Restore writes every recorded power setting and registry value back from the JSON backup,
         including deleting values that did not exist before -Apply.

.PARAMETER CheckOnly
    Read-only audit (default when no mode switch is given). Does not modify power settings,
    registry values, or services. SleepStudy XML is generated to a temporary file and deleted.

.PARAMETER Apply
    Apply all Modern Standby hardening settings. Requires Administrator. Creates the JSON backup
    BEFORE changing anything; re-running -Apply keeps the original pre-apply snapshot.

.PARAMETER Restore
    Restore every recorded setting from the JSON backup. Requires Administrator.

.PARAMETER BackupPath
    JSON backup path (default C:\ProgramData\CaihongDailyPolish\ModernStandby_backup.json).

.PARAMETER AcConnectivityStandby
    Target for SUB_NONE / CONNECTIVITYINSTANDBY on AC while plugged in: 1 = enabled (default),
    0 = disabled. On DC the value is always set to 0.

.PARAMETER StandbyIdleAcSeconds
    Target STANDBYIDLE (standby idle timeout, seconds) on AC. Default 300. 0 means never.

.PARAMETER StandbyIdleDcSeconds
    Target STANDBYIDLE (standby idle timeout, seconds) on DC. Default 120. 0 means never.

.EXAMPLE
    .\OptimizeModernStandby.ps1 -CheckOnly
    .\OptimizeModernStandby.ps1 -Apply
    .\OptimizeModernStandby.ps1 -Apply -AcConnectivityStandby 0
    .\OptimizeModernStandby.ps1 -Restore
    .\OptimizeModernStandby.ps1 -Restore -BackupPath D:\temp\ModernStandby_backup.json
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Apply,
    [switch]$Restore,
    [string]$BackupPath = 'C:\ProgramData\CaihongDailyPolish\ModernStandby_backup.json',
    [ValidateRange(0, 1)]
    [int]$AcConnectivityStandby = 1,
    [ValidateRange(0, 86400)]
    [int]$StandbyIdleAcSeconds = 300,
    [ValidateRange(0, 86400)]
    [int]$StandbyIdleDcSeconds = 120
)

$ErrorActionPreference = 'Continue'
$script:ScriptVersion = '1.0.0'
$script:BackupSchemaVersion = 1
$script:BackupPath = $BackupPath
$script:OptAcConnectivityStandby = $AcConnectivityStandby
$script:OptStandbyIdleAcSeconds = $StandbyIdleAcSeconds
$script:OptStandbyIdleDcSeconds = $StandbyIdleDcSeconds

$script:ModeCheckOnly = [bool]$CheckOnly
$script:ModeApply = [bool]$Apply
$script:ModeRestore = [bool]$Restore
$script:ModeConflict = (($script:ModeCheckOnly -and $script:ModeApply) -or ($script:ModeCheckOnly -and $script:ModeRestore) -or ($script:ModeApply -and $script:ModeRestore))
if ((-not $script:ModeCheckOnly) -and (-not $script:ModeApply) -and (-not $script:ModeRestore)) {
    $script:ModeCheckOnly = $true
}

$script:Counts = @{ PASS = 0; WARN = 0; FAIL = 0; INFO = 0 }

# --- Standard Windows power setting GUIDs (SUB_NONE / SUB_SLEEP / SUB_BUTTONS) ---
$script:SubNoneAlias = 'SUB_NONE'
$script:SubNoneGuid = 'fea3413e-7e05-4911-9a71-700331f1c294'
$script:ConnectivityStandbyAlias = 'CONNECTIVITYINSTANDBY'
$script:ConnectivityStandbyGuid = 'f15576e8-98b7-4186-b944-eafa664402d9'
$script:SubSleepAlias = 'SUB_SLEEP'
$script:SubSleepGuid = '238c9fa8-0aad-41ed-83f4-97be242c8f20'
$script:RtcWakeAlias = 'RTCWAKE'
$script:RtcWakeGuid = 'bd3b718a-0680-4d9d-8ab2-e1d2b4ac806d'
$script:StandbyIdleAlias = 'STANDBYIDLE'
$script:StandbyIdleGuid = '29f6c1db-86da-48c5-9fdb-f2b67b1f44da'
$script:HibernateIdleAlias = 'HIBERNATEIDLE'
$script:HibernateIdleGuid = '9d7815a6-7ee4-497e-8888-515a05f02364'
$script:SubButtonsAlias = 'SUB_BUTTONS'
$script:SubButtonsGuid = '4f971e89-eebd-4455-a8de-9e59040e7347'
$script:LidActionAlias = 'LIDACTION'
$script:LidActionGuid = '5ca83367-6e45-459f-a27b-476b1d01c936'

$script:MaintenanceKey = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Schedule\Maintenance'
$script:MaintenanceWakeName = 'WakeUp'
$script:NetClassKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}'
$script:PowerControlKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power'
$script:WcnPciBase = 'HKLM:\SYSTEM\CurrentControlSet\Enum\PCI'
$script:WcnPciParamsGuid = 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'

# Services that this script must NEVER disable, stop or reconfigure.
$script:ProtectedServices = @('DisplayEnhancementService', 'SensrSvc', 'SensorService', 'CaihongPogo')

$script:DrainWarnPercentPerHour = 2.0
$script:DrainWarnMWhPerHour = 300.0

function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('==== ' + $Title + ' ====')
}

function Add-Result {
    param(
        [ValidateSet('PASS', 'WARN', 'FAIL', 'INFO')]
        [string]$Level,
        [string]$Message
    )
    if ($script:Counts.ContainsKey($Level)) {
        $script:Counts[$Level] = [int]$script:Counts[$Level] + 1
    }
    Write-Host ('[' + $Level + '] ' + $Message)
}

function Test-IsAdministrator {
    try {
        $id = [Security.Principal.WindowsIdentity]::GetCurrent()
        $p = New-Object -TypeName Security.Principal.WindowsPrincipal -ArgumentList $id
        return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Invoke-NativeCommand {
    param(
        [string]$FilePath,
        [string[]]$Arguments
    )
    $res = [PSCustomObject]@{ ExitCode = -1; Lines = @(); Text = ''; Error = '' }
    $prevPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = & $FilePath @Arguments 2>&1
        $code = $LASTEXITCODE
        $lines = New-Object System.Collections.ArrayList
        foreach ($o in @($out)) {
            [void]$lines.Add([string]$o)
        }
        $res.ExitCode = [int]$code
        $res.Lines = @($lines)
        $res.Text = (@($lines) -join "`n")
    } catch {
        $res.Error = $_.Exception.Message
        $res.Text = $_.Exception.Message
    } finally {
        $ErrorActionPreference = $prevPref
    }
    return $res
}

function Get-ServiceStateSummary {
    param([string]$Name)
    try {
        $filter = "Name='" + $Name.Replace("'", "''") + "'"
        $svc = Get-CimInstance -ClassName Win32_Service -Filter $filter -ErrorAction Stop
        if ($null -eq $svc) { return $null }
        return [PSCustomObject]@{
            Name = [string]$svc.Name
            State = [string]$svc.State
            StartMode = [string]$svc.StartMode
        }
    } catch {
        return $null
    }
}

function Get-ActivePowerScheme {
    $res = [PSCustomObject]@{ Guid = ''; Name = '' }
    $r = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/getactivescheme')
    if (($r.ExitCode -eq 0) -and ($r.Lines.Count -gt 0)) {
        $m = [regex]::Match($r.Text, '([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})')
        if ($m.Success) { $res.Guid = $m.Groups[1].Value.ToLowerInvariant() }
        $m2 = [regex]::Match($r.Text, '\(([^()]+)\)\s*$')
        if ($m2.Success) { $res.Name = $m2.Groups[1].Value.Trim() }
    }
    return $res
}

function Get-PowerSettingSpecs {
    $specs = New-Object System.Collections.ArrayList
    [void]$specs.Add([PSCustomObject]@{ Id = 'ConnectivityInStandby'; Label = 'Connectivity In Standby (network wake during Modern Standby)'; SubGroupAlias = $script:SubNoneAlias; SubGroupGuid = $script:SubNoneGuid; SettingAlias = $script:ConnectivityStandbyAlias; SettingGuid = $script:ConnectivityStandbyGuid; TargetAc = $script:OptAcConnectivityStandby; TargetDc = 0 })
    [void]$specs.Add([PSCustomObject]@{ Id = 'RtcWake'; Label = 'Allow wake timers'; SubGroupAlias = $script:SubSleepAlias; SubGroupGuid = $script:SubSleepGuid; SettingAlias = $script:RtcWakeAlias; SettingGuid = $script:RtcWakeGuid; TargetAc = 0; TargetDc = 0 })
    [void]$specs.Add([PSCustomObject]@{ Id = 'LidAction'; Label = 'Lid close action (1 = Sleep)'; SubGroupAlias = $script:SubButtonsAlias; SubGroupGuid = $script:SubButtonsGuid; SettingAlias = $script:LidActionAlias; SettingGuid = $script:LidActionGuid; TargetAc = 1; TargetDc = 1 })
    [void]$specs.Add([PSCustomObject]@{ Id = 'StandbyIdle'; Label = 'Standby idle timeout (seconds)'; SubGroupAlias = $script:SubSleepAlias; SubGroupGuid = $script:SubSleepGuid; SettingAlias = $script:StandbyIdleAlias; SettingGuid = $script:StandbyIdleGuid; TargetAc = $script:OptStandbyIdleAcSeconds; TargetDc = $script:OptStandbyIdleDcSeconds })
    [void]$specs.Add([PSCustomObject]@{ Id = 'HibernateIdle'; Label = 'Hibernate idle timeout (doze-to-hibernate disabled)'; SubGroupAlias = $script:SubSleepAlias; SubGroupGuid = $script:SubSleepGuid; SettingAlias = $script:HibernateIdleAlias; SettingGuid = $script:HibernateIdleGuid; TargetAc = 0; TargetDc = 0 })
    return @($specs)
}

function Get-PowerSettingPair {
    param(
        [string]$SubGroupGuid,
        [string]$SettingGuid
    )
    $res = [PSCustomObject]@{ Ac = $null; Dc = $null; Found = $false; Error = '' }
    $r = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/query', 'SCHEME_CURRENT', $SubGroupGuid, $SettingGuid)
    if (($r.ExitCode -ne 0) -or ($r.Lines.Count -eq 0)) {
        $res.Error = ('powercfg /query failed (exit ' + [string]$r.ExitCode + ') ' + [string]$r.Error)
        return $res
    }
    try {
        $text = $r.Text
        $ac = $null
        $dc = $null
        $opts = [System.Text.RegularExpressions.RegexOptions]::IgnoreCase
        $mAc = [regex]::Match($text, 'Current AC Power Setting Index[^0-9a-fA-Fx]*0x([0-9a-fA-F]+)', $opts)
        $mDc = [regex]::Match($text, 'Current DC Power Setting Index[^0-9a-fA-Fx]*0x([0-9a-fA-F]+)', $opts)
        if ($mAc.Success) { $ac = [Convert]::ToInt32($mAc.Groups[1].Value, 16) }
        if ($mDc.Success) { $dc = [Convert]::ToInt32($mDc.Groups[1].Value, 16) }
        if (($null -eq $ac) -or ($null -eq $dc)) {
            $hex = [regex]::Matches($text, '0x([0-9a-fA-F]{1,8})')
            if ($hex.Count -ge 2) {
                if ($null -eq $ac) { $ac = [Convert]::ToInt32($hex[$hex.Count - 2].Groups[1].Value, 16) }
                if ($null -eq $dc) { $dc = [Convert]::ToInt32($hex[$hex.Count - 1].Groups[1].Value, 16) }
            }
        }
        $res.Ac = $ac
        $res.Dc = $dc
        if (($null -ne $ac) -and ($null -ne $dc)) { $res.Found = $true }
    } catch {
        $res.Error = $_.Exception.Message
    }
    return $res
}

function Set-PowerSettingValue {
    param(
        [ValidateSet('AC', 'DC')]
        [string]$Scope,
        [string]$SubGroupGuid,
        [string]$SettingGuid,
        [int]$Value
    )
    if ($Scope -eq 'AC') {
        & powercfg /setacvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value | Out-Null
    } else {
        & powercfg /setdcvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value | Out-Null
    }
    if ($LASTEXITCODE -ne 0) {
        throw ('powercfg failed (exit ' + [string]$LASTEXITCODE + ') setting ' + $SubGroupGuid + '/' + $SettingGuid + ' ' + $Scope + '=' + [string]$Value)
    }
}

function Sync-ActivePowerScheme {
    & powercfg /setactive SCHEME_CURRENT | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Write-Host ('[WARN] powercfg /setactive SCHEME_CURRENT returned exit code ' + [string]$LASTEXITCODE)
    }
}

function Get-RegistryValueSnapshot {
    param(
        [string]$Path,
        [string]$Name
    )
    $snap = [PSCustomObject]@{
        Path = $Path
        Name = $Name
        Exists = $false
        Kind = ''
        Value = $null
    }
    if (-not (Test-Path -LiteralPath $Path)) { return $snap }
    try {
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        foreach ($n in @($key.GetValueNames())) {
            if ([string]$n -ieq $Name) {
                $kindText = [string]$key.GetValueKind($Name)
                $raw = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                $snap.Exists = $true
                $snap.Kind = $kindText
                $snap.Value = $raw
                break
            }
        }
    } catch {
    }
    return $snap
}

function Test-RegistryValueMatchesDesired {
    param(
        $Snapshot,
        [string]$DesiredKind,
        $DesiredValue
    )
    if (-not [bool]$Snapshot.Exists) { return $false }
    $kind = [string]$Snapshot.Kind
    if ($DesiredKind -eq 'DWord') {
        if ($kind -ne 'DWord') { return $false }
        try {
            return ([int64]$Snapshot.Value -eq [int64]$DesiredValue)
        } catch {
            return $false
        }
    }
    if ($DesiredKind -eq 'String') {
        return (($kind -eq 'String') -and ([string]$Snapshot.Value -eq [string]$DesiredValue))
    }
    return ([string]$Snapshot.Value -eq [string]$DesiredValue)
}

function Set-RegistryDwordValue {
    param(
        [string]$Path,
        [string]$Name,
        [int]$Value
    )
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    New-ItemProperty -LiteralPath $Path -Name $Name -PropertyType DWord -Value $Value -Force -ErrorAction Stop | Out-Null
}

function Set-RegistryStringValue {
    param(
        [string]$Path,
        [string]$Name,
        [string]$Value
    )
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    New-ItemProperty -LiteralPath $Path -Name $Name -PropertyType String -Value $Value -Force -ErrorAction Stop | Out-Null
}

function Set-RegistryValueFromSnapshot {
    param($Snapshot)
    $path = [string]$Snapshot.Path
    $name = [string]$Snapshot.Name
    if (-not (Test-Path -LiteralPath $path)) {
        New-Item -Path $path -Force -ErrorAction Stop | Out-Null
    }
    if ([bool]$Snapshot.Exists) {
        $kind = [string]$Snapshot.Kind
        if ($kind -eq 'DWord') {
            New-ItemProperty -LiteralPath $path -Name $name -PropertyType DWord -Value ([int]$Snapshot.Value) -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'QWord') {
            New-ItemProperty -LiteralPath $path -Name $name -PropertyType QWord -Value ([int64]$Snapshot.Value) -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'ExpandString') {
            New-ItemProperty -LiteralPath $path -Name $name -PropertyType ExpandString -Value ([string]$Snapshot.Value) -Force -ErrorAction Stop | Out-Null
        } elseif ($kind -eq 'MultiString') {
            New-ItemProperty -LiteralPath $path -Name $name -PropertyType MultiString -Value @($Snapshot.Value) -Force -ErrorAction Stop | Out-Null
        } else {
            New-ItemProperty -LiteralPath $path -Name $name -PropertyType String -Value ([string]$Snapshot.Value) -Force -ErrorAction Stop | Out-Null
        }
    } else {
        Remove-ItemProperty -LiteralPath $path -Name $name -ErrorAction SilentlyContinue
    }
}

function Get-Wcn7850ClassKeys {
    $found = New-Object System.Collections.ArrayList
    if (-not (Test-Path -LiteralPath $script:NetClassKey)) { return @() }
    foreach ($sub in @(Get-ChildItem -LiteralPath $script:NetClassKey -ErrorAction SilentlyContinue)) {
        if ($sub.PSChildName -notmatch '^\d{4}$') { continue }
        $props = Get-ItemProperty -LiteralPath $sub.PSPath -ErrorAction SilentlyContinue
        if ($null -eq $props) { continue }
        $matchId = [string]$props.MatchingDeviceId
        $desc = [string]$props.DriverDesc
        $compId = [string]$props.ComponentId
        $isQc = ($matchId -like '*ven_17cb*dev_1107*') -or ($desc -like '*FastConnect*7800*') -or ($compId -like '*ven_17cb*dev_1107*')
        $ndiSvc = ''
        if (-not $isQc) {
            $ndiPath = Join-Path $sub.PSPath 'Ndi'
            if (Test-Path -LiteralPath $ndiPath) {
                $ndi = Get-ItemProperty -LiteralPath $ndiPath -ErrorAction SilentlyContinue
                if ($null -ne $ndi) { $ndiSvc = [string]$ndi.Service }
            }
            if ($ndiSvc -eq 'qcwlan') { $isQc = $true }
        }
        if ($isQc) {
            [void]$found.Add([PSCustomObject]@{
                Path = [string]$sub.PSPath
                ClassKey = [string]$sub.PSChildName
                DriverDesc = $desc
                MatchingDeviceId = $matchId
                NdiService = $ndiSvc
            })
        }
    }
    return @($found)
}

function Get-Wcn7850AspmGuardSnapshot {
    $rows = New-Object System.Collections.ArrayList
    if (-not (Test-Path -LiteralPath $script:WcnPciBase)) { return @() }
    foreach ($dev in @(Get-ChildItem -LiteralPath $script:WcnPciBase -ErrorAction SilentlyContinue)) {
        if ($dev.PSChildName -notlike 'VEN_17CB&DEV_1107*') { continue }
        foreach ($inst in @(Get-ChildItem -LiteralPath $dev.PSPath -ErrorAction SilentlyContinue)) {
            $deviceId = ([string]$dev.PSChildName + '\' + [string]$inst.PSChildName)
            $dp = Join-Path $inst.PSPath 'Device Parameters'
            $dpGuid = Join-Path $dp $script:WcnPciParamsGuid
            if (Test-Path -LiteralPath $dpGuid) {
                foreach ($name in @('ASPMOptIn', 'ASPMOptOut', 'D3ColdSupported', 'RecoveryDisabled')) {
                    $snap = Get-RegistryValueSnapshot -Path $dpGuid -Name $name
                    [void]$rows.Add([PSCustomObject]@{ Device = $deviceId; Path = $dpGuid; Name = $name; Exists = [bool]$snap.Exists; Kind = [string]$snap.Kind; Value = $snap.Value })
                }
            }
            if (Test-Path -LiteralPath $dp) {
                foreach ($name in @('ASPMOptIn', 'ASPMOptOut', 'D3ColdSupported')) {
                    $snap2 = Get-RegistryValueSnapshot -Path $dp -Name $name
                    if ([bool]$snap2.Exists) {
                        [void]$rows.Add([PSCustomObject]@{ Device = $deviceId; Path = $dp; Name = $name; Exists = [bool]$snap2.Exists; Kind = [string]$snap2.Kind; Value = $snap2.Value })
                    }
                }
            }
        }
    }
    return @($rows)
}

function Compare-AspmGuardSnapshots {
    param($Before, $After)
    $changes = New-Object System.Collections.ArrayList
    $beforeArr = @($Before)
    $afterArr = @($After)
    if ($beforeArr.Count -ne $afterArr.Count) {
        [void]$changes.Add('guard entry count changed: ' + [string]$beforeArr.Count + ' -> ' + [string]$afterArr.Count)
        return @($changes)
    }
    for ($i = 0; $i -lt $beforeArr.Count; $i++) {
        $b = $beforeArr[$i]
        $a = $afterArr[$i]
        if (([string]$b.Path -ne [string]$a.Path) -or ([string]$b.Name -ne [string]$a.Name)) {
            [void]$changes.Add('guard entry path/name changed at index ' + [string]$i)
            continue
        }
        if (([bool]$b.Exists -ne [bool]$a.Exists) -or ([string]$b.Kind -ne [string]$a.Kind)) {
            [void]$changes.Add(([string]$b.Path + '\' + [string]$b.Name + ' existence/kind changed'))
            continue
        }
        if (([string]$b.Value -ne [string]$a.Value)) {
            [void]$changes.Add(([string]$b.Path + '\' + [string]$b.Name + ' value changed: ' + [string]$b.Value + ' -> ' + [string]$a.Value))
        }
    }
    return @($changes)
}

function Get-RegistryTargetSpecs {
    $rows = New-Object System.Collections.ArrayList
    [void]$rows.Add([PSCustomObject]@{ Role = 'MaintenanceWakeUp'; Path = $script:MaintenanceKey; Name = $script:MaintenanceWakeName; DesiredKind = 'DWord'; DesiredValue = 0; Label = 'Automatic Maintenance WakeUp' })
    foreach ($nic in @(Get-Wcn7850ClassKeys)) {
        [void]$rows.Add([PSCustomObject]@{ Role = 'Wcn7850WakeOnMagicPacket'; Path = [string]$nic.Path; Name = '*WakeOnMagicPacket'; DesiredKind = 'String'; DesiredValue = '0'; Label = ('WCN7850 ' + [string]$nic.ClassKey + ' Wake-on-MagicPacket') })
        [void]$rows.Add([PSCustomObject]@{ Role = 'Wcn7850WakeOnPattern'; Path = [string]$nic.Path; Name = '*WakeOnPattern'; DesiredKind = 'String'; DesiredValue = '0'; Label = ('WCN7850 ' + [string]$nic.ClassKey + ' Wake-on-Pattern') })
        [void]$rows.Add([PSCustomObject]@{ Role = 'Wcn7850WowEnable'; Path = [string]$nic.Path; Name = 'wowEnable'; DesiredKind = 'DWord'; DesiredValue = 0; Label = ('WCN7850 ' + [string]$nic.ClassKey + ' wowEnable') })
    }
    return @($rows)
}

function Get-HibernateEnabledObserved {
    $snap = Get-RegistryValueSnapshot -Path $script:PowerControlKey -Name 'HibernateEnabled'
    if (-not [bool]$snap.Exists) { return 'not-set' }
    return [string]$snap.Value
}

function New-ModernStandbyBackup {
    $powerRows = New-Object System.Collections.ArrayList
    foreach ($spec in @(Get-PowerSettingSpecs)) {
        $pair = Get-PowerSettingPair -SubGroupGuid ([string]$spec.SubGroupGuid) -SettingGuid ([string]$spec.SettingGuid)
        [void]$powerRows.Add([PSCustomObject]@{
            Id = [string]$spec.Id
            Label = [string]$spec.Label
            SubGroupAlias = [string]$spec.SubGroupAlias
            SubGroupGuid = [string]$spec.SubGroupGuid
            SettingAlias = [string]$spec.SettingAlias
            SettingGuid = [string]$spec.SettingGuid
            Ac = $pair.Ac
            Dc = $pair.Dc
            ReadOk = [bool]$pair.Found
            ReadError = [string]$pair.Error
        })
    }
    $regRows = New-Object System.Collections.ArrayList
    foreach ($t in @(Get-RegistryTargetSpecs)) {
        $snap = Get-RegistryValueSnapshot -Path ([string]$t.Path) -Name ([string]$t.Name)
        [void]$regRows.Add([PSCustomObject]@{
            Role = [string]$t.Role
            Label = [string]$t.Label
            Path = [string]$t.Path
            Name = [string]$t.Name
            Exists = [bool]$snap.Exists
            Kind = [string]$snap.Kind
            Value = $snap.Value
            DesiredKind = [string]$t.DesiredKind
            DesiredValue = $t.DesiredValue
        })
    }
    $protectedRows = New-Object System.Collections.ArrayList
    foreach ($svcName in @($script:ProtectedServices)) {
        $st = Get-ServiceStateSummary -Name $svcName
        if ($null -eq $st) {
            [void]$protectedRows.Add([PSCustomObject]@{ Name = $svcName; Found = $false; State = ''; StartMode = '' })
        } else {
            [void]$protectedRows.Add([PSCustomObject]@{ Name = $svcName; Found = $true; State = [string]$st.State; StartMode = [string]$st.StartMode })
        }
    }
    $adapters = New-Object System.Collections.ArrayList
    foreach ($nic in @(Get-Wcn7850ClassKeys)) {
        [void]$adapters.Add([PSCustomObject]@{ ClassKey = [string]$nic.ClassKey; Path = [string]$nic.Path; DriverDesc = [string]$nic.DriverDesc; MatchingDeviceId = [string]$nic.MatchingDeviceId })
    }
    $scheme = Get-ActivePowerScheme
    $now = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    $backup = [PSCustomObject]@{
        SchemaVersion = $script:BackupSchemaVersion
        Tool = 'OptimizeModernStandby.ps1'
        ScriptVersion = $script:ScriptVersion
        CreatedUtc = $now
        LastAppliedUtc = ''
        ComputerName = [string]$env:COMPUTERNAME
        ActiveSchemeGuid = [string]$scheme.Guid
        ActiveSchemeName = [string]$scheme.Name
        AppliedConfig = [PSCustomObject]@{
            AcConnectivityStandby = $script:OptAcConnectivityStandby
            StandbyIdleAcSeconds = $script:OptStandbyIdleAcSeconds
            StandbyIdleDcSeconds = $script:OptStandbyIdleDcSeconds
        }
        HibernateEnabledObserved = (Get-HibernateEnabledObserved)
        PowerSettings = @($powerRows)
        Registry = @($regRows)
        Wcn7850Adapters = @($adapters)
        WcnAspmGuardObserved = @(Get-Wcn7850AspmGuardSnapshot)
        ProtectedServicesObserved = @($protectedRows)
    }
    return $backup
}

function Read-BackupFile {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    try {
        $raw = [System.IO.File]::ReadAllText($Path)
        if ([string]::IsNullOrWhiteSpace($raw)) { return $null }
        $obj = $raw | ConvertFrom-Json
        if ($null -eq $obj) { return $null }
        if ($null -eq $obj.PowerSettings) { return $null }
        if ($null -eq $obj.Registry) { return $null }
        return $obj
    } catch {
        return $null
    }
}

function Save-BackupFile {
    param(
        [string]$Path,
        $Data
    )
    try {
        $dir = Split-Path -Parent $Path
        if ((-not [string]::IsNullOrEmpty($dir)) -and (-not (Test-Path -LiteralPath $dir))) {
            New-Item -Path $dir -ItemType Directory -Force -ErrorAction Stop | Out-Null
        }
        $json = $Data | ConvertTo-Json -Depth 10
        $enc = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText($Path, $json, $enc)
        return $true
    } catch {
        Write-Host ('[WARN] Failed to write backup: ' + $_.Exception.Message)
        return $false
    }
}

# --- SleepStudy XML helpers (namespace-agnostic, local-name matching) ---
function Get-XmlChildElements {
    param($Node)
    $list = New-Object System.Collections.ArrayList
    if ($null -eq $Node) { return @() }
    if ($null -eq $Node.ChildNodes) { return @() }
    foreach ($c in $Node.ChildNodes) {
        if ($c.NodeType -eq [System.Xml.XmlNodeType]::Element) { [void]$list.Add($c) }
    }
    return @($list)
}

function Add-XmlNodesByLocalName {
    param(
        $Node,
        [string]$LocalName,
        $Result
    )
    foreach ($c in @(Get-XmlChildElements -Node $Node)) {
        if ([string]$c.LocalName -eq $LocalName) { [void]$Result.Add($c) }
        Add-XmlNodesByLocalName -Node $c -LocalName $LocalName -Result $Result
    }
}

function Find-XmlNodesByLocalName {
    param(
        $Node,
        [string]$LocalName
    )
    $result = New-Object System.Collections.ArrayList
    if ($null -ne $Node) {
        Add-XmlNodesByLocalName -Node $Node -LocalName $LocalName -Result $result
    }
    return @($result)
}

function Get-XmlNodeValue {
    param(
        $Node,
        [string[]]$Names
    )
    if ($null -eq $Node) { return $null }
    foreach ($name in @($Names)) {
        $lower = ([string]$name).ToLowerInvariant()
        if ($null -ne $Node.Attributes) {
            foreach ($attr in $Node.Attributes) {
                if (([string]$attr.LocalName).ToLowerInvariant() -eq $lower) { return [string]$attr.Value }
            }
        }
        foreach ($child in @(Get-XmlChildElements -Node $Node)) {
            if (([string]$child.LocalName).ToLowerInvariant() -eq $lower) {
                if (($null -ne $child.Attributes) -and ($null -ne $child.Attributes['Value'])) {
                    return [string]$child.Attributes['Value'].Value
                }
                return [string]$child.InnerText
            }
        }
    }
    return $null
}

function Get-XmlNodeSummary {
    param(
        $Node,
        [int]$MaxFields = 6
    )
    $parts = New-Object System.Collections.ArrayList
    if ($null -ne $Node.Attributes) {
        foreach ($attr in $Node.Attributes) {
            $attrName = [string]$attr.LocalName
            if ($attrName -like 'xmlns*') { continue }
            if ($attrName -ieq 'FriendlyName' -or $attrName -ieq 'Name') { continue }
            if ([string]::IsNullOrWhiteSpace([string]$attr.Value)) { continue }
            [void]$parts.Add($attrName + '=' + [string]$attr.Value)
            if ($parts.Count -ge $MaxFields) { break }
        }
    }
    if ($parts.Count -lt $MaxFields) {
        foreach ($child in @(Get-XmlChildElements -Node $Node)) {
            $kids = @(Get-XmlChildElements -Node $child)
            if ($kids.Count -gt 0) { continue }
            $t = ([string]$child.InnerText).Trim()
            if ($t -eq '') { continue }
            [void]$parts.Add([string]$child.LocalName + '=' + $t)
            if ($parts.Count -ge $MaxFields) { break }
        }
    }
    return ($parts -join '; ')
}

function ConvertTo-NumericOrNull {
    param($Value)
    if ($null -eq $Value) { return $null }
    $s = ([string]$Value).Trim()
    if ($s -eq '') { return $null }
    $s = $s.Replace(',', '.')
    $m = [regex]::Match($s, '[+-]?\d+(?:\.\d+)?')
    if (-not $m.Success) { return $null }
    try {
        return [double]::Parse($m.Value, [System.Globalization.CultureInfo]::InvariantCulture)
    } catch {
        return $null
    }
}

function ConvertTo-DurationHoursOrNull {
    param($Value)
    if ($null -eq $Value) { return $null }
    $s = ([string]$Value).Trim()
    if ($s -eq '') { return $null }
    $inv = [System.Globalization.CultureInfo]::InvariantCulture
    $opts = [System.Text.RegularExpressions.RegexOptions]::IgnoreCase
    $iso = [regex]::Match($s, '^P(?:(\d+(?:\.\d+)?)D)?(?:T(?:(\d+(?:\.\d+)?)H)?(?:(\d+(?:\.\d+)?)M)?(?:(\d+(?:\.\d+)?)S)?)?$', $opts)
    if ($iso.Success) {
        $hours = 0.0
        if ($iso.Groups[1].Success) { $hours += [double]::Parse($iso.Groups[1].Value, $inv) * 24.0 }
        if ($iso.Groups[2].Success) { $hours += [double]::Parse($iso.Groups[2].Value, $inv) }
        if ($iso.Groups[3].Success) { $hours += [double]::Parse($iso.Groups[3].Value, $inv) / 60.0 }
        if ($iso.Groups[4].Success) { $hours += [double]::Parse($iso.Groups[4].Value, $inv) / 3600.0 }
        return $hours
    }
    $clock = [regex]::Match($s, '^(\d+):(\d{1,2}):(\d{1,2})(?:\.(\d+))?$')
    if ($clock.Success) {
        $hours = [double]::Parse($clock.Groups[1].Value, $inv) + ([double]::Parse($clock.Groups[2].Value, $inv) / 60.0) + ([double]::Parse($clock.Groups[3].Value, $inv) / 3600.0)
        if ($clock.Groups[4].Success) { $hours += ([double]::Parse('0.' + $clock.Groups[4].Value, $inv) / 3600.0) }
        return $hours
    }
    $hm = [regex]::Match($s, '^(\d+):(\d{1,2})$')
    if ($hm.Success) {
        $first = [double]::Parse($hm.Groups[1].Value, $inv)
        $second = [double]::Parse($hm.Groups[2].Value, $inv)
        if ($first -le 23.0) { return ($first + ($second / 60.0)) }
        return (($first / 60.0) + ($second / 3600.0))
    }
    $unit = [regex]::Match($s, '^([+-]?\d+(?:\.\d+)?)\s*(h|hr|hrs|hour|hours|m|min|mins|minute|minutes|s|sec|secs|second|seconds)$', $opts)
    if ($unit.Success) {
        $n = [double]::Parse($unit.Groups[1].Value, $inv)
        $u = $unit.Groups[2].Value.ToLowerInvariant()
        if ($u.StartsWith('h')) { return $n }
        if ($u.StartsWith('m')) { return ($n / 60.0) }
        return ($n / 3600.0)
    }
    if ($s -match '^[+-]?\d+(?:\.\d+)?$') {
        $n = [double]::Parse($s, $inv)
        if ($n -gt 48.0) { return ($n / 3600.0) }
        return $n
    }
    return $null
}

function Format-Num {
    param(
        $Value,
        [int]$Decimals = 2
    )
    if ($null -eq $Value) { return 'n/a' }
    $fmt = '{0:F' + [string]$Decimals + '}'
    return [string]::Format([System.Globalization.CultureInfo]::InvariantCulture, $fmt, [double]$Value)
}

function Get-SleepStudyDurationHours {
    param($Node)
    foreach ($name in @('DurationSeconds', 'DurationInSeconds', 'Duration', 'TotalDuration', 'SessionDuration', 'TimeInStandby')) {
        $v = Get-XmlNodeValue -Node $Node -Names @($name)
        if ($null -eq $v) { continue }
        $s = ([string]$v).Trim()
        if ($s -eq '') { continue }
        if ($name -like '*Seconds*') {
            $n = ConvertTo-NumericOrNull -Value $s
            if ($null -ne $n) { return ($n / 3600.0) }
        }
        $h = ConvertTo-DurationHoursOrNull -Value $s
        if ($null -ne $h) { return $h }
    }
    return $null
}

function Get-SleepStudyEnergyMWh {
    param($Node)
    foreach ($name in @('EnergyChangeMWh', 'EnergyChangeMilliwattHours', 'EnergyChange', 'EnergyDelta', 'EnergyConsumed', 'Energy')) {
        $v = Get-XmlNodeValue -Node $Node -Names @($name)
        if ($null -eq $v) { continue }
        $s = ([string]$v).Trim()
        if ($s -eq '') { continue }
        if ($s -match '%') { continue }
        $n = ConvertTo-NumericOrNull -Value $s
        if ($null -eq $n) { continue }
        if ($s -match '(?i)mwh') { return $n }
        if ($s -match '(?i)kwh') { return ($n * 1000000.0) }
        if ($s -match '(?i)wh') { return ($n * 1000.0) }
        return $n
    }
    return $null
}

function Get-SleepStudyPercent {
    param($Node)
    foreach ($name in @('PercentChange', 'EnergyChangePercent', 'BatteryPercentChange', 'PercentDrain', 'DrainPercent', 'BatteryPercent', 'Percent')) {
        $v = Get-XmlNodeValue -Node $Node -Names @($name)
        if ($null -eq $v) { continue }
        $s = ([string]$v).Trim()
        if ($s -eq '') { continue }
        $n = ConvertTo-NumericOrNull -Value $s
        if ($null -ne $n) { return [Math]::Abs($n) }
    }
    foreach ($name in @('EnergyChange', 'EnergyDelta')) {
        $v = Get-XmlNodeValue -Node $Node -Names @($name)
        if ($null -eq $v) { continue }
        $s = ([string]$v).Trim()
        if ($s -match '%') {
            $n = ConvertTo-NumericOrNull -Value $s
            if ($null -ne $n) { return [Math]::Abs($n) }
        }
    }
    return $null
}

function Get-TopOffenderRows {
    param($Root)
    $rows = New-Object System.Collections.ArrayList
    $instances = @(Find-XmlNodesByLocalName -Node $Root -LocalName 'ScenarioInstance')
    foreach ($inst in $instances) {
        $scenario = Get-XmlNodeValue -Node $inst -Names @('FriendlyName', 'Name', 'DisplayName', 'Scenario', 'ScenarioId', 'Id')
        if ($null -eq $scenario) { $scenario = '(unnamed scenario)' }
        $offenders = @(Find-XmlNodesByLocalName -Node $inst -LocalName 'TopOffender')
        foreach ($off in $offenders) {
            $offName = Get-XmlNodeValue -Node $off -Names @('FriendlyName', 'Name', 'ProcessName', 'AppName', 'DeviceName', 'ServiceName', 'InstanceName', 'Id')
            if ($null -eq $offName) { $offName = '(unnamed offender)' }
            $impact = Get-XmlNodeValue -Node $off -Names @('EnergyImpactPercent', 'EnergyImpactMilliwattHours', 'EnergyImpact', 'Impact', 'Percent', 'ActiveTime', 'Duration')
            $impactNum = ConvertTo-NumericOrNull -Value $impact
            $summary = Get-XmlNodeSummary -Node $off -MaxFields 6
            [void]$rows.Add([PSCustomObject]@{
                Scenario = [string]$scenario
                Offender = [string]$offName
                Impact = $impactNum
                ImpactText = [string]$impact
                Detail = $summary
            })
        }
    }
    return @($rows)
}

function Invoke-SleepStudySection {
    $tempXml = Join-Path ([System.IO.Path]::GetTempPath()) ('caihong_sleepstudy_' + [Guid]::NewGuid().ToString('N') + '.xml')
    $res = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/sleepstudy', '/output', $tempXml, '/xml', '/duration', '3')
    if (($res.ExitCode -ne 0) -or (-not (Test-Path -LiteralPath $tempXml))) {
        Add-Result 'WARN' ('powercfg /sleepstudy /xml /duration 3 did not produce a report (exit ' + [string]$res.ExitCode + '; Administrator rights are required for SleepStudy). ' + [string]$res.Text)
        if (Test-Path -LiteralPath $tempXml) { Remove-Item -LiteralPath $tempXml -Force -ErrorAction SilentlyContinue }
        return
    }
    try {
        $doc = New-Object System.Xml.XmlDocument
        $doc.Load($tempXml)
        $root = $doc.DocumentElement
        $sessions = @(Find-XmlNodesByLocalName -Node $root -LocalName 'Session')
        $instances = @(Find-XmlNodesByLocalName -Node $root -LocalName 'ScenarioInstance')
        $offenders = @(Get-TopOffenderRows -Root $root)
        Add-Result 'PASS' ('SleepStudy XML parsed: Session=' + [string]$sessions.Count + ', ScenarioInstance=' + [string]$instances.Count + ', TopOffender=' + [string]$offenders.Count)

        $rows = New-Object System.Collections.ArrayList
        foreach ($s in $sessions) {
            $durH = Get-SleepStudyDurationHours -Node $s
            $energy = Get-SleepStudyEnergyMWh -Node $s
            $pct = Get-SleepStudyPercent -Node $s
            $rateMW = ConvertTo-NumericOrNull -Value (Get-XmlNodeValue -Node $s -Names @('EnergyChangeRate', 'EnergyChangeRateMilliwatts', 'AveragePower', 'PowerDraw', 'Rate'))
            $drips = ConvertTo-NumericOrNull -Value (Get-XmlNodeValue -Node $s -Names @('DripsRate', 'DripsPercent', 'LowPowerStatePercent', 'LowPowerStateTimePercent', 'Drips', 'HwDripsRate'))
            $start = Get-XmlNodeValue -Node $s -Names @('StartTime', 'StartDate', 'Start', 'SessionStartTime', 'BeginTime')
            $mwhPerHour = $null
            $pctPerHour = $null
            if (($null -ne $energy) -and ($null -ne $durH) -and ([double]$durH -gt 0.0)) { $mwhPerHour = [Math]::Abs([double]$energy / [double]$durH) }
            if (($null -eq $mwhPerHour) -and ($null -ne $rateMW)) { $mwhPerHour = [Math]::Abs([double]$rateMW) }
            if (($null -ne $pct) -and ($null -ne $durH) -and ([double]$durH -gt 0.0)) { $pctPerHour = [Math]::Abs([double]$pct / [double]$durH) }
            [void]$rows.Add([PSCustomObject]@{
                StartTime = [string]$start
                DurationHours = $durH
                EnergyMWh = $energy
                Percent = $pct
                MWhPerHour = $mwhPerHour
                PercentPerHour = $pctPerHour
                Drips = $drips
            })
        }

        if ($rows.Count -eq 0) {
            Add-Result 'WARN' 'SleepStudy XML contains no Session nodes (not enough Modern Standby data in the last 3 days).'
        } else {
            $showCount = [Math]::Min(6, $rows.Count)
            $firstIndex = $rows.Count - $showCount
            for ($i = $firstIndex; $i -lt $rows.Count; $i++) {
                $r = $rows[$i]
                $line = ('SleepStudy session[' + [string]($i + 1) + ']: start=' + [string]$r.StartTime + ' duration=' + (Format-Num -Value $r.DurationHours -Decimals 2) + 'h energy=' + (Format-Num -Value $r.EnergyMWh -Decimals 0) + 'mWh percent=' + (Format-Num -Value $r.Percent -Decimals 1) + '% drain=' + (Format-Num -Value $r.MWhPerHour -Decimals 1) + 'mWh/h (' + (Format-Num -Value $r.PercentPerHour -Decimals 2) + '%/h) DRIPS=' + (Format-Num -Value $r.Drips -Decimals 1) + '%')
                Add-Result 'INFO' $line
            }
            $candidates = @($rows | Where-Object { ($null -ne $_.DurationHours) -and ([double]$_.DurationHours -ge 1.0) })
            $pick = $null
            if ($candidates.Count -gt 0) {
                $pick = $candidates[$candidates.Count - 1]
            } else {
                $best = $null
                foreach ($r in $rows) {
                    if ($null -eq $r.DurationHours) { continue }
                    if (($null -eq $best) -or ([double]$r.DurationHours -gt [double]$best.DurationHours)) { $best = $r }
                }
                $pick = $best
            }
            if ($null -eq $pick) {
                Add-Result 'WARN' 'SleepStudy: no session with a readable duration was found; overnight drain rate unavailable.'
            } else {
                $durTxt = Format-Num -Value $pick.DurationHours -Decimals 2
                $mwhTxt = Format-Num -Value $pick.MWhPerHour -Decimals 1
                $pctTxt = Format-Num -Value $pick.PercentPerHour -Decimals 2
                $enTxt = Format-Num -Value $pick.EnergyMWh -Decimals 0
                $pctChgTxt = Format-Num -Value $pick.Percent -Decimals 1
                $warnPct = Format-Num -Value $script:DrainWarnPercentPerHour -Decimals 1
                $warnMwh = Format-Num -Value $script:DrainWarnMWhPerHour -Decimals 0
                $baseMsg = ('SleepStudy overnight drain rate (start=' + [string]$pick.StartTime + ', duration=' + $durTxt + 'h, energy=' + $enTxt + 'mWh / ' + $pctChgTxt + '%): ' + $mwhTxt + ' mWh/h (' + $pctTxt + ' %/h)')
                if (($null -eq $pick.MWhPerHour) -and ($null -eq $pick.PercentPerHour)) {
                    Add-Result 'WARN' ($baseMsg + ' - could not derive mWh/h or %/h from the SleepStudy XML session fields.')
                } else {
                    $over = $false
                    if (($null -ne $pick.PercentPerHour) -and ([double]$pick.PercentPerHour -gt [double]$script:DrainWarnPercentPerHour)) { $over = $true }
                    if (($null -ne $pick.MWhPerHour) -and ([double]$pick.MWhPerHour -gt [double]$script:DrainWarnMWhPerHour)) { $over = $true }
                    if ($over) {
                        Add-Result 'WARN' ($baseMsg + ' - above target (< ' + $warnPct + ' %/h and < ' + $warnMwh + ' mWh/h).')
                    } else {
                        Add-Result 'PASS' ($baseMsg + ' - within target (< ' + $warnPct + ' %/h and < ' + $warnMwh + ' mWh/h).')
                    }
                }
            }
        }

        if ($offenders.Count -eq 0) {
            Add-Result 'INFO' 'SleepStudy TopOffender: none reported (no ScenarioInstance/TopOffender offenders in the last 3 days).'
        } else {
            $sorted = @($offenders | Sort-Object -Property @{ Expression = { if ($null -eq $_.Impact) { [double]-1.0 } else { [double]$_.Impact } }; Descending = $true })
            $limit = [Math]::Min(10, $sorted.Count)
            for ($i = 0; $i -lt $limit; $i++) {
                $o = $sorted[$i]
                Add-Result 'INFO' ('TopOffender[' + [string]($i + 1) + ']: ' + [string]$o.Scenario + ' :: ' + [string]$o.Offender + ' | impact=' + [string]$o.ImpactText + ' | ' + [string]$o.Detail)
            }
            if ($sorted.Count -gt $limit) {
                Add-Result 'INFO' ('TopOffender: ' + [string]($sorted.Count - $limit) + ' more offender(s) omitted.')
            }
        }
    } catch {
        Add-Result 'WARN' ('Failed to parse SleepStudy XML: ' + $_.Exception.Message)
    } finally {
        if (Test-Path -LiteralPath $tempXml) { Remove-Item -LiteralPath $tempXml -Force -ErrorAction SilentlyContinue }
    }
}

function Invoke-PowerSettingAudit {
    foreach ($spec in @(Get-PowerSettingSpecs)) {
        $pair = Get-PowerSettingPair -SubGroupGuid ([string]$spec.SubGroupGuid) -SettingGuid ([string]$spec.SettingGuid)
        if (-not [bool]$pair.Found) {
            Add-Result 'WARN' ('Power setting ' + [string]$spec.Label + ' (' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + '): powercfg /query failed. ' + [string]$pair.Error)
            continue
        }
        $okAc = ([int]$pair.Ac -eq [int]$spec.TargetAc)
        $okDc = ([int]$pair.Dc -eq [int]$spec.TargetDc)
        $msg = ([string]$spec.Label + ' [' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + ']: AC=' + [string]$pair.Ac + ' (target ' + [string]$spec.TargetAc + '), DC=' + [string]$pair.Dc + ' (target ' + [string]$spec.TargetDc + ')')
        if ($okAc -and $okDc) {
            Add-Result 'PASS' $msg
        } else {
            Add-Result 'WARN' ($msg + ' - run -Apply to align')
        }
    }
}

function Invoke-RegistryTargetAudit {
    foreach ($t in @(Get-RegistryTargetSpecs)) {
        $snap = Get-RegistryValueSnapshot -Path ([string]$t.Path) -Name ([string]$t.Name)
        $ok = Test-RegistryValueMatchesDesired -Snapshot $snap -DesiredKind ([string]$t.DesiredKind) -DesiredValue $t.DesiredValue
        $curTxt = 'not set'
        if ([bool]$snap.Exists) { $curTxt = ([string]$snap.Value + ' (' + [string]$snap.Kind + ')') }
        $wantTxt = ([string]$t.DesiredValue + ' (' + [string]$t.DesiredKind + ')')
        if ($ok) {
            Add-Result 'PASS' ('Registry ' + [string]$t.Label + ': ' + $curTxt + ' == target ' + $wantTxt)
        } else {
            Add-Result 'WARN' ('Registry ' + [string]$t.Label + ': ' + $curTxt + ', target ' + $wantTxt + ' - run -Apply to align')
        }
    }
    $adapters = @(Get-Wcn7850ClassKeys)
    if ($adapters.Count -eq 0) {
        Add-Result 'WARN' 'WCN7850 Wi-Fi NIC class key not found (qcwlan / FastConnect 7800 not installed yet); Wi-Fi WoWLAN values were not audited.'
    } else {
        Add-Result 'INFO' ('WCN7850 Wi-Fi class key(s) detected: ' + [string]$adapters.Count + ' adapter(s).')
    }
    $guard = @(Get-Wcn7850AspmGuardSnapshot)
    if ($guard.Count -eq 0) {
        Add-Result 'INFO' 'WCN7850 PCIe ASPM opt-out guard: no Enum\PCI\VEN_17CB&DEV_1107* Device Parameters entries present (read-only guard, never modified).'
    } else {
        $gTxt = New-Object System.Collections.ArrayList
        foreach ($g in $guard) {
            if ([bool]$g.Exists) { [void]$gTxt.Add(([string]$g.Name + '=' + [string]$g.Value)) }
        }
        $guardText = '(no values set)'
        if ($gTxt.Count -gt 0) { $guardText = ($gTxt -join ', ') }
        Add-Result 'PASS' ('WCN7850 PCIe ASPM opt-out guard intact (read-only): ' + $guardText + ' - NEVER modified by this script.')
    }
}

function Invoke-ProtectedServicesAudit {
    Add-Result 'INFO' 'Protected services are audited read-only; this script NEVER disables, stops or reconfigures them.'
    foreach ($svcName in @($script:ProtectedServices)) {
        $st = Get-ServiceStateSummary -Name $svcName
        if ($null -eq $st) {
            Add-Result 'INFO' ('Protected service ' + $svcName + ': not present (never created or modified by this script).')
        } else {
            Add-Result 'INFO' ('Protected service ' + $svcName + ': State=' + [string]$st.State + ' StartMode=' + [string]$st.StartMode + ' (never modified by this script).')
        }
    }
}

function Invoke-StandbyAudit {
    Write-Section '1. Modern Standby Capability (powercfg /a)'
    $avail = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/a')
    if ($avail.ExitCode -ne 0) {
        Add-Result 'WARN' ('powercfg /a failed (exit ' + [string]$avail.ExitCode + '): ' + [string]$avail.Text)
    } else {
        if ($avail.Text -match 'S0\s+Low\s+Power\s+Idle') {
            Add-Result 'PASS' 'powercfg /a: Standby (S0 Low Power Idle) is advertised - Modern Standby S0ix is AVAILABLE.'
        } else {
            Add-Result 'WARN' 'powercfg /a: S0 Low Power Idle not found - Modern Standby S0ix may be unavailable; inspect raw powercfg /a output.'
        }
        if ($avail.Text -match '(?im)^\s*Hibernate\b') {
            Add-Result 'INFO' 'powercfg /a output mentions Hibernate (this script NEVER enables hibernate; HibernateIdle target stays 0/0).'
        }
    }
    $hib = Get-HibernateEnabledObserved
    if ($hib -eq '0' -or $hib -eq 'not-set') {
        Add-Result 'PASS' ('HibernateEnabled registry = ' + $hib + ' (hibernate not enabled; this script never enables hibernate).')
    } else {
        Add-Result 'WARN' ('HibernateEnabled registry = ' + $hib + ' (pre-existing state; this script never enables or changes hibernate).')
    }

    Write-Section '2. Active Power Requests (powercfg /requests)'
    $req = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/requests')
    if ($req.ExitCode -ne 0) {
        Add-Result 'WARN' ('powercfg /requests failed (exit ' + [string]$req.ExitCode + '): ' + [string]$req.Text)
    } else {
        $active = New-Object System.Collections.ArrayList
        foreach ($line in @($req.Lines)) {
            $t = ([string]$line).Trim()
            if ($t -eq '') { continue }
            if ($t -match '^(DISPLAY|SYSTEM|AWAYMODE|EXECUTION|PERFBOOST|ACTIVELOCKSCREEN):$') { continue }
            if ($t -eq 'NONE.' -or $t -eq 'NONE') { continue }
            [void]$active.Add($t)
        }
        if ($active.Count -eq 0) {
            Add-Result 'PASS' 'powercfg /requests: no active power requests.'
        } else {
            Add-Result 'WARN' ('powercfg /requests: ' + [string]$active.Count + ' active request line(s) detected:')
            $lim = [Math]::Min(8, $active.Count)
            for ($i = 0; $i -lt $lim; $i++) { Write-Host ('    ' + [string]$active[$i]) }
            if ($active.Count -gt $lim) { Write-Host ('    ... ' + [string]($active.Count - $lim) + ' more line(s)') }
        }
    }

    Write-Section '3. Wake-Armed Devices (powercfg /devicequery wake_armed)'
    $armed = Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/devicequery', 'wake_armed')
    if ($armed.ExitCode -ne 0) {
        Add-Result 'WARN' ('powercfg /devicequery wake_armed failed (exit ' + [string]$armed.ExitCode + '): ' + [string]$armed.Text)
    } else {
        $devs = New-Object System.Collections.ArrayList
        foreach ($line in @($armed.Lines)) {
            $t = ([string]$line).Trim()
            if ($t -eq '') { continue }
            if ($t -eq 'NONE.' -or $t -eq 'NONE') { continue }
            [void]$devs.Add($t)
        }
        if ($devs.Count -eq 0) {
            Add-Result 'PASS' 'powercfg /devicequery wake_armed: no wake-armed devices.'
        } else {
            Add-Result 'WARN' ('powercfg /devicequery wake_armed: ' + [string]$devs.Count + ' wake-armed device(s):')
            foreach ($d in $devs) { Write-Host ('    ' + [string]$d) }
        }
    }

    Write-Section '4. SleepStudy 3-Day Analysis (powercfg /sleepstudy /xml /duration 3)'
    Invoke-SleepStudySection

    Write-Section '5. Power Settings vs Target'
    Invoke-PowerSettingAudit

    Write-Section '6. Registry Targets (Maintenance WakeUp + WCN7850 WoWLAN)'
    Invoke-RegistryTargetAudit

    Write-Section '7. Protected Services (read-only audit; never modified)'
    Invoke-ProtectedServicesAudit
}

function Invoke-StandbyApply {
    if (-not (Test-IsAdministrator)) {
        Add-Result 'FAIL' '-Apply requires Administrator privileges (writes power settings, HKLM registry and Wi-Fi NDIS keywords).'
        return
    }
    Write-Section 'Apply: Backup'
    $backup = $null
    $backupFileExists = Test-Path -LiteralPath $script:BackupPath
    if ($backupFileExists) {
        $existing = Read-BackupFile -Path $script:BackupPath
        if ($null -eq $existing) {
            Add-Result 'FAIL' ('Existing backup file is unreadable or corrupt: ' + $script:BackupPath + ' - refusing to overwrite it. Move it away or pass a different -BackupPath.')
            return
        }
        $backup = $existing
        $now = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
        Add-Member -InputObject $backup -MemberType NoteProperty -Name 'LastAppliedUtc' -Value $now -Force
        Add-Member -InputObject $backup -MemberType NoteProperty -Name 'LastAppliedConfig' -Value ([PSCustomObject]@{ AcConnectivityStandby = $script:OptAcConnectivityStandby; StandbyIdleAcSeconds = $script:OptStandbyIdleAcSeconds; StandbyIdleDcSeconds = $script:OptStandbyIdleDcSeconds }) -Force
        if (-not (Save-BackupFile -Path $script:BackupPath -Data $backup)) {
            Add-Result 'FAIL' ('Could not update existing backup file: ' + $script:BackupPath)
            return
        }
        Add-Result 'INFO' ('Existing backup preserved (original pre-apply snapshot kept): ' + $script:BackupPath)
    } else {
        $backup = New-ModernStandbyBackup
        if (-not (Save-BackupFile -Path $script:BackupPath -Data $backup)) {
            Add-Result 'FAIL' ('Could not write backup file: ' + $script:BackupPath + ' - no changes were made.')
            return
        }
        Add-Result 'PASS' ('Backup created before any change: ' + $script:BackupPath)
    }

    Write-Section 'Apply: Power Settings'
    $specs = @(Get-PowerSettingSpecs)
    foreach ($spec in $specs) {
        try {
            Set-PowerSettingValue -Scope 'AC' -SubGroupGuid ([string]$spec.SubGroupGuid) -SettingGuid ([string]$spec.SettingGuid) -Value ([int]$spec.TargetAc)
            Set-PowerSettingValue -Scope 'DC' -SubGroupGuid ([string]$spec.SubGroupGuid) -SettingGuid ([string]$spec.SettingGuid) -Value ([int]$spec.TargetDc)
            Add-Result 'INFO' ('Set ' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + ': AC=' + [string]$spec.TargetAc + ', DC=' + [string]$spec.TargetDc)
        } catch {
            Add-Result 'FAIL' ('Failed to set ' + [string]$spec.Label + ': ' + $_.Exception.Message)
        }
    }
    Sync-ActivePowerScheme

    Write-Section 'Apply: Registry Targets'
    $guardBefore = @(Get-Wcn7850AspmGuardSnapshot)
    foreach ($t in @(Get-RegistryTargetSpecs)) {
        try {
            if ([string]$t.DesiredKind -eq 'DWord') {
                Set-RegistryDwordValue -Path ([string]$t.Path) -Name ([string]$t.Name) -Value ([int]$t.DesiredValue)
            } else {
                Set-RegistryStringValue -Path ([string]$t.Path) -Name ([string]$t.Name) -Value ([string]$t.DesiredValue)
            }
            Add-Result 'INFO' ('Set registry ' + [string]$t.Label + ' = ' + [string]$t.DesiredValue)
        } catch {
            Add-Result 'FAIL' ('Failed to set registry ' + [string]$t.Label + ': ' + $_.Exception.Message)
        }
    }
    try {
        $nics = @(Get-NetAdapter -IncludeHidden -ErrorAction Stop | Where-Object { $_.InterfaceDescription -like '*FastConnect*7800*' })
        foreach ($nic in $nics) {
            Set-NetAdapterPowerManagement -Name $nic.Name -WakeOnMagicPacket Disabled -WakeOnPattern Disabled -NoRestart -ErrorAction Stop
            Add-Result 'INFO' ('Set-NetAdapterPowerManagement ' + $nic.Name + ': WakeOnMagicPacket=Disabled WakeOnPattern=Disabled (NoRestart)')
        }
        if ($nics.Count -eq 0) {
            Add-Result 'INFO' 'No FastConnect 7800 NetAdapter found for Set-NetAdapterPowerManagement (registry WoWLAN values were still applied).'
        }
    } catch {
        Add-Result 'WARN' ('Set-NetAdapterPowerManagement skipped: ' + $_.Exception.Message)
    }

    Write-Section 'Apply: Verification'
    foreach ($spec in $specs) {
        $pair = Get-PowerSettingPair -SubGroupGuid ([string]$spec.SubGroupGuid) -SettingGuid ([string]$spec.SettingGuid)
        if (-not [bool]$pair.Found) {
            Add-Result 'FAIL' ('Verify ' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + ': powercfg /query failed. ' + [string]$pair.Error)
            continue
        }
        if (([int]$pair.Ac -eq [int]$spec.TargetAc) -and ([int]$pair.Dc -eq [int]$spec.TargetDc)) {
            Add-Result 'PASS' ('Verify ' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + ': AC=' + [string]$pair.Ac + ', DC=' + [string]$pair.Dc)
        } else {
            Add-Result 'FAIL' ('Verify ' + [string]$spec.SubGroupAlias + '/' + [string]$spec.SettingAlias + ': AC=' + [string]$pair.Ac + ' DC=' + [string]$pair.Dc + ' (expected AC=' + [string]$spec.TargetAc + ' DC=' + [string]$spec.TargetDc + ')')
        }
    }
    foreach ($t in @(Get-RegistryTargetSpecs)) {
        $snap = Get-RegistryValueSnapshot -Path ([string]$t.Path) -Name ([string]$t.Name)
        if (Test-RegistryValueMatchesDesired -Snapshot $snap -DesiredKind ([string]$t.DesiredKind) -DesiredValue $t.DesiredValue) {
            Add-Result 'PASS' ('Verify registry ' + [string]$t.Label + ' = ' + [string]$t.DesiredValue)
        } else {
            Add-Result 'FAIL' ('Verify registry ' + [string]$t.Label + ': value=' + [string]$snap.Value + ' kind=' + [string]$snap.Kind + ' exists=' + [string]$snap.Exists + ' (expected ' + [string]$t.DesiredValue + ' ' + [string]$t.DesiredKind + ')')
        }
    }
    $guardAfter = @(Get-Wcn7850AspmGuardSnapshot)
    $guardChanges = @(Compare-AspmGuardSnapshots -Before $guardBefore -After $guardAfter)
    if ($guardChanges.Count -eq 0) {
        Add-Result 'PASS' 'WCN7850 PCIe ASPM opt-out guard unchanged (read-only check before/after Apply).'
    } else {
        Add-Result 'FAIL' ('WCN7850 PCIe ASPM opt-out guard changed unexpectedly: ' + ($guardChanges -join '; '))
    }
    $protectedOk = $true
    foreach ($obs in @($backup.ProtectedServicesObserved)) {
        if ($null -eq $obs) { continue }
        $nowSt = Get-ServiceStateSummary -Name ([string]$obs.Name)
        if ($null -eq $nowSt) {
            if ([bool]$obs.Found) {
                $protectedOk = $false
                Add-Result 'WARN' ('Protected service changed state: ' + [string]$obs.Name + ' is no longer present.')
            }
            continue
        }
        if (([string]$nowSt.State -ne [string]$obs.State) -or ([string]$nowSt.StartMode -ne [string]$obs.StartMode)) {
            $protectedOk = $false
            Add-Result 'WARN' ('Protected service changed: ' + [string]$obs.Name + ' ' + [string]$obs.State + '/' + [string]$obs.StartMode + ' -> ' + [string]$nowSt.State + '/' + [string]$nowSt.StartMode)
        }
    }
    if ($protectedOk) {
        Add-Result 'PASS' 'Protected services unchanged: DisplayEnhancementService, SensrSvc, SensorService, CaihongPogo were NEVER disabled, stopped or reconfigured.'
    }
    $hib = Get-HibernateEnabledObserved
    if ($hib -eq '0' -or $hib -eq 'not-set') {
        Add-Result 'PASS' ('Hibernate check: HibernateEnabled = ' + $hib + ' (hibernate was NOT enabled).')
    } else {
        Add-Result 'WARN' ('HibernateEnabled = ' + $hib + ' (pre-existing; this script never changed or enabled hibernate).')
    }
    Add-Result 'INFO' ('Apply complete. Backup: ' + $script:BackupPath + ' | Revert with: -Restore')
}

function Invoke-StandbyRestore {
    if (-not (Test-IsAdministrator)) {
        Add-Result 'FAIL' '-Restore requires Administrator privileges.'
        return
    }
    Write-Section 'Restore: Load Backup'
    if (-not (Test-Path -LiteralPath $script:BackupPath)) {
        Add-Result 'FAIL' ('Backup file not found: ' + $script:BackupPath)
        return
    }
    $backup = Read-BackupFile -Path $script:BackupPath
    if ($null -eq $backup) {
        Add-Result 'FAIL' ('Backup file is unreadable or corrupt: ' + $script:BackupPath)
        return
    }
    Add-Result 'INFO' ('Backup loaded: ' + $script:BackupPath + ' (created=' + [string]$backup.CreatedUtc + ', tool=' + [string]$backup.Tool + ')')

    Write-Section 'Restore: Power Settings'
    foreach ($row in @($backup.PowerSettings)) {
        if ($null -eq $row) { continue }
        $subGuid = [string]$row.SubGroupGuid
        $setGuid = [string]$row.SettingGuid
        $label = [string]$row.Id
        try {
            if ($null -ne $row.Ac) {
                Set-PowerSettingValue -Scope 'AC' -SubGroupGuid $subGuid -SettingGuid $setGuid -Value ([int]$row.Ac)
            }
            if ($null -ne $row.Dc) {
                Set-PowerSettingValue -Scope 'DC' -SubGroupGuid $subGuid -SettingGuid $setGuid -Value ([int]$row.Dc)
            }
            Add-Result 'INFO' ('Restored power setting ' + $label + ': AC=' + [string]$row.Ac + ', DC=' + [string]$row.Dc)
        } catch {
            Add-Result 'FAIL' ('Failed to restore power setting ' + $label + ': ' + $_.Exception.Message)
        }
    }
    Sync-ActivePowerScheme

    Write-Section 'Restore: Registry Values'
    foreach ($row in @($backup.Registry)) {
        if ($null -eq $row) { continue }
        try {
            $snap = [PSCustomObject]@{ Path = [string]$row.Path; Name = [string]$row.Name; Exists = [bool]$row.Exists; Kind = [string]$row.Kind; Value = $row.Value }
            Set-RegistryValueFromSnapshot -Snapshot $snap
            if ([bool]$row.Exists) {
                Add-Result 'INFO' ('Restored registry ' + [string]$row.Path + '\' + [string]$row.Name + ' = ' + [string]$row.Value + ' (' + [string]$row.Kind + ')')
            } else {
                Add-Result 'INFO' ('Removed registry value created by Apply: ' + [string]$row.Path + '\' + [string]$row.Name)
            }
        } catch {
            Add-Result 'FAIL' ('Failed to restore registry ' + [string]$row.Path + '\' + [string]$row.Name + ': ' + $_.Exception.Message)
        }
    }
    $restoreWomp = $false
    $restoreWop = $false
    foreach ($row in @($backup.Registry)) {
        if ($null -eq $row) { continue }
        if (-not [bool]$row.Exists) { continue }
        if ([string]$row.Name -eq '*WakeOnMagicPacket') {
            $v = [string]$row.Value
            if ($v -ne '0' -and $v -ne '') { $restoreWomp = $true }
        }
        if ([string]$row.Name -eq '*WakeOnPattern') {
            $v = [string]$row.Value
            if ($v -ne '0' -and $v -ne '') { $restoreWop = $true }
        }
    }
    try {
        $nics = @(Get-NetAdapter -IncludeHidden -ErrorAction Stop | Where-Object { $_.InterfaceDescription -like '*FastConnect*7800*' })
        foreach ($nic in $nics) {
            $wompMode = 'Disabled'
            $wopMode = 'Disabled'
            if ($restoreWomp) { $wompMode = 'Enabled' }
            if ($restoreWop) { $wopMode = 'Enabled' }
            Set-NetAdapterPowerManagement -Name $nic.Name -WakeOnMagicPacket $wompMode -WakeOnPattern $wopMode -NoRestart -ErrorAction Stop
            Add-Result 'INFO' ('Restored Set-NetAdapterPowerManagement ' + $nic.Name + ': WakeOnMagicPacket=' + $wompMode + ' WakeOnPattern=' + $wopMode + ' (NoRestart)')
        }
    } catch {
        Add-Result 'WARN' ('Set-NetAdapterPowerManagement restore skipped: ' + $_.Exception.Message)
    }

    Write-Section 'Restore: Verification'
    foreach ($row in @($backup.PowerSettings)) {
        if ($null -eq $row) { continue }
        $pair = Get-PowerSettingPair -SubGroupGuid ([string]$row.SubGroupGuid) -SettingGuid ([string]$row.SettingGuid)
        if (-not [bool]$pair.Found) {
            Add-Result 'FAIL' ('Verify restore power setting ' + [string]$row.Id + ': powercfg /query failed.')
            continue
        }
        $ok = $true
        if (($null -ne $row.Ac) -and ([int]$pair.Ac -ne [int]$row.Ac)) { $ok = $false }
        if (($null -ne $row.Dc) -and ([int]$pair.Dc -ne [int]$row.Dc)) { $ok = $false }
        if ($ok) {
            Add-Result 'PASS' ('Verify restored ' + [string]$row.Id + ': AC=' + [string]$pair.Ac + ', DC=' + [string]$pair.Dc)
        } else {
            Add-Result 'FAIL' ('Verify restored ' + [string]$row.Id + ': AC=' + [string]$pair.Ac + ' DC=' + [string]$pair.Dc + ' (backup AC=' + [string]$row.Ac + ' DC=' + [string]$row.Dc + ')')
        }
    }
    foreach ($row in @($backup.Registry)) {
        if ($null -eq $row) { continue }
        $snap = Get-RegistryValueSnapshot -Path ([string]$row.Path) -Name ([string]$row.Name)
        $ok = $false
        if ([bool]$row.Exists) {
            $ok = Test-RegistryValueMatchesDesired -Snapshot $snap -DesiredKind ([string]$row.Kind) -DesiredValue $row.Value
        } else {
            $ok = (-not [bool]$snap.Exists)
        }
        if ($ok) {
            Add-Result 'PASS' ('Verify restored registry ' + [string]$row.Path + '\' + [string]$row.Name)
        } else {
            Add-Result 'FAIL' ('Verify restored registry ' + [string]$row.Path + '\' + [string]$row.Name + ' mismatch (exists=' + [string]$snap.Exists + ' kind=' + [string]$snap.Kind + ' value=' + [string]$snap.Value + ')')
        }
    }
    Add-Result 'INFO' ('Restore complete. Backup kept at: ' + $script:BackupPath)
}

function Invoke-Main {
    $modeText = 'CheckOnly'
    if ($script:ModeApply) { $modeText = 'Apply' }
    if ($script:ModeRestore) { $modeText = 'Restore' }
    Write-Host ('OptimizeModernStandby.ps1 v' + $script:ScriptVersion + ' | mode=' + $modeText + ' | backup=' + $script:BackupPath)
    if ($script:ModeConflict) {
        Write-Host '[FAIL] Specify only one of -CheckOnly, -Apply or -Restore.'
        exit 2
    }
    if ($script:ModeApply) {
        Invoke-StandbyApply
    } elseif ($script:ModeRestore) {
        Invoke-StandbyRestore
    } else {
        Write-Section 'OptimizeModernStandby Audit (read-only)'
        Invoke-StandbyAudit
    }
    Write-Section 'Summary'
    Write-Host ('[INFO] Result: PASS=' + [string]$script:Counts['PASS'] + ' WARN=' + [string]$script:Counts['WARN'] + ' FAIL=' + [string]$script:Counts['FAIL'] + ' INFO=' + [string]$script:Counts['INFO'])
    Write-Host ('[INFO] Script: OptimizeModernStandby.ps1 v' + $script:ScriptVersion + ' | Backup: ' + $script:BackupPath)
    if ([int]$script:Counts['FAIL'] -gt 0) {
        Write-Host '[FAIL] One or more checks failed. Review the [FAIL] lines above.'
        exit 1
    }
    Write-Host '[ OK ] Finished without hard failures.'
    exit 0
}

Invoke-Main
