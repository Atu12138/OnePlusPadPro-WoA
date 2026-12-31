#requires -Version 5.1
<#
.SYNOPSIS
    Reversible Windows 11 ARM64 tablet debloat and background-drain optimizer
    for OnePlus Pad Pro (OPD2404 / caihong / SM8650 / Adreno 750).

.DESCRIPTION
    Daily-driver polish for Windows 11 ARM64 on OnePlus Pad Pro. Removes
    persistent background RAM and battery drains without removing apps,
    without touching drivers, and without modifying ANY Windows service state.

    Targets applied by -Apply:
      1. Taskbar Widgets and News and Interests:
           HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced
             TaskbarDa = 0 (DWORD)
           HKLM\SOFTWARE\Policies\Microsoft\Dsh
             AllowNewsAndInterests = 0 (DWORD)
         Stops the persistent Widgets WebView2 process and its background
         network, RAM and battery drain.
      2. Windows Search Bing web-search background calls:
           HKLM\SOFTWARE\Policies\Microsoft\Windows\Windows Search
             BingSearchEnabled = 0 (DWORD)
             DisableSearchBoxSuggestions = 1 (DWORD)
           HKCU\Software\Microsoft\Windows\CurrentVersion\Search
             BingSearchEnabled = 0 (DWORD)
           HKCU\Software\Policies\Microsoft\Windows\Explorer
             DisableSearchBoxSuggestions = 1 (DWORD)
         Keeps Start and Search instant and local, avoiding Bing web calls.
      3. Consumer Features, Suggested Content and Tailored Experiences:
           HKLM\SOFTWARE\Policies\Microsoft\Windows\CloudContent
             DisableWindowsConsumerFeatures = 1 (DWORD)
             DisableCloudOptimizedContent = 1 (DWORD)
             DisableTailoredExperiencesWithDiagnosticData = 1 (DWORD)
           HKCU\Software\Microsoft\Windows\CurrentVersion\Privacy
             TailoredExperiencesWithDiagnosticDataEnabled = 0 (DWORD)
           HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager
             SubscribedContent-310093Enabled = 0 (DWORD)
             SubscribedContent-338387Enabled = 0 (DWORD)
             SubscribedContent-338388Enabled = 0 (DWORD)
             SubscribedContent-338389Enabled = 0 (DWORD)
             SubscribedContent-338393Enabled = 0 (DWORD)
             SubscribedContent-338394Enabled = 0 (DWORD)
             SubscribedContent-353694Enabled = 0 (DWORD)
             SubscribedContent-353696Enabled = 0 (DWORD)
             SubscribedContent-353698Enabled = 0 (DWORD)
             SilentInstalledAppsEnabled = 0 (DWORD)
             SystemPaneSuggestionsEnabled = 0 (DWORD)
      4. Non-essential CEIP and CompatTelRunner telemetry scheduled tasks:
         Disables Application Experience, Customer Experience Improvement
         Program (CEIP), Autochk Proxy and Feedback Siuf tasks. The original
         enabled or disabled state is recorded per task.
      5. Microsoft Edge sleeping tabs and startup-boost battery tuning:
           HKLM\SOFTWARE\Policies\Microsoft\Edge
             StartupBoostEnabled = 0 (DWORD)
             BackgroundModeEnabled = 0 (DWORD)
             SleepingTabsEnabled = 1 (DWORD)
             SleepingTabsTimeout = 300 (DWORD)
         Edge does not stay resident or prelaunch when closed, while open
         background tabs sleep after 300 seconds to save RAM and battery.

    STRICT PROTECTION INVARIANTS:
      This script NEVER disables, stops, restarts or changes the start mode
      of any service. Protected services are never targeted and include:
      DisplayEnhancementService, SensrSvc, SensorService,
      WinDefend / SecurityHealthService / wscsvc (Windows Defender),
      wuauserv / UsoSvc / WaaSMedicSvc (Windows Update),
      InstallService / ClipSVC / AppXSvc / StateRepository (Microsoft Store),
      WinCaihongRemoteDbg, CaihongControlCenter, CaihongCornerGuard and
      WinShengGptGuard.

    BACKUP AND RESTORE:
      Before any change, every touched registry value (existence, kind and
      raw value), created-key status and every targeted scheduled task
      (existence and original enabled state) is written as JSON to:
        C:\ProgramData\CaihongDailyPolish\Win11TabletDebloat_backup.json
      An existing backup is never discarded: new entries are merged without
      overwriting the original pre-first-run snapshot. -Restore restores the
      exact original values, deletes values and keys that did not exist
      before, and re-enables tasks that were originally enabled.

.PARAMETER CheckOnly
    Read-only audit. Reports every registry target (OK or DRIFT), scheduled
    task state and protected-service invariants. Writes nothing (no registry,
    no tasks, no backup). Exit 0 when fully compliant, 1 when drift exists.

.PARAMETER Apply
    Requires Administrator. Captures and saves the JSON backup FIRST, then
    applies all registry targets and disables telemetry tasks, verifies each
    change by read-back and prints a summary. Exit 0 on success, 1 on failure.

.PARAMETER Restore
    Requires Administrator. Restores registry values, removes values and
    keys that did not exist before Apply, and restores scheduled task enabled
    state from the backup JSON. Exit 0 on success, 1 on failure.

.PARAMETER BackupPath
    Optional override for the JSON backup path. Default:
    C:\ProgramData\CaihongDailyPolish\Win11TabletDebloat_backup.json

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeWin11TabletDebloat.ps1 -CheckOnly

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeWin11TabletDebloat.ps1 -Apply

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeWin11TabletDebloat.ps1 -Restore

.NOTES
    Exit codes: 0 = compliant or success, 1 = drift or failure, 2 = usage error.
    Pure ASCII, PowerShell 5.1 compatible, idempotent, reversible via JSON.
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Apply,
    [switch]$Restore,
    [string]$BackupPath = 'C:\ProgramData\CaihongDailyPolish\Win11TabletDebloat_backup.json'
)

$ErrorActionPreference = 'Stop'

$script:ToolName = 'OptimizeWin11TabletDebloat.ps1'
$script:ToolVersion = '1.0.0'
$script:SchemaVersion = 1
$script:BackupPath = $BackupPath

# 25 DWORD registry targets: debloat, search, consumer content, Edge battery.
$script:RegistryTargets = @(
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; Name = 'TaskbarDa'; Kind = 'DWord'; Value = 0; Purpose = 'Disable taskbar Widgets WebView2 button' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Dsh'; Name = 'AllowNewsAndInterests'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Widgets News and Interests' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Windows\Windows Search'; Name = 'BingSearchEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Bing web results in Search policy' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Windows\Windows Search'; Name = 'DisableSearchBoxSuggestions'; Kind = 'DWord'; Value = 1; Purpose = 'Disable search box web suggestions policy' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\Search'; Name = 'BingSearchEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Bing web search for current user' },
    @{ Hive = 'HKCU'; Key = 'Software\Policies\Microsoft\Windows\Explorer'; Name = 'DisableSearchBoxSuggestions'; Kind = 'DWord'; Value = 1; Purpose = 'Disable Start menu search box web suggestions' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Windows\CloudContent'; Name = 'DisableWindowsConsumerFeatures'; Kind = 'DWord'; Value = 1; Purpose = 'Disable Windows Consumer Features' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Windows\CloudContent'; Name = 'DisableCloudOptimizedContent'; Kind = 'DWord'; Value = 1; Purpose = 'Disable cloud optimized suggested content' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Windows\CloudContent'; Name = 'DisableTailoredExperiencesWithDiagnosticData'; Kind = 'DWord'; Value = 1; Purpose = 'Disable tailored experiences policy' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\Privacy'; Name = 'TailoredExperiencesWithDiagnosticDataEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable tailored experiences using diagnostic data' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-310093Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Start menu welcome experience content' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-338387Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Windows Spotlight tips' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-338388Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Settings app suggestions' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-338389Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Windows welcome tips' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-338393Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Settings suggested content' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-338394Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable additional suggested content' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-353694Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable OOBE suggestion content 353694' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-353696Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable OOBE suggestion content 353696' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SubscribedContent-353698Enabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable OOBE suggestion content 353698' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SilentInstalledAppsEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable silent suggested app installation' },
    @{ Hive = 'HKCU'; Key = 'Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager'; Name = 'SystemPaneSuggestionsEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable SystemPane app suggestions' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Edge'; Name = 'StartupBoostEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Edge startup boost prelaunch' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Edge'; Name = 'BackgroundModeEnabled'; Kind = 'DWord'; Value = 0; Purpose = 'Disable Edge background mode when closed' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Edge'; Name = 'SleepingTabsEnabled'; Kind = 'DWord'; Value = 1; Purpose = 'Enable Edge sleeping tabs to save RAM' },
    @{ Hive = 'HKLM'; Key = 'SOFTWARE\Policies\Microsoft\Edge'; Name = 'SleepingTabsTimeout'; Kind = 'DWord'; Value = 300; Purpose = 'Put Edge background tabs to sleep after 300 seconds' }
)

# Non-essential CEIP and CompatTelRunner telemetry scheduled tasks.
$script:TelemetryTasks = @(
    '\Microsoft\Windows\Application Experience\Microsoft Compatibility Appraiser',
    '\Microsoft\Windows\Application Experience\ProgramDataUpdater',
    '\Microsoft\Windows\Application Experience\AitAgent',
    '\Microsoft\Windows\Autochk\Proxy',
    '\Microsoft\Windows\Customer Experience Improvement Program\Consolidator',
    '\Microsoft\Windows\Customer Experience Improvement Program\KernelCeipTask',
    '\Microsoft\Windows\Customer Experience Improvement Program\UsbCeip',
    '\Microsoft\Windows\Customer Experience Improvement Program\Uploader',
    '\Microsoft\Windows\Feedback\Siuf\DmClient',
    '\Microsoft\Windows\Feedback\Siuf\DmClientOnScenarioDownload'
)

# Services this script must NEVER disable, stop, restart or reconfigure.
$script:ProtectedServices = @(
    'DisplayEnhancementService',
    'SensrSvc',
    'SensorService',
    'SensorMonitoringService',
    'WinDefend',
    'SecurityHealthService',
    'wscsvc',
    'wuauserv',
    'UsoSvc',
    'WaaSMedicSvc',
    'InstallService',
    'ClipSVC',
    'AppXSvc',
    'StateRepository',
    'WinCaihongRemoteDbg',
    'CaihongControlCenter',
    'CaihongCornerGuard',
    'WinShengGptGuard'
)

# Self-check subset that must always remain present in ProtectedServices.
$script:MustProtectServices = @(
    'DisplayEnhancementService',
    'SensrSvc',
    'SensorService',
    'WinDefend',
    'wuauserv',
    'InstallService',
    'WinCaihongRemoteDbg',
    'CaihongControlCenter',
    'CaihongCornerGuard',
    'WinShengGptGuard'
)

function Show-Usage {
    Write-Host ('Usage: ' + $script:ToolName + ' -CheckOnly | -Apply | -Restore [-BackupPath <json>]')
    Write-Host '  -CheckOnly  Read-only audit (no writes, no backup). Exit 0 if compliant, 1 if drift.'
    Write-Host '  -Apply      Backup first, then apply debloat, Search and Edge battery targets plus telemetry task disable.'
    Write-Host '  -Restore    Restore original registry values and scheduled task states from the JSON backup.'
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

function Test-IsAdministrator {
    try {
        $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object -TypeName System.Security.Principal.WindowsPrincipal -ArgumentList $identity
        return $principal.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Get-RegistryHiveRoot {
    param([Parameter(Mandatory = $true)][string]$Hive)
    switch ($Hive.ToUpperInvariant()) {
        'HKLM' { return [Microsoft.Win32.Registry]::LocalMachine }
        'HKCU' { return [Microsoft.Win32.Registry]::CurrentUser }
        'HKCR' { return [Microsoft.Win32.Registry]::ClassesRoot }
        'HKU'  { return [Microsoft.Win32.Registry]::Users }
        'HKCC' { return [Microsoft.Win32.Registry]::CurrentConfig }
        default { throw ('Unsupported registry hive: ' + $Hive) }
    }
}

function Get-RegistryValueSnapshot {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key,
        [Parameter(Mandatory = $true)][string]$Name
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
    return ([string]$snap.Value -eq [string]$Target.Value)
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
        $sub.SetValue([string]$Target.Name, [int]$Target.Value, [Microsoft.Win32.RegistryValueKind]::DWord)
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
}

function Remove-RegistryValueIfPresent {
    param(
        [Parameter(Mandatory = $true)][string]$Hive,
        [Parameter(Mandatory = $true)][string]$Key,
        [Parameter(Mandatory = $true)][string]$Name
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

function Get-TaskPathAndName {
    param([Parameter(Mandatory = $true)][string]$FullPath)
    $idx = $FullPath.LastIndexOf('\')
    if ($idx -lt 0) {
        return [ordered]@{ TaskPath = '\'; TaskName = $FullPath }
    }
    return [ordered]@{
        TaskPath = $FullPath.Substring(0, $idx + 1)
        TaskName = $FullPath.Substring($idx + 1)
    }
}

function Get-TaskSnapshot {
    param([Parameter(Mandatory = $true)][string]$FullPath)
    $parts = Get-TaskPathAndName -FullPath $FullPath
    $taskPath = [string]$parts.TaskPath
    $taskName = [string]$parts.TaskName
    $snapshot = [ordered]@{
        Path = $FullPath
        TaskPath = $taskPath
        TaskName = $taskName
        Existed = $false
        Enabled = $false
        State = 'NotFound'
    }
    $task = $null
    try {
        $task = Get-ScheduledTask -TaskPath $taskPath -TaskName $taskName -ErrorAction SilentlyContinue
    } catch {
        $task = $null
    }
    if ($null -ne $task) {
        $stateText = [string]$task.State
        $snapshot.Existed = $true
        $snapshot.State = $stateText
        $snapshot.Enabled = -not ([string]::Equals($stateText, 'Disabled', [System.StringComparison]::OrdinalIgnoreCase))
    }
    return $snapshot
}

function Test-TaskTargetCompliant {
    param([Parameter(Mandatory = $true)][string]$FullPath)
    $snap = Get-TaskSnapshot -FullPath $FullPath
    if (-not [bool]$snap.Existed) { return $true }
    return (-not [bool]$snap.Enabled)
}

function Disable-TargetScheduledTask {
    param([Parameter(Mandatory = $true)]$Snapshot)
    if (-not [bool]$Snapshot.Existed) { return 'SkippedMissing' }
    if (-not [bool]$Snapshot.Enabled) { return 'AlreadyDisabled' }
    Disable-ScheduledTask -TaskPath ([string]$Snapshot.TaskPath) -TaskName ([string]$Snapshot.TaskName) | Out-Null
    return 'Disabled'
}

function Test-ProtectedServiceName {
    param([Parameter(Mandatory = $true)][string]$Name)
    foreach ($svc in $script:ProtectedServices) {
        if ([string]::Equals([string]$svc, $Name, [System.StringComparison]::OrdinalIgnoreCase)) {
            return $true
        }
    }
    return $false
}

function Assert-ProtectedServiceInvariants {
    foreach ($required in $script:MustProtectServices) {
        if (-not (Test-ProtectedServiceName -Name ([string]$required))) {
            throw ('Protected service invariant violated; guard list is missing: ' + [string]$required)
        }
    }
    foreach ($target in $script:RegistryTargets) {
        if (Test-ProtectedServiceName -Name ([string]$target.Name)) {
            throw ('Refusing to modify registry value matching a protected service: ' + [string]$target.Name)
        }
    }
    foreach ($taskPath in $script:TelemetryTasks) {
        $parts = Get-TaskPathAndName -FullPath ([string]$taskPath)
        if (Test-ProtectedServiceName -Name ([string]$parts.TaskName)) {
            throw ('Refusing to modify scheduled task matching a protected service: ' + [string]$parts.TaskName)
        }
    }
    return $script:ProtectedServices.Count
}

function New-EmptyDebloatBackup {
    $now = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    return [ordered]@{
        SchemaVersion = $script:SchemaVersion
        Tool = $script:ToolName
        ToolVersion = $script:ToolVersion
        CreatedUtc = $now
        UpdatedUtc = $now
        ComputerName = $env:COMPUTERNAME
        BackupPath = $script:BackupPath
        ProtectedServices = @($script:ProtectedServices)
        RegistryValues = @()
        ScheduledTasks = @()
    }
}

function Read-BackupFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    $utf8 = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
    $text = [System.IO.File]::ReadAllText($Path, $utf8)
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

function Merge-TaskBackupEntries {
    param($Existing, $Captured)
    $result = New-Object System.Collections.ArrayList
    $seen = @{}
    foreach ($entry in @($Existing)) {
        if ($null -eq $entry) { continue }
        $marker = ([string]$entry.Path).ToLowerInvariant()
        if (-not $seen.ContainsKey($marker)) {
            $seen[$marker] = $true
            [void]$result.Add($entry)
        }
    }
    foreach ($entry in @($Captured)) {
        if ($null -eq $entry) { continue }
        $marker = ([string]$entry.Path).ToLowerInvariant()
        if (-not $seen.ContainsKey($marker)) {
            $seen[$marker] = $true
            [void]$result.Add($entry)
        }
    }
    return @($result.ToArray())
}

function Save-BackupFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)]$Backup
    )
    $json = ConvertTo-Json -InputObject $Backup -Depth 12
    Write-Utf8NoBomFile -Path $Path -Text ($json + "`r`n")
}

function Restore-RegistryBackupEntry {
    param([Parameter(Mandatory = $true)]$Entry)
    $hive = [string]$Entry.Hive
    $key = [string]$Entry.Key
    $name = [string]$Entry.Name
    $existed = [bool]$Entry.Existed
    if (-not $existed) {
        Remove-RegistryValueIfPresent -Hive $hive -Key $key -Name $name
        return 'RemovedValue'
    }
    $kind = ConvertTo-RegistryValueKind -KindName ([string]$Entry.Kind)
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

function Restore-TaskBackupEntry {
    param([Parameter(Mandatory = $true)]$Entry)
    if (-not [bool]$Entry.Existed) { return 'SkippedMissingOriginal' }
    $taskPath = [string]$Entry.TaskPath
    $taskName = [string]$Entry.TaskName
    $wantEnabled = [bool]$Entry.Enabled
    $current = $null
    try {
        $current = Get-ScheduledTask -TaskPath $taskPath -TaskName $taskName -ErrorAction SilentlyContinue
    } catch {
        $current = $null
    }
    if ($null -eq $current) { return 'SkippedTaskAbsent' }
    $currentlyEnabled = -not ([string]::Equals([string]$current.State, 'Disabled', [System.StringComparison]::OrdinalIgnoreCase))
    if ($wantEnabled) {
        if (-not $currentlyEnabled) {
            Enable-ScheduledTask -TaskPath $taskPath -TaskName $taskName | Out-Null
            return 'Enabled'
        }
        return 'AlreadyEnabled'
    }
    if ($currentlyEnabled) {
        Disable-ScheduledTask -TaskPath $taskPath -TaskName $taskName | Out-Null
        return 'Disabled'
    }
    return 'AlreadyDisabled'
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

function Invoke-CheckOnly {
    Write-Host '=== Caihong Win11 Tablet Debloat Audit (CheckOnly, read-only) ===' -ForegroundColor Cyan
    $protectedCount = Assert-ProtectedServiceInvariants
    Write-Host ('[PROTECTED] ' + $protectedCount + ' protected services are never disabled, stopped or modified by this script:')
    Write-Host ('            ' + ($script:ProtectedServices -join ', '))
    Write-Host ''
    $drift = 0
    $okCount = 0
    Write-Host '--- Registry targets ---'
    foreach ($target in $script:RegistryTargets) {
        $snap = Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name)
        $lineName = ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
        $isOk = Test-RegistryTargetCompliant -Target $target
        if ($isOk) {
            $okCount++
            Write-Host ('[OK]    ' + $lineName + ' = ' + [string]$target.Value + ' (' + [string]$target.Kind + ')')
        } else {
            $drift++
            $currentText = 'MISSING'
            if ([bool]$snap.Existed) {
                $currentText = ([string]$snap.Value + ' (' + [string]$snap.Kind + ')')
            }
            Write-Host ('[DRIFT] ' + $lineName + ' expected ' + [string]$target.Value + ' (' + [string]$target.Kind + ') current ' + $currentText) -ForegroundColor Yellow
        }
    }
    Write-Host ''
    Write-Host '--- Telemetry scheduled tasks ---'
    foreach ($taskPath in $script:TelemetryTasks) {
        $snap = Get-TaskSnapshot -FullPath ([string]$taskPath)
        if (-not [bool]$snap.Existed) {
            $okCount++
            Write-Host ('[OK]    ' + [string]$taskPath + ' (not present)')
        } elseif (-not [bool]$snap.Enabled) {
            $okCount++
            Write-Host ('[OK]    ' + [string]$taskPath + ' (disabled)')
        } else {
            $drift++
            Write-Host ('[DRIFT] ' + [string]$taskPath + ' (state=' + [string]$snap.State + ', expected disabled)') -ForegroundColor Yellow
        }
    }
    Write-Host ''
    Write-Host ('[SUMMARY] compliant=' + $okCount + ' drift=' + $drift + ' total=' + ($okCount + $drift))
    if ($drift -eq 0) {
        Write-Host '[RESULT] COMPLIANT - no changes needed.' -ForegroundColor Green
        return 0
    }
    Write-Host '[RESULT] DRIFT DETECTED - run with -Apply to optimize.' -ForegroundColor Yellow
    return 1
}

function Invoke-Apply {
    Write-Host '=== Caihong Win11 Tablet Debloat Apply ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -Apply.' -ForegroundColor Red
        return 1
    }
    [void](Assert-ProtectedServiceInvariants)
    Write-Host ('[PROTECTED] Guard active; never modifying services: ' + ($script:ProtectedServices -join ', '))

    # Step 1: load existing backup (if any) and capture current state BEFORE any change.
    $existingBackup = Read-BackupFile -Path $script:BackupPath
    $backup = New-EmptyDebloatBackup
    if ($null -ne $existingBackup) {
        if ($null -ne $existingBackup.CreatedUtc) { $backup.CreatedUtc = [string]$existingBackup.CreatedUtc }
        if ($null -ne $existingBackup.BackupPath) { $backup.BackupPath = [string]$existingBackup.BackupPath }
    }
    $capturedRegistry = New-Object System.Collections.ArrayList
    foreach ($target in $script:RegistryTargets) {
        $snapshot = Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name)
        [void]$capturedRegistry.Add($snapshot)
    }
    $capturedTasks = New-Object System.Collections.ArrayList
    foreach ($taskPath in $script:TelemetryTasks) {
        $taskSnapshot = Get-TaskSnapshot -FullPath ([string]$taskPath)
        [void]$capturedTasks.Add($taskSnapshot)
    }
    $existingRegistry = @()
    $existingTasks = @()
    if ($null -ne $existingBackup) {
        if ($null -ne $existingBackup.RegistryValues) { $existingRegistry = @($existingBackup.RegistryValues) }
        if ($null -ne $existingBackup.ScheduledTasks) { $existingTasks = @($existingBackup.ScheduledTasks) }
    }
    $backup.RegistryValues = @(Merge-RegistryBackupEntries -Existing $existingRegistry -Captured @($capturedRegistry.ToArray()))
    $backup.ScheduledTasks = @(Merge-TaskBackupEntries -Existing $existingTasks -Captured @($capturedTasks.ToArray()))
    $backup.ProtectedServices = @($script:ProtectedServices)
    $backup.UpdatedUtc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')

    # Step 2: persist the backup JSON BEFORE any registry or task modification.
    Save-BackupFile -Path $script:BackupPath -Backup $backup
    Write-Host ('[BACKUP] Saved original state to ' + $script:BackupPath)

    # Step 3: apply registry targets and verify each one by read-back.
    $changed = 0
    $alreadyOk = 0
    $failed = 0
    Write-Host ''
    Write-Host '--- Applying registry targets ---'
    foreach ($target in $script:RegistryTargets) {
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
            $failed++
            Write-Host ('[FAIL]    ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    # Step 4: disable telemetry scheduled tasks and verify each one by read-back.
    Write-Host ''
    Write-Host '--- Disabling telemetry scheduled tasks ---'
    foreach ($taskPath in $script:TelemetryTasks) {
        try {
            if (Test-TaskTargetCompliant -FullPath ([string]$taskPath)) {
                $alreadyOk++
                Write-Host ('[OK]      ' + [string]$taskPath + ' already disabled or absent')
            } else {
                $snapshot = Get-TaskSnapshot -FullPath ([string]$taskPath)
                $action = Disable-TargetScheduledTask -Snapshot $snapshot
                if (Test-TaskTargetCompliant -FullPath ([string]$taskPath)) {
                    $changed++
                    Write-Host ('[CHANGED] ' + [string]$taskPath + ' (' + [string]$action + ')')
                } else {
                    $failed++
                    Write-Host ('[FAIL]    ' + [string]$taskPath + ' verification mismatch after disable') -ForegroundColor Red
                }
            }
        } catch {
            $failed++
            Write-Host ('[FAIL]    ' + [string]$taskPath + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host ('[SUMMARY] changed=' + $changed + ' already_ok=' + $alreadyOk + ' failed=' + $failed)
    if ($failed -gt 0) {
        Write-Host '[RESULT] APPLY COMPLETED WITH FAILURES - inspect [FAIL] lines; backup is at ' + $script:BackupPath -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] APPLY SUCCESS - all targets verified.' -ForegroundColor Green
    return 0
}

function Invoke-Restore {
    Write-Host '=== Caihong Win11 Tablet Debloat Restore ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -Restore.' -ForegroundColor Red
        return 1
    }
    [void](Assert-ProtectedServiceInvariants)
    if (-not (Test-Path -LiteralPath $script:BackupPath -PathType Leaf)) {
        Write-Host ('[FAIL] Backup file not found: ' + $script:BackupPath) -ForegroundColor Red
        return 1
    }
    $backup = Read-BackupFile -Path $script:BackupPath
    $registryEntries = @()
    $taskEntries = @()
    if ($null -ne $backup.RegistryValues) { $registryEntries = @($backup.RegistryValues) }
    if ($null -ne $backup.ScheduledTasks) { $taskEntries = @($backup.ScheduledTasks) }
    $failed = 0
    $restored = 0
    Write-Host ''
    Write-Host '--- Restoring registry values ---'
    foreach ($entry in $registryEntries) {
        $lineName = ([string]$entry.Hive + '\' + [string]$entry.Key + '\' + [string]$entry.Name)
        try {
            $action = Restore-RegistryBackupEntry -Entry $entry
            $restored++
            Write-Host ('[RESTORED] ' + $lineName + ' (' + [string]$action + ')')
        } catch {
            $failed++
            Write-Host ('[FAIL]     ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }
    $removedKeys = Remove-CreatedEmptyRegistryKeys -Entries $registryEntries
    if ($removedKeys -gt 0) {
        Write-Host ('[CLEANUP] Removed ' + $removedKeys + ' policy registry key(s) that did not exist before Apply.')
    }
    Write-Host ''
    Write-Host '--- Restoring scheduled tasks ---'
    foreach ($entry in $taskEntries) {
        $lineName = [string]$entry.Path
        try {
            $action = Restore-TaskBackupEntry -Entry $entry
            $restored++
            Write-Host ('[RESTORED] ' + $lineName + ' (' + [string]$action + ')')
        } catch {
            $failed++
            Write-Host ('[FAIL]     ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }
    Write-Host ''
    Write-Host ('[SUMMARY] restored=' + $restored + ' failed=' + $failed)
    if ($failed -gt 0) {
        Write-Host '[RESULT] RESTORE COMPLETED WITH FAILURES - inspect [FAIL] lines.' -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] RESTORE SUCCESS - original state restored.' -ForegroundColor Green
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
