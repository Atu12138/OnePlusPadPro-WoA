#requires -Version 5.1
<#
.SYNOPSIS
    Chinese enterprise e-banking (ABC / ICBC / PSBC) + USB U-Key readiness
    optimizer for OnePlus Pad Pro Windows 11 ARM64 (3000x2120, 200% DPI).

.DESCRIPTION
    Daily-driver polish for running Chinese enterprise online banking clients
    (Agricultural Bank of China, Industrial and Commercial Bank of China,
    Postal Savings Bank of China) with USB U-Keys (Tendyron, FeiTian, HDZB,
    CIDCPSBC) on Windows 11 ARM64 (OnePlus Pad Pro, 3000x2120, 200% DPI).

    Every change is 100% safe, reversible, idempotent, user-mode only and
    uses zero kernel hacks or driver modifications.

    Targets applied by -Apply (after the JSON backup has been written):
      1. USB U-Key anti-disconnect:
           powercfg /setacvalueindex SCHEME_CURRENT <USB subgroup> <selective suspend> 0
           powercfg /setdcvalueindex SCHEME_CURRENT <USB subgroup> <selective suspend> 0
           powercfg /setactive SCHEME_CURRENT
           Subgroup 2a737441-1930-4402-8d77-b2bebba308a3, setting
           48e6b7a6-50f5-4782-a5d4-53bb8f07e226 -> 0 for both AC and DC.
         Disables USB hub selective power-off via WMI root\wmi
         MSPower_DeviceEnable (Enable=$false for USB\ROOT_HUB* and Generic
         Hub instances, errors ignored gracefully).
         Suppresses U-Key virtual CD-ROM AutoPlay popups:
           HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Explorer
             NoDriveTypeAutoRun = 0xB5 (DWORD)
      2. SmartCard & Certificate Propagation services:
           SCardSvr and CertPropSvc StartupType = Automatic and Running, so
           CCID / CNG U-Key certificates sync into the Windows Personal store.
      3. Microsoft Edge SleepingTabsBlockedForUrls whitelist:
           HKLM\SOFTWARE\Policies\Microsoft\Edge\SleepingTabsBlockedForUrls
           Ensures the 6 bank/local URL patterns exist (without wiping any
           unrelated existing entries):
             [*.]abchina.com, [*.]abchina.com.cn, [*.]icbc.com.cn,
             [*.]psbc.com, 127.0.0.1, localhost
      4. 3K High-DPI clarity for installed x86 bank GUI executables:
           HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers
           Registers '~ GDIDPISCALING DPIUNAWARE' for auto-discovered bank
           GUI EXEs across BOTH C:\Program Files (x86) and C:\Program Files
           (bounded depth 3, skipping unins*/setup*/uninstall* dirs):
             PSBC ClientEBank: ClientEBankPSBC.exe, EBankTool.exe,
               ClientEBankLoading.exe
             PSBC PowerAssist: PowerAssistPSBC.exe, PowerAssistLoading.exe
             Infosec PSBCNetSignCNG: PSBCNetSignCNG.exe, x86\PinInput.exe
             ICBC: ICBCEbankTools\ICBCSetupIntegration (ICBCEBankAssist.exe,
               RunEBank.exe), ICBCEbankTools (Tendyron\D4Tool_ICBC.exe,
               ICBCEbankPlugin\icbc_TDR_usbkey_edge.exe)
             ABC: ABC* install dirs under both Program Files roots plus the
               parent directory resolved from the abcEBService service
               registry ImagePath (when installed)
           so U-Key PIN dialogs stay crisp and never clip OK buttons at 200% DPI.
      5. -CheckOnly health audit (zero writes):
           SysWOW64 MSVCP120.dll / MSVCR120.dll exist + size > 64KB + valid
           x86 PE (machine 0x014C), USB selective suspend AC/DC, SCardSvr,
           CertPropSvc, the 5 x86 bank background services + CSIIPowerService
           process, Edge whitelist coverage, read-only Edge Permanent IE Mode
           policy audit (InternetExplorerIntegrationLevel == 1 and
           InternetExplorerIntegrationSiteList -> existing
           edge_ie_sitelist.xml; informational PASS/INFO only, never fails),
           NoDriveTypeAutoRun, AppCompat Layers, MSPower_DeviceEnable,
           attached USB U-Keys / SmartCard readers via
           Get-PnpDevice -PresentOnly.

    OPTIONAL CONVENIENCE SWITCHES (never triggered by -Apply):
      -BankingServicesOnly  start the 5 x86 bank background services
      -StopBankingServices  stop the 5 x86 bank background services to save
                            battery outside banking hours.
      Services: abcEBService, ICBC Daemon Service, OnKey Service _ICBC,
      HDZB_Service_PSBC, PSBCNetSignCNGGuardService.
      -Apply NEVER stops these services; it keeps them running.

    STRICT SAFETY GUARD INVARIANTS:
      This script NEVER disables, stops, restarts or reconfigures
      DisplayEnhancementService. It NEVER touches EnableRuntimeIfpc or any
      Adreno750 / QcomPower driver registry keys. Assert-SafetyInvariants is
      executed before every mode and refuses to proceed if a protected service
      or forbidden registry token ever appears in a managed target.

    BACKUP AND RESTORE:
      Before ANY write, the full pre-change state (power scheme USB selective
      suspend AC/DC, MSPower_DeviceEnable hub states, NoDriveTypeAutoRun,
      Edge SleepingTabsBlockedForUrls original entries, AppCompat Layers
      entries, SCardSvr / CertPropSvc service states) is written as JSON to:
        C:\ProgramData\CaihongDailyPolish\BankEBank_backup.json
      The first snapshot is preserved across repeated -Apply calls (existing
      entries are merged, never overwritten). -Restore reverts every touched
      setting, deletes values/keys that did not exist before, and restores
      original service start modes and states.

.PARAMETER CheckOnly
    Read-only health audit (default when no mode switch is given). Performs
    zero writes and does not create or modify the backup file. Exit 0 when
    compliant, 1 when drift is detected.

.PARAMETER Apply
    Idempotent apply: writes the full JSON backup first, then configures all
    five target areas. Does NOT stop the bank background services.

.PARAMETER Restore
    Restores everything from the JSON backup at BackupPath.

.PARAMETER BankingServicesOnly
    Convenience switch: starts the 5 x86 bank background services.

.PARAMETER StopBankingServices
    Convenience switch: stops the 5 x86 bank background services outside
    banking hours to save battery. Not part of -Apply.

.PARAMETER BackupPath
    JSON backup path. Default: C:\ProgramData\CaihongDailyPolish\BankEBank_backup.json

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeBankEBank.ps1 -CheckOnly

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeBankEBank.ps1 -Apply

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeBankEBank.ps1 -Restore

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\OptimizeBankEBank.ps1 -StopBankingServices

.NOTES
    Exit codes: 0 = compliant or success, 1 = drift or failure, 2 = usage error.
    Version 1.1.0: dual Program Files (x86) / Program Files depth-3 High-DPI
    discovery for ABC / ICBC / PSBC, abcEBService ImagePath parent discovery,
    and read-only Edge Permanent IE Mode audit in -CheckOnly.
    Pure ASCII, PowerShell 5.1 compatible, idempotent, reversible via JSON.
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$Apply,
    [switch]$Restore,
    [switch]$BankingServicesOnly,
    [switch]$StopBankingServices,
    [string]$BackupPath = 'C:\ProgramData\CaihongDailyPolish\BankEBank_backup.json'
)

$ErrorActionPreference = 'Stop'

$script:ToolName = 'OptimizeBankEBank.ps1'
$script:ToolVersion = '1.1.0'
$script:SchemaVersion = 1
$script:BackupPath = $BackupPath

# USB selective suspend power setting identifiers.
$script:UsbSubgroupGuid = '2a737441-1930-4402-8d77-b2bebba308a3'
$script:UsbSuspendSettingGuid = '48e6b7a6-50f5-4782-a5d4-53bb8f07e226'

# AutoPlay suppression policy value.
$script:ExplorerPolicyKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Explorer'
$script:NoDriveTypeAutoRunValue = 0xB5

# Edge policy key and the 6 bank/local URL whitelist patterns.
$script:EdgeWhitelistKey = 'SOFTWARE\Policies\Microsoft\Edge\SleepingTabsBlockedForUrls'
$script:EdgeWhitelistPatterns = @(
    '[*.]abchina.com',
    '[*.]abchina.com.cn',
    '[*.]icbc.com.cn',
    '[*.]psbc.com',
    '127.0.0.1',
    'localhost'
)

# Edge Permanent IE Mode policy (read-only informational audit in -CheckOnly).
$script:EdgeIeModePolicyKey = 'SOFTWARE\Policies\Microsoft\Edge'
$script:EdgeIeModeLevelValueName = 'InternetExplorerIntegrationLevel'
$script:EdgeIeModeSiteListValueName = 'InternetExplorerIntegrationSiteList'
$script:EdgeIeModeExpectedLevel = 1
$script:EdgeIeModeSiteListFileName = 'edge_ie_sitelist.xml'

# High-DPI compatibility layer flags for x86 bank GUI executables.
$script:LayersKey = 'SOFTWARE\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'
$script:HighDpiLayerFlags = '~ GDIDPISCALING DPIUNAWARE'
$script:HighDpiLayerToken = 'GDIDPISCALING'

# SmartCard services that must be Automatic + Running for CNG/CCID U-Keys.
$script:SmartCardServices = @('SCardSvr', 'CertPropSvc')

# The 5 x86 bank background services (never stopped by -Apply).
$script:BankingServices = @(
    'abcEBService',
    'ICBC Daemon Service',
    'OnKey Service _ICBC',
    'HDZB_Service_PSBC',
    'PSBCNetSignCNGGuardService'
)
$script:BankingBackgroundProcesses = @('CSIIPowerService')

# Protected services this script must NEVER modify or stop.
$script:ProtectedServices = @('DisplayEnhancementService')

# Registry path tokens that must NEVER appear in a managed target.
$script:ForbiddenRegistryTokens = @(
    'DisplayEnhancementService',
    'EnableRuntimeIfpc',
    'Adreno750',
    'QcomPower'
)

# x86 VC++ 2013 runtime DLLs required by x86 bank clients on ARM64 Windows.
$script:VcRuntimeDlls = @(
    'C:\Windows\SysWOW64\MSVCP120.dll',
    'C:\Windows\SysWOW64\MSVCR120.dll'
)
$script:MinRuntimeDllBytes = 65536
$script:ExpectedX86Machine = 0x014C

# PnP device match pattern for attached USB U-Keys / SmartCard readers.
$script:UKeyDevicePattern = '(?i)(TENDYRON|FEITIAN|CIDCPSBC|HDZB|SMARTCARD|USBSTOR|(?<![A-Za-z])FT(?![A-Za-z]))'

# DWORD registry targets managed by -Apply.
$script:RegistryTargets = @(
    @{ Hive = 'HKLM'; Key = $script:ExplorerPolicyKey; Name = 'NoDriveTypeAutoRun'; Kind = 'DWord'; Value = 0xB5; Purpose = 'Disable AutoPlay/AutoRun on U-Key virtual CD-ROM and removable drives' }
)

$script:AuditPass = 0
$script:AuditFail = 0
$script:AuditWarn = 0

function Show-Usage {
    Write-Host ('Usage: ' + $script:ToolName + ' [-CheckOnly | -Apply | -Restore | -BankingServicesOnly | -StopBankingServices] [-BackupPath <json>]')
    Write-Host '  -CheckOnly            Read-only health audit (default when no switch is given). Exit 0 if compliant, 1 if drift.'
    Write-Host '  -Apply                Backup first, then apply USB U-Key, SmartCard, Edge whitelist and High-DPI Layers targets.'
    Write-Host '  -Restore              Restore all touched settings from the JSON backup.'
    Write-Host '  -BankingServicesOnly  Start the 5 x86 bank background services.'
    Write-Host '  -StopBankingServices  Stop the 5 x86 bank background services to save battery outside banking hours.'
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

function Get-ObjectPropertyValue {
    param(
        $Object,
        [Parameter(Mandatory = $true)][string]$Name
    )
    if ($null -eq $Object) { return $null }
    if ($Object -is [System.Collections.IDictionary]) {
        if ($Object.Contains($Name)) { return $Object[$Name] }
        return $null
    }
    $prop = $Object.PSObject.Properties[$Name]
    if ($null -ne $prop) { return $prop.Value }
    return $null
}

function Test-ObjectHasProperty {
    param(
        $Object,
        [Parameter(Mandatory = $true)][string]$Name
    )
    if ($null -eq $Object) { return $false }
    if ($Object -is [System.Collections.IDictionary]) {
        return $Object.Contains($Name)
    }
    return ($null -ne $Object.PSObject.Properties[$Name])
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
    if (Test-RegistryTargetCompliant -Target $Target) { return 'unchanged' }
    $root = Get-RegistryHiveRoot -Hive ([string]$Target.Hive)
    $sub = $null
    try {
        $sub = $root.CreateSubKey([string]$Target.Key)
        if ($null -eq $sub) { throw ('Could not open registry key for write: ' + [string]$Target.Key) }
        $kind = [Microsoft.Win32.RegistryValueKind]::DWord
        if ([string]$Target.Kind -eq 'String') { $kind = [Microsoft.Win32.RegistryValueKind]::String }
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
            $sub.SetValue([string]$Target.Name, [int]$Target.Value, $kind)
        } else {
            $sub.SetValue([string]$Target.Name, [string]$Target.Value, $kind)
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return 'updated'
}

function Restore-RegistryBackupEntry {
    param([Parameter(Mandatory = $true)]$Entry)
    $hive = [string](Get-ObjectPropertyValue $Entry 'Hive')
    $keyPath = [string](Get-ObjectPropertyValue $Entry 'Key')
    $name = [string](Get-ObjectPropertyValue $Entry 'Name')
    $existed = [bool](Get-ObjectPropertyValue $Entry 'Existed')
    $root = Get-RegistryHiveRoot -Hive $hive
    $sub = $null
    try {
        if ($existed) {
            $sub = $root.CreateSubKey($keyPath)
            if ($null -eq $sub) { throw ('Could not open registry key for restore: ' + $keyPath) }
            $kindName = [string](Get-ObjectPropertyValue $Entry 'Kind')
            $value = Get-ObjectPropertyValue $Entry 'Value'
            $valueBase64 = Get-ObjectPropertyValue $Entry 'ValueBase64'
            if ($kindName -eq 'Binary') {
                $bytes = [byte[]]@()
                if ($null -ne $valueBase64 -and [string]$valueBase64 -ne '') {
                    $bytes = [Convert]::FromBase64String([string]$valueBase64)
                }
                $sub.SetValue($name, [byte[]]$bytes, [Microsoft.Win32.RegistryValueKind]::Binary)
            } elseif ($kindName -eq 'MultiString') {
                $sub.SetValue($name, [string[]]@($value), [Microsoft.Win32.RegistryValueKind]::MultiString)
            } else {
                $kind = ConvertTo-RegistryValueKind -KindName $kindName
                if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
                    $sub.SetValue($name, [int]$value, $kind)
                } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
                    $sub.SetValue($name, [long]$value, $kind)
                } else {
                    $sub.SetValue($name, [string]$value, $kind)
                }
            }
            return 'restored'
        }
        $sub = $root.OpenSubKey($keyPath, $true)
        if ($null -eq $sub) { return 'absent' }
        $found = $false
        foreach ($candidate in @($sub.GetValueNames())) {
            if ([string]::Equals([string]$candidate, $name, [System.StringComparison]::OrdinalIgnoreCase)) {
                $found = $true
                break
            }
        }
        if (-not $found) { return 'absent' }
        $sub.DeleteValue($name, $false)
        return 'removed'
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
}

function Remove-EmptyRegistryKeyIfCreated {
    param([Parameter(Mandatory = $true)]$Entry)
    $keyExistedRaw = Get-ObjectPropertyValue $Entry 'KeyExisted'
    if ($null -eq $keyExistedRaw) { return $false }
    if ([bool]$keyExistedRaw) { return $false }
    $hive = [string](Get-ObjectPropertyValue $Entry 'Hive')
    $keyPath = [string](Get-ObjectPropertyValue $Entry 'Key')
    if ([string]::IsNullOrEmpty($hive) -or [string]::IsNullOrEmpty($keyPath)) { return $false }
    try {
        $root = Get-RegistryHiveRoot -Hive $hive
        $sub = $root.OpenSubKey($keyPath, $false)
        if ($null -eq $sub) { return $false }
        $hasValues = ($sub.ValueCount -gt 0)
        $hasSubKeys = ($sub.SubKeyCount -gt 0)
        $sub.Close()
        if ($hasValues -or $hasSubKeys) { return $false }
        $root.DeleteSubKey($keyPath, $false)
        return $true
    } catch {
        return $false
    }
}

function Assert-SafetyInvariants {
    foreach ($svc in $script:ProtectedServices) {
        if ($script:SmartCardServices -contains $svc) {
            throw ('Safety guard: protected service listed in SmartCardServices: ' + $svc)
        }
        if ($script:BankingServices -contains $svc) {
            throw ('Safety guard: protected service listed in BankingServices: ' + $svc)
        }
    }
    $managedKeys = @()
    foreach ($target in $script:RegistryTargets) {
        $managedKeys += ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
    }
    $managedKeys += $script:EdgeWhitelistKey
    $managedKeys += $script:LayersKey
    foreach ($entry in $managedKeys) {
        foreach ($token in $script:ForbiddenRegistryTokens) {
            if ($entry -match [regex]::Escape($token)) {
                throw ('Safety guard: forbidden registry target token "' + $token + '" found in ' + $entry)
            }
        }
    }
    return $true
}

function Invoke-PowercfgCommand {
    param([Parameter(Mandatory = $true)][string[]]$Arguments)
    $result = [ordered]@{ ExitCode = 1; Lines = @() }
    $previousEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $raw = @(& powercfg.exe @Arguments 2>&1)
        $result.ExitCode = [int]$LASTEXITCODE
        $textLines = @()
        foreach ($item in $raw) {
            if ($null -eq $item) { continue }
            $textLines += [string]$item
        }
        $result.Lines = @($textLines)
    } catch {
        $result.ExitCode = 1
        $result.Lines = @()
    } finally {
        $ErrorActionPreference = $previousEap
    }
    return $result
}

function Get-PowerSchemeUsbSuspend {
    $result = [ordered]@{ Captured = $false; AC = $null; DC = $null }
    $run = Invoke-PowercfgCommand -Arguments @('/query', 'SCHEME_CURRENT', $script:UsbSubgroupGuid, $script:UsbSuspendSettingGuid)
    $values = @()
    foreach ($line in @($run.Lines)) {
        $match = [regex]::Match([string]$line, ':\s*0x([0-9A-Fa-f]{1,8})\s*$')
        if ($match.Success) {
            $values += [Convert]::ToInt32($match.Groups[1].Value, 16)
        }
    }
    if ($values.Count -ge 2) {
        $result.Captured = $true
        $result.AC = [int]$values[0]
        $result.DC = [int]$values[1]
    }
    return $result
}

function Set-PowerSchemeUsbSuspend {
    param(
        [Parameter(Mandatory = $true)][int]$ACValue,
        [Parameter(Mandatory = $true)][int]$DCValue
    )
    $ok = $true
    try {
        $runAc = Invoke-PowercfgCommand -Arguments @('/setacvalueindex', 'SCHEME_CURRENT', $script:UsbSubgroupGuid, $script:UsbSuspendSettingGuid, [string]$ACValue)
        if ([int]$runAc.ExitCode -ne 0) { $ok = $false }
        $runDc = Invoke-PowercfgCommand -Arguments @('/setdcvalueindex', 'SCHEME_CURRENT', $script:UsbSubgroupGuid, $script:UsbSuspendSettingGuid, [string]$DCValue)
        if ([int]$runDc.ExitCode -ne 0) { $ok = $false }
        $runActive = Invoke-PowercfgCommand -Arguments @('/setactive', 'SCHEME_CURRENT')
        if ([int]$runActive.ExitCode -ne 0) { $ok = $false }
    } catch {
        $ok = $false
    }
    return $ok
}

function Get-UsbHubPowerInstances {
    $list = @()
    $hubIds = @()
    try {
        $pnpHubs = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
            ([string]$_.Class -eq 'USB') -and (([string]$_.FriendlyName -match '(?i)hub') -or ([string]$_.InstanceId -match '(?i)ROOT_HUB|GENERIC_HUB'))
        })
        foreach ($pnpHub in $pnpHubs) {
            if ($null -eq $pnpHub) { continue }
            $hubIds += [string]$pnpHub.InstanceId
        }
    } catch {
    }
    try {
        $all = @(Get-CimInstance -Namespace 'root/wmi' -ClassName 'MSPower_DeviceEnable' -ErrorAction SilentlyContinue)
        foreach ($item in $all) {
            if ($null -eq $item) { continue }
            $id = [string]$item.InstanceName
            if ($id -match '(?i)ROOT_HUB|GENERIC_HUB' -or ($hubIds -contains $id)) {
                $list += $item
            }
        }
    } catch {
    }
    return $list
}

function Get-EdgeWhitelistState {
    $keyExisted = $false
    $entries = @()
    $root = [Microsoft.Win32.Registry]::LocalMachine
    $sub = $null
    try {
        $sub = $root.OpenSubKey($script:EdgeWhitelistKey, $false)
        if ($null -ne $sub) {
            $keyExisted = $true
            foreach ($valueName in @($sub.GetValueNames())) {
                $kind = $sub.GetValueKind($valueName)
                if ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
                    $entries += [ordered]@{ Name = [string]$valueName; Value = [string]$sub.GetValue($valueName) }
                }
            }
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    $existing = @()
    foreach ($entry in @($entries)) { $existing += ([string]$entry.Value).Trim().ToLowerInvariant() }
    $missing = @()
    foreach ($pattern in $script:EdgeWhitelistPatterns) {
        if ($existing -notcontains $pattern.ToLowerInvariant()) { $missing += $pattern }
    }
    return [ordered]@{
        KeyExisted = $keyExisted
        Entries = @($entries)
        Missing = @($missing)
        Compliant = ($missing.Count -eq 0)
    }
}

function Add-EdgeWhitelistPatterns {
    $added = @()
    $root = [Microsoft.Win32.Registry]::LocalMachine
    $sub = $null
    try {
        $sub = $root.CreateSubKey($script:EdgeWhitelistKey)
        if ($null -eq $sub) { return $added }
        $existing = @()
        $usedNames = @()
        foreach ($valueName in @($sub.GetValueNames())) {
            $usedNames += [string]$valueName
            $existing += ([string]$sub.GetValue($valueName)).Trim().ToLowerInvariant()
        }
        $nextIndex = 1
        foreach ($name in $usedNames) {
            $num = 0
            if ([int]::TryParse([string]$name, [ref]$num)) {
                if ($num -ge $nextIndex) { $nextIndex = $num + 1 }
            }
        }
        foreach ($pattern in $script:EdgeWhitelistPatterns) {
            $norm = $pattern.ToLowerInvariant()
            if ($existing -contains $norm) { continue }
            $valueName = [string]$nextIndex
            while ($usedNames -contains $valueName) {
                $nextIndex++
                $valueName = [string]$nextIndex
            }
            $sub.SetValue($valueName, $pattern, [Microsoft.Win32.RegistryValueKind]::String)
            $usedNames += $valueName
            $existing += $norm
            $added += $pattern
            $nextIndex++
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return @($added)
}

function Restore-EdgeWhitelistSnapshot {
    param([Parameter(Mandatory = $true)]$Snapshot)
    $keyExisted = [bool](Get-ObjectPropertyValue $Snapshot 'KeyExisted')
    $originalEntries = @()
    foreach ($entry in @(Get-ObjectPropertyValue $Snapshot 'OriginalEntries')) {
        if ($null -eq $entry) { continue }
        $originalEntries += [ordered]@{
            Name = [string](Get-ObjectPropertyValue $entry 'Name')
            Value = [string](Get-ObjectPropertyValue $entry 'Value')
        }
    }
    $patternSet = @()
    foreach ($pattern in $script:EdgeWhitelistPatterns) { $patternSet += $pattern.ToLowerInvariant() }
    $root = [Microsoft.Win32.Registry]::LocalMachine
    $sub = $null
    $changes = 0
    try {
        $sub = $root.OpenSubKey($script:EdgeWhitelistKey, $true)
        if ($null -eq $sub) {
            if (-not $keyExisted) { return 0 }
            $sub = $root.CreateSubKey($script:EdgeWhitelistKey)
            if ($null -eq $sub) { return 0 }
        }
        foreach ($valueName in @($sub.GetValueNames())) {
            $inOriginal = $false
            foreach ($oe in $originalEntries) {
                if ([string]::Equals([string]$oe.Name, [string]$valueName, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $inOriginal = $true
                    break
                }
            }
            if ($inOriginal) { continue }
            $norm = ([string]$sub.GetValue($valueName)).Trim().ToLowerInvariant()
            if ($patternSet -contains $norm) {
                $sub.DeleteValue($valueName, $false)
                $changes++
            }
        }
        foreach ($oe in $originalEntries) {
            $has = $false
            $current = $null
            foreach ($valueName in @($sub.GetValueNames())) {
                if ([string]::Equals([string]$valueName, [string]$oe.Name, [System.StringComparison]::OrdinalIgnoreCase)) {
                    $has = $true
                    $current = [string]$sub.GetValue($valueName)
                    break
                }
            }
            if (-not $has -or $current -ne [string]$oe.Value) {
                $sub.SetValue([string]$oe.Name, [string]$oe.Value, [Microsoft.Win32.RegistryValueKind]::String)
                $changes++
            }
        }
        $remainingValues = @($sub.GetValueNames())
        $remainingSubKeys = @($sub.GetSubKeyNames())
        $sub.Close()
        $sub = $null
        if (-not $keyExisted -and $remainingValues.Count -eq 0 -and $remainingSubKeys.Count -eq 0) {
            $root.DeleteSubKey($script:EdgeWhitelistKey, $false)
            $changes++
        }
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return $changes
}

function Resolve-LocalPolicyFilePath {
    param([string]$RawValue)
    if ([string]::IsNullOrWhiteSpace($RawValue)) { return '' }
    $text = $RawValue.Trim()
    $local = ''
    if ($text -match '(?i)^file://localhost/(.+)$') {
        $local = [string]$Matches[1]
    } elseif ($text -match '(?i)^file:///(.+)$') {
        $local = [string]$Matches[1]
    } elseif ($text -match '(?i)^[A-Za-z]:[\\/]') {
        $local = $text
    } else {
        return ''
    }
    try {
        $local = [System.Uri]::UnescapeDataString($local)
    } catch {
    }
    $local = $local -replace '/', '\'
    if ($local -match '%[^%]+%') {
        try {
            $local = [Environment]::ExpandEnvironmentVariables($local)
        } catch {
        }
    }
    return $local
}

function Get-EdgeIeModeState {
    $levelSnap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:EdgeIeModePolicyKey -Name $script:EdgeIeModeLevelValueName
    $siteSnap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:EdgeIeModePolicyKey -Name $script:EdgeIeModeSiteListValueName
    $configured = $false
    if ([bool]$levelSnap.Existed -and [string]$levelSnap.Kind -eq 'DWord' -and [int]$levelSnap.Value -eq [int]$script:EdgeIeModeExpectedLevel) {
        $configured = $true
    }
    $rawSite = ''
    if ([bool]$siteSnap.Existed) { $rawSite = [string]$siteSnap.Value }
    $localPath = Resolve-LocalPolicyFilePath -RawValue $rawSite
    $leafOk = $false
    if (-not [string]::IsNullOrEmpty($localPath)) {
        try {
            $leaf = Split-Path -Path $localPath -Leaf
            $leafOk = [string]::Equals([string]$leaf, [string]$script:EdgeIeModeSiteListFileName, [System.StringComparison]::OrdinalIgnoreCase)
        } catch {
            $leafOk = $false
        }
    }
    $existsOk = $false
    if ($leafOk -and (-not [string]::IsNullOrEmpty($localPath))) {
        try {
            $existsOk = Test-Path -LiteralPath $localPath -PathType Leaf
        } catch {
            $existsOk = $false
        }
    }
    $siteValid = ($configured -and $leafOk -and $existsOk)
    return [ordered]@{
        LevelExisted = [bool]$levelSnap.Existed
        Level = $levelSnap.Value
        Configured = $configured
        SiteListExisted = [bool]$siteSnap.Existed
        SiteListRaw = $rawSite
        SiteListPath = $localPath
        SiteListLeafOk = $leafOk
        SiteListFileExists = $existsOk
        SiteListValid = $siteValid
    }
}

function Get-BankExeFilesByDepth {
    param(
        [Parameter(Mandatory = $true)][string]$RootDir,
        [int]$MaxDepth = 3,
        [string]$ExcludeDirRegex = ''
    )
    $results = @()
    if (-not (Test-Path -LiteralPath $RootDir -PathType Container)) { return @() }
    $queue = New-Object -TypeName System.Collections.Queue
    $queue.Enqueue(@{ Path = $RootDir; Depth = 0 })
    while ($queue.Count -gt 0) {
        $item = $queue.Dequeue()
        $current = [string]$item.Path
        $depth = [int]$item.Depth
        try {
            $files = @(Get-ChildItem -LiteralPath $current -Filter '*.exe' -File -ErrorAction SilentlyContinue)
            foreach ($file in $files) {
                if ($null -eq $file) { continue }
                $results += [string]$file.FullName
            }
        } catch {
        }
        if ($depth -ge $MaxDepth) { continue }
        try {
            $dirs = @(Get-ChildItem -LiteralPath $current -Directory -ErrorAction SilentlyContinue)
            foreach ($dir in $dirs) {
                if ($null -eq $dir) { continue }
                $dirName = [string]$dir.Name
                if ((-not [string]::IsNullOrEmpty($ExcludeDirRegex)) -and ($dirName -match $ExcludeDirRegex)) { continue }
                $queue.Enqueue(@{ Path = [string]$dir.FullName; Depth = ($depth + 1) })
            }
        } catch {
        }
    }
    return @($results)
}

function Get-AbcServiceInstallDirectory {
    $result = ''
    $sub = $null
    try {
        $sub = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey('SYSTEM\CurrentControlSet\Services\abcEBService', $false)
        if ($null -eq $sub) { return '' }
        $raw = $sub.GetValue('ImagePath', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if ($null -eq $raw) { return '' }
        $text = ([string]$raw).Trim()
        if ([string]::IsNullOrEmpty($text)) { return '' }
        if ($text.StartsWith('"')) {
            $endQuote = $text.IndexOf('"', 1)
            if ($endQuote -gt 1) {
                $text = $text.Substring(1, $endQuote - 1)
            } else {
                $text = $text.TrimStart('"')
            }
        } elseif ($text -match '(?i)^(.*?\.exe)(\s|$)') {
            $text = ([string]$Matches[1]).Trim()
        } else {
            $spaceIdx = $text.IndexOf(' ')
            if ($spaceIdx -gt 0) {
                $maybeExe = $text.Substring(0, $spaceIdx)
                if ($maybeExe -match '(?i)\.exe$') { $text = $maybeExe }
            }
        }
        $text = $text -replace '(?i)^\\\?\?\\', ''
        $sysRoot = ''
        try { $sysRoot = ([string]$env:SystemRoot).TrimEnd('\') } catch { $sysRoot = '' }
        if (-not [string]::IsNullOrEmpty($sysRoot)) {
            $text = $text -replace '(?i)^\\SystemRoot\\', ($sysRoot + '\')
        }
        if ($text -match '%[^%]+%') {
            $text = [Environment]::ExpandEnvironmentVariables($text)
        }
        if ($text -match '(?i)^[A-Za-z]:\\') {
            $parent = Split-Path -Path $text -Parent
            if (-not [string]::IsNullOrEmpty($parent)) {
                $result = $parent.TrimEnd('\')
            }
        }
    } catch {
        $result = ''
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return $result
}

function Get-BankGuiExecutables {
    $found = @()
    $roots = @()
    $pfx = ''
    try { $pfx = [string]${env:ProgramFiles(x86)} } catch { $pfx = '' }
    if ([string]::IsNullOrEmpty($pfx)) { $pfx = 'C:\Program Files (x86)' }
    $pf = ''
    try { $pf = [string]$env:ProgramFiles } catch { $pf = '' }
    if ([string]::IsNullOrEmpty($pf)) { $pf = 'C:\Program Files' }
    $rootKeys = @()
    foreach ($candidateRoot in @($pfx, $pf)) {
        if ([string]::IsNullOrEmpty($candidateRoot)) { continue }
        $normRoot = $candidateRoot.TrimEnd('\')
        if ([string]::IsNullOrEmpty($normRoot)) { continue }
        $rootKey = $normRoot.ToLowerInvariant()
        if ($rootKeys -contains $rootKey) { continue }
        $rootKeys += $rootKey
        if (Test-Path -LiteralPath $normRoot -PathType Container) { $roots += $normRoot }
    }

    $excludeDirRegex = '(?i)^(unins|setup|uninstall)'
    $excludeRegex = '(?i)(unins|uninstall|setup|install|update|upgrade|repair|crash|report|telemetry|service|daemon)'
    $explicitNames = @(
        'ClientEBankPSBC.exe',
        'EBankTool.exe',
        'ClientEBankLoading.exe',
        'PowerAssistPSBC.exe',
        'PowerAssistLoading.exe',
        'PSBCNetSignCNG.exe',
        'ICBCEBankAssist.exe',
        'D4Tool_ICBC.exe',
        'icbc_TDR_usbkey_edge.exe'
    )
    $abcDirRegex = '(?i)^ABC'

    foreach ($root in $roots) {
        $scanExes = @(Get-BankExeFilesByDepth -RootDir $root -MaxDepth 3 -ExcludeDirRegex $excludeDirRegex)
        foreach ($exePath in $scanExes) {
            $name = Split-Path -Path $exePath -Leaf
            if ($name -match $excludeRegex) { continue }
            $isExplicit = ($explicitNames -contains $name)
            if ((-not $isExplicit) -and ($name -ieq 'PinInput.exe') -and ($exePath -match '(?i)\\PSBCNetSignCNG\\')) {
                $isExplicit = $true
            }
            if ((-not $isExplicit) -and ($name -ieq 'RunEBank.exe') -and ($exePath -match '(?i)\\ICBC')) {
                $isExplicit = $true
            }
            if ($isExplicit) {
                $found += $exePath
                continue
            }
            $relative = $exePath
            if ($exePath.StartsWith(($root + '\'), [System.StringComparison]::OrdinalIgnoreCase)) {
                $relative = $exePath.Substring($root.Length + 1)
            }
            $parts = @($relative -split '\\')
            if ($parts.Count -gt 1) {
                $topDir = [string]$parts[0]
                if ($topDir -match $abcDirRegex) {
                    $found += $exePath
                }
            }
        }
    }

    $icbcProbePaths = @(
        (Join-Path $pf 'ICBCEbankTools\ICBCSetupIntegration\ICBCEBankAssist.exe'),
        (Join-Path $pf 'ICBCEbankTools\ICBCSetupIntegration\RunEBank.exe'),
        (Join-Path $pfx 'ICBCEbankTools\Tendyron\D4Tool_ICBC.exe'),
        (Join-Path $pfx 'ICBCEbankTools\ICBCEbankPlugin\icbc_TDR_usbkey_edge.exe')
    )
    foreach ($probePath in $icbcProbePaths) {
        if (Test-Path -LiteralPath $probePath -PathType Leaf) { $found += $probePath }
    }

    $abcSvcDir = ''
    try { $abcSvcDir = Get-AbcServiceInstallDirectory } catch { $abcSvcDir = '' }
    if (-not [string]::IsNullOrEmpty($abcSvcDir)) {
        $sysRoot = ''
        try { $sysRoot = ([string]$env:SystemRoot).TrimEnd('\') } catch { $sysRoot = '' }
        $skipSvcDir = $false
        if ($abcSvcDir -match '(?i)^[A-Za-z]:\\?$') { $skipSvcDir = $true }
        if ((-not $skipSvcDir) -and (-not [string]::IsNullOrEmpty($sysRoot)) -and ($abcSvcDir -match ('(?i)^' + [regex]::Escape($sysRoot) + '\\'))) {
            $skipSvcDir = $true
        }
        if ((-not $skipSvcDir) -and (Test-Path -LiteralPath $abcSvcDir -PathType Container)) {
            $svcExes = @(Get-BankExeFilesByDepth -RootDir $abcSvcDir -MaxDepth 3 -ExcludeDirRegex $excludeDirRegex)
            foreach ($svcExe in $svcExes) {
                $svcName = Split-Path -Path $svcExe -Leaf
                if ($svcName -match $excludeRegex) { continue }
                $found += $svcExe
            }
        }
    }

    return @($found | Sort-Object -Unique)
}

function Set-HighDpiLayerForExecutable {
    param([Parameter(Mandatory = $true)][string]$ExePath)
    $snap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:LayersKey -Name $ExePath
    if ([bool]$snap.Existed -and [string]$snap.Kind -eq 'String' -and ([string]$snap.Value -match $script:HighDpiLayerToken)) {
        return 'unchanged'
    }
    $newValue = $script:HighDpiLayerFlags
    if ([bool]$snap.Existed -and [string]$snap.Kind -eq 'String' -and -not [string]::IsNullOrEmpty([string]$snap.Value)) {
        $current = ([string]$snap.Value).Trim()
        if ($current -match '^~') {
            $newValue = $current + ' GDIDPISCALING DPIUNAWARE'
        }
    }
    $root = [Microsoft.Win32.Registry]::LocalMachine
    $sub = $null
    try {
        $sub = $root.CreateSubKey($script:LayersKey)
        if ($null -eq $sub) { throw ('Could not open registry key for write: ' + $script:LayersKey) }
        $sub.SetValue($ExePath, $newValue, [Microsoft.Win32.RegistryValueKind]::String)
    } finally {
        if ($null -ne $sub) { $sub.Close() }
    }
    return 'updated'
}

function Get-ServiceBackupSnapshot {
    param([Parameter(Mandatory = $true)][string]$Name)
    $snap = [ordered]@{ Name = $Name; Exists = $false; StartMode = $null; State = $null }
    try {
        $cim = Get-CimInstance -ClassName Win32_Service -Filter ("Name='" + $Name + "'") -ErrorAction SilentlyContinue
        if ($null -ne $cim) {
            $snap.Exists = $true
            $snap.StartMode = [string]$cim.StartMode
            $snap.State = [string]$cim.State
        }
    } catch {
    }
    return $snap
}

function ConvertTo-ServiceStartupType {
    param([string]$StartMode)
    switch ($StartMode) {
        'Auto'        { return 'Automatic' }
        'Automatic'   { return 'Automatic' }
        'Manual'      { return 'Manual' }
        'Disabled'    { return 'Disabled' }
        default       { return 'Manual' }
    }
}

function New-EmptyBankBackup {
    return [ordered]@{
        SchemaVersion = $script:SchemaVersion
        Tool = $script:ToolName
        ToolVersion = $script:ToolVersion
        CreatedUtc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
        Power = [ordered]@{
            SubgroupGuid = $script:UsbSubgroupGuid
            SettingGuid = $script:UsbSuspendSettingGuid
            Captured = $false
            ACValueIndex = $null
            DCValueIndex = $null
        }
        UsbPower = @()
        RegistryValues = @()
        EdgeWhitelist = [ordered]@{
            Key = $script:EdgeWhitelistKey
            KeyExisted = $false
            OriginalEntries = @()
        }
        Layers = @()
        Services = @()
    }
}

function Read-BankBackupFile {
    param([Parameter(Mandatory = $true)][string]$Path)
    $raw = [System.IO.File]::ReadAllText($Path, [System.Text.Encoding]::UTF8)
    if ([string]::IsNullOrWhiteSpace($raw)) { throw ('Backup file is empty: ' + $Path) }
    $obj = ConvertFrom-Json -InputObject $raw
    if ($null -eq $obj) { throw ('Backup file could not be parsed: ' + $Path) }
    return $obj
}

function Save-BankBackupFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)]$Backup
    )
    $json = ConvertTo-Json -InputObject $Backup -Depth 12
    Write-Utf8NoBomFile -Path $Path -Text $json
}

function Merge-SnapshotList {
    param(
        $Existing,
        $Fresh,
        [Parameter(Mandatory = $true)][string[]]$KeyProperties
    )
    $merged = @()
    foreach ($item in @($Existing)) {
        if ($null -ne $item) { $merged += $item }
    }
    $seen = @()
    foreach ($item in $merged) {
        $keyText = ''
        foreach ($prop in $KeyProperties) {
            $keyText += ([string](Get-ObjectPropertyValue $item $prop)).ToLowerInvariant() + '|'
        }
        $seen += $keyText
    }
    foreach ($item in @($Fresh)) {
        if ($null -eq $item) { continue }
        $keyText = ''
        foreach ($prop in $KeyProperties) {
            $keyText += ([string](Get-ObjectPropertyValue $item $prop)).ToLowerInvariant() + '|'
        }
        if ($seen -notcontains $keyText) {
            $merged += $item
            $seen += $keyText
        }
    }
    return ,([object[]]$merged)
}

function Write-AuditResult {
    param(
        [Parameter(Mandatory = $true)][ValidateSet('PASS', 'FAIL', 'WARN', 'INFO')][string]$Status,
        [Parameter(Mandatory = $true)][string]$Message
    )
    switch ($Status) {
        'PASS' {
            $script:AuditPass++
            Write-Host ('[PASS] ' + $Message) -ForegroundColor Green
        }
        'FAIL' {
            $script:AuditFail++
            Write-Host ('[FAIL] ' + $Message) -ForegroundColor Red
        }
        'WARN' {
            $script:AuditWarn++
            Write-Host ('[WARN] ' + $Message) -ForegroundColor Yellow
        }
        'INFO' {
            Write-Host ('[INFO] ' + $Message)
        }
    }
}

function Get-PeImageInfo {
    param([Parameter(Mandatory = $true)][string]$Path)
    $info = [ordered]@{
        Exists = $false
        Length = [long]0
        ValidPe = $false
        Machine = 0
        IsX86 = $false
        Error = ''
    }
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        $info.Error = 'file not found'
        return $info
    }
    $info.Exists = $true
    try {
        $fileInfo = Get-Item -LiteralPath $Path -ErrorAction Stop
        $info.Length = [long]$fileInfo.Length
        if ($info.Length -lt 64) {
            $info.Error = 'file smaller than DOS header'
            return $info
        }
        $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
        try {
            $reader = New-Object -TypeName System.IO.BinaryReader -ArgumentList $fs
            $mz = $reader.ReadUInt16()
            if ($mz -ne 0x5A4D) {
                $info.Error = 'missing MZ signature'
                return $info
            }
            [void]$fs.Seek(0x3C, [System.IO.SeekOrigin]::Begin)
            $peOffset = $reader.ReadInt32()
            if ($peOffset -le 0 -or (([long]$peOffset + 6) -gt $info.Length)) {
                $info.Error = 'invalid PE header offset'
                return $info
            }
            [void]$fs.Seek([long]$peOffset, [System.IO.SeekOrigin]::Begin)
            $signature = $reader.ReadUInt32()
            if ($signature -ne 0x00004550) {
                $info.Error = 'missing PE signature'
                return $info
            }
            $machine = $reader.ReadUInt16()
            $info.Machine = [int]$machine
            $info.ValidPe = $true
            $info.IsX86 = ([int]$machine -eq $script:ExpectedX86Machine)
        } finally {
            $fs.Close()
        }
    } catch {
        $info.Error = $_.Exception.Message
    }
    return $info
}

function Invoke-CheckOnly {
    $script:AuditPass = 0
    $script:AuditFail = 0
    $script:AuditWarn = 0

    Write-Host '=== Caihong Bank E-Bank Health Audit (CheckOnly, 100% read-only) ===' -ForegroundColor Cyan
    Write-Host ('[INFO] Tool=' + $script:ToolName + ' Version=' + $script:ToolVersion + ' DPI target=3000x2120 200%')
    Write-Host ''

    Write-Host '--- [1/9] SysWOW64 x86 VC++ 2013 runtime (MSVCP120 / MSVCR120) ---'
    foreach ($dllPath in $script:VcRuntimeDlls) {
        $leaf = Split-Path -Path $dllPath -Leaf
        $info = Get-PeImageInfo -Path $dllPath
        if (-not [bool]$info.Exists) {
            Write-AuditResult -Status 'FAIL' -Message ($leaf + ' missing at ' + $dllPath)
            continue
        }
        if ([long]$info.Length -le [long]$script:MinRuntimeDllBytes) {
            Write-AuditResult -Status 'FAIL' -Message ($leaf + ' size=' + [string]$info.Length + ' bytes (expected > 64KB; possible 0-byte or truncated corruption) at ' + $dllPath)
            continue
        }
        if (-not [bool]$info.ValidPe) {
            Write-AuditResult -Status 'FAIL' -Message ($leaf + ' is not a valid PE image (' + [string]$info.Error + ') at ' + $dllPath)
            continue
        }
        if (-not [bool]$info.IsX86) {
            Write-AuditResult -Status 'FAIL' -Message ($leaf + ' PE machine=0x' + ([int]$info.Machine).ToString('X4') + ' (expected x86 0x014C) at ' + $dllPath)
            continue
        }
        Write-AuditResult -Status 'PASS' -Message ($leaf + ' exists size=' + [string]$info.Length + ' bytes PE machine=0x014C (x86) at ' + $dllPath)
    }

    Write-Host ''
    Write-Host '--- [2/9] USB U-Key anti-disconnect: USB selective suspend (AC / DC) ---'
    $usbPower = Get-PowerSchemeUsbSuspend
    if (-not [bool]$usbPower.Captured) {
        Write-AuditResult -Status 'FAIL' -Message 'Could not query USB selective suspend AC/DC values via powercfg.'
    } elseif ([int]$usbPower.AC -eq 0 -and [int]$usbPower.DC -eq 0) {
        Write-AuditResult -Status 'PASS' -Message 'USB selective suspend AC=0 DC=0 (SCHEME_CURRENT); U-Key will not be suspended.'
    } else {
        Write-AuditResult -Status 'FAIL' -Message ('USB selective suspend AC=' + [string]$usbPower.AC + ' DC=' + [string]$usbPower.DC + ' (expected 0 / 0). Run -Apply.')
    }
    $hubInstances = @(Get-UsbHubPowerInstances)
    if ($hubInstances.Count -eq 0) {
        Write-AuditResult -Status 'INFO' -Message 'No MSPower_DeviceEnable root hub instances found (skipped).'
    } else {
        $enabledHubs = @()
        foreach ($inst in $hubInstances) {
            if ([bool]$inst.Enable) { $enabledHubs += [string]$inst.InstanceName }
        }
        if ($enabledHubs.Count -eq 0) {
            Write-AuditResult -Status 'PASS' -Message ('MSPower_DeviceEnable hub power-off disabled on all ' + [string]$hubInstances.Count + ' hub instance(s).')
        } else {
            Write-AuditResult -Status 'WARN' -Message ('MSPower_DeviceEnable hub power-off still enabled on ' + [string]$enabledHubs.Count + ' hub instance(s). Run -Apply.')
        }
    }

    Write-Host ''
    Write-Host '--- [3/9] SmartCard & Certificate Propagation services ---'
    foreach ($svcName in $script:SmartCardServices) {
        $snap = Get-ServiceBackupSnapshot -Name $svcName
        if (-not [bool]$snap.Exists) {
            Write-AuditResult -Status 'FAIL' -Message ($svcName + ' is not installed.')
            continue
        }
        $startOk = ([string]$snap.StartMode -eq 'Auto')
        $stateOk = ([string]$snap.State -eq 'Running')
        if ($startOk -and $stateOk) {
            Write-AuditResult -Status 'PASS' -Message ($svcName + ' StartMode=Auto State=Running.')
        } else {
            Write-AuditResult -Status 'FAIL' -Message ($svcName + ' StartMode=' + [string]$snap.StartMode + ' State=' + [string]$snap.State + ' (expected Auto + Running). Run -Apply.')
        }
    }

    Write-Host ''
    Write-Host '--- [4/9] Bank background services (x86) + CSIIPowerService process ---'
    foreach ($svcName in $script:BankingServices) {
        $snap = Get-ServiceBackupSnapshot -Name $svcName
        if (-not [bool]$snap.Exists) {
            Write-AuditResult -Status 'INFO' -Message ('Bank service not installed: ' + $svcName)
        } elseif ([string]$snap.State -eq 'Running') {
            Write-AuditResult -Status 'PASS' -Message ('Bank service Running: ' + $svcName)
        } else {
            Write-AuditResult -Status 'WARN' -Message ('Bank service State=' + [string]$snap.State + ': ' + $svcName + ' (use -BankingServicesOnly to start, -StopBankingServices to stop).')
        }
    }
    foreach ($procName in $script:BankingBackgroundProcesses) {
        $procs = @(Get-Process -Name $procName -ErrorAction SilentlyContinue)
        if ($procs.Count -gt 0) {
            $procId = [string]($procs[0].Id)
            Write-AuditResult -Status 'PASS' -Message ('Background process Running: ' + $procName + ' (PID ' + $procId + ')')
        } else {
            Write-AuditResult -Status 'INFO' -Message ('Background process not running: ' + $procName)
        }
    }

    Write-Host ''
    Write-Host '--- [5/9] Microsoft Edge SleepingTabsBlockedForUrls whitelist ---'
    $edgeState = Get-EdgeWhitelistState
    if ([bool]$edgeState.Compliant) {
        Write-AuditResult -Status 'PASS' -Message ('All 6 bank/local URL patterns present under HKLM\' + $script:EdgeWhitelistKey + ' (existing unrelated entries kept).')
    } else {
        Write-AuditResult -Status 'FAIL' -Message ('Edge whitelist missing pattern(s): ' + (@($edgeState.Missing) -join ', ') + ' under HKLM\' + $script:EdgeWhitelistKey)
    }

    Write-Host ''
    Write-Host '--- [6/9] Microsoft Edge Permanent IE Mode policy (read-only, informational) ---'
    $ieState = Get-EdgeIeModeState
    if (-not [bool]$ieState.Configured) {
        Write-AuditResult -Status 'INFO' -Message ('Edge Permanent IE Mode not configured (HKLM\' + $script:EdgeIeModePolicyKey + '\' + $script:EdgeIeModeLevelValueName + ' != 1); skipped, informational only and never counted as drift.')
    } elseif ([bool]$ieState.SiteListValid) {
        Write-AuditResult -Status 'PASS' -Message ('Edge Permanent IE Mode enabled (' + $script:EdgeIeModeLevelValueName + '=1) and site list exists: ' + [string]$ieState.SiteListPath)
    } else {
        Write-AuditResult -Status 'INFO' -Message ('Edge Permanent IE Mode enabled but ' + $script:EdgeIeModeSiteListValueName + ' does not point to an existing ' + $script:EdgeIeModeSiteListFileName + ' (value=' + [string]$ieState.SiteListRaw + '); informational only.')
    }

    Write-Host ''
    Write-Host '--- [7/9] AutoPlay suppression (NoDriveTypeAutoRun) ---'
    foreach ($target in $script:RegistryTargets) {
        $snap = Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name)
        $label = ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
        if ([bool]$snap.Existed -and [string]$snap.Kind -eq 'DWord' -and [int]$snap.Value -eq [int]$target.Value) {
            Write-AuditResult -Status 'PASS' -Message ($label + ' = 0x' + ([int]$snap.Value).ToString('X2') + ' (DWORD); U-Key virtual CD-ROM AutoPlay suppressed.')
        } else {
            Write-AuditResult -Status 'FAIL' -Message ($label + ' is not 0xB5 DWORD. Run -Apply.')
        }
    }

    Write-Host ''
    Write-Host '--- [8/9] High-DPI AppCompat Layers for x86 bank GUI EXEs ---'
    $exeList = @(Get-BankGuiExecutables)
    if ($exeList.Count -eq 0) {
        Write-AuditResult -Status 'INFO' -Message 'No installed ABC/ICBC/PSBC bank GUI executables discovered under Program Files / Program Files (x86) yet.'
    } else {
        foreach ($exePath in $exeList) {
            $snap = Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:LayersKey -Name $exePath
            if ([bool]$snap.Existed -and ([string]$snap.Value -match $script:HighDpiLayerToken)) {
                Write-AuditResult -Status 'PASS' -Message ('Layers GDIDPISCALING DPIUNAWARE set: ' + $exePath)
            } else {
                Write-AuditResult -Status 'FAIL' -Message ('Layers GDIDPISCALING DPIUNAWARE missing: ' + $exePath + ' (Run -Apply.)')
            }
        }
    }

    Write-Host ''
    Write-Host '--- [9/9] Attached USB U-Keys / SmartCard readers (informational) ---'
    $matchedDevices = @()
    try {
        $devices = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue)
        foreach ($dev in $devices) {
            if ($null -eq $dev) { continue }
            $label = ([string]$dev.FriendlyName + ' ' + [string]$dev.InstanceId)
            if ($label -match $script:UKeyDevicePattern) {
                $matchedDevices += ($label.Trim() + ' [' + [string]$dev.Status + ']')
            }
        }
    } catch {
    }
    if ($matchedDevices.Count -eq 0) {
        Write-AuditResult -Status 'INFO' -Message 'No USB U-Key / SmartCard reader currently attached (TENDYRON / FeiTian / HDZB / CIDCPSBC / SmartCard / USBSTOR).'
    } else {
        foreach ($devLine in $matchedDevices) {
            Write-AuditResult -Status 'INFO' -Message ('Detected device: ' + $devLine)
        }
    }

    Write-Host ''
    Write-Host '--- Safety guard check ---'
    try {
        [void](Assert-SafetyInvariants)
        Write-AuditResult -Status 'PASS' -Message 'Safety invariants intact: DisplayEnhancementService / EnableRuntimeIfpc / Adreno750 / QcomPower are never touched.'
    } catch {
        Write-AuditResult -Status 'FAIL' -Message ('Safety invariant violation: ' + $_.Exception.Message)
    }
    Write-Host ('[INFO] Backup file: ' + $script:BackupPath + ' (exists=' + [string](Test-Path -LiteralPath $script:BackupPath -PathType Leaf) + ')')

    Write-Host ''
    Write-Host ('[SUMMARY] pass=' + [string]$script:AuditPass + ' warn=' + [string]$script:AuditWarn + ' fail=' + [string]$script:AuditFail)
    if ($script:AuditFail -gt 0) {
        Write-Host '[RESULT] CHECK COMPLETED WITH DRIFT - run -Apply to remediate.' -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] CHECK PASSED - bank e-banking readiness compliant.' -ForegroundColor Green
    return 0
}

function Invoke-Apply {
    Write-Host '=== Caihong Bank E-Bank Optimizer (Apply) ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -Apply.' -ForegroundColor Red
        return 1
    }
    [void](Assert-SafetyInvariants)

    # ------------------------------------------------------------------
    # Phase 1: read-only snapshot collection (NO writes in this phase).
    # ------------------------------------------------------------------
    $powerSnap = Get-PowerSchemeUsbSuspend
    $usbPowerFresh = @()
    foreach ($inst in @(Get-UsbHubPowerInstances)) {
        $usbPowerFresh += [ordered]@{ InstanceName = [string]$inst.InstanceName; Enable = [bool]$inst.Enable }
    }
    $registryFresh = @()
    foreach ($target in $script:RegistryTargets) {
        $registryFresh += (Get-RegistryValueSnapshot -Hive ([string]$target.Hive) -Key ([string]$target.Key) -Name ([string]$target.Name))
    }
    $edgeSnap = Get-EdgeWhitelistState
    $edgeFresh = [ordered]@{
        Key = $script:EdgeWhitelistKey
        KeyExisted = [bool]$edgeSnap.KeyExisted
        OriginalEntries = @($edgeSnap.Entries)
    }
    $exeList = @(Get-BankGuiExecutables)
    $layerFresh = @()
    foreach ($exePath in $exeList) {
        $layerFresh += (Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:LayersKey -Name $exePath)
    }
    $serviceFresh = @()
    foreach ($svcName in $script:SmartCardServices) {
        $serviceFresh += (Get-ServiceBackupSnapshot -Name $svcName)
    }

    $freshBackup = New-EmptyBankBackup
    $freshBackup.Power = [ordered]@{
        SubgroupGuid = $script:UsbSubgroupGuid
        SettingGuid = $script:UsbSuspendSettingGuid
        Captured = [bool]$powerSnap.Captured
        ACValueIndex = $powerSnap.AC
        DCValueIndex = $powerSnap.DC
    }
    $freshBackup.UsbPower = @($usbPowerFresh)
    $freshBackup.RegistryValues = @($registryFresh)
    $freshBackup.EdgeWhitelist = $edgeFresh
    $freshBackup.Layers = @($layerFresh)
    $freshBackup.Services = @($serviceFresh)

    # ------------------------------------------------------------------
    # Phase 2: merge with existing backup so the FIRST snapshot is kept.
    # ------------------------------------------------------------------
    $existingBackup = $null
    if (Test-Path -LiteralPath $script:BackupPath -PathType Leaf) {
        try {
            $existingBackup = Read-BankBackupFile -Path $script:BackupPath
        } catch {
            Write-Host ('[FAIL] Existing backup could not be parsed, refusing to overwrite it: ' + $_.Exception.Message) -ForegroundColor Red
            return 1
        }
        $existingSchema = Get-ObjectPropertyValue $existingBackup 'SchemaVersion'
        if ([string]$existingSchema -ne [string]$script:SchemaVersion) {
            Write-Host ('[FAIL] Unsupported backup schema version "' + [string]$existingSchema + '" in ' + $script:BackupPath) -ForegroundColor Red
            return 1
        }
    }

    $backup = $freshBackup
    if ($null -ne $existingBackup) {
        $backup = New-EmptyBankBackup
        $existingCreated = [string](Get-ObjectPropertyValue $existingBackup 'CreatedUtc')
        if (-not [string]::IsNullOrEmpty($existingCreated)) { $backup.CreatedUtc = $existingCreated }

        $existingPower = Get-ObjectPropertyValue $existingBackup 'Power'
        $existingPowerCaptured = $false
        if ($null -ne $existingPower) {
            $existingPowerCaptured = [bool](Get-ObjectPropertyValue $existingPower 'Captured')
        }
        if ($existingPowerCaptured) { $backup.Power = $existingPower } else { $backup.Power = $freshBackup.Power }

        $backup.UsbPower = Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'UsbPower') -Fresh $freshBackup.UsbPower -KeyProperties @('InstanceName')
        $backup.RegistryValues = Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'RegistryValues') -Fresh $freshBackup.RegistryValues -KeyProperties @('Hive', 'Key', 'Name')

        $existingEdge = Get-ObjectPropertyValue $existingBackup 'EdgeWhitelist'
        if ($null -ne $existingEdge -and (Test-ObjectHasProperty -Object $existingEdge -Name 'OriginalEntries')) {
            $backup.EdgeWhitelist = $existingEdge
        } else {
            $backup.EdgeWhitelist = $freshBackup.EdgeWhitelist
        }

        $backup.Layers = Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'Layers') -Fresh $freshBackup.Layers -KeyProperties @('Hive', 'Key', 'Name')
        $backup.Services = Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'Services') -Fresh $freshBackup.Services -KeyProperties @('Name')
    }

    # ------------------------------------------------------------------
    # Phase 3: FULL BACKUP WRITTEN BEFORE ANY WRITE HAPPENS BELOW.
    # ------------------------------------------------------------------
    Save-BankBackupFile -Path $script:BackupPath -Backup $backup
    Write-Host ('[BACKUP] Full pre-change snapshot written: ' + $script:BackupPath)
    Write-Host '[INFO] Bank background services are kept running; -Apply never stops them.'

    # ==========================================================================
    #  BACKUP COMPLETE. ALL WRITES BELOW THIS LINE.
    # ==========================================================================
    $changes = 0
    $unchanged = 0
    $warnings = 0
    $failed = 0

    Write-Host ''
    Write-Host '--- [1/6] USB U-Key anti-disconnect: USB selective suspend AC/DC = 0 ---'
    $powerApplied = Set-PowerSchemeUsbSuspend -ACValue 0 -DCValue 0
    $powerAfter = Get-PowerSchemeUsbSuspend
    if ([bool]$powerAfter.Captured -and [int]$powerAfter.AC -eq 0 -and [int]$powerAfter.DC -eq 0) {
        if ($powerApplied) {
            Write-Host '[OK]   USB selective suspend AC=0 DC=0 applied to SCHEME_CURRENT (AC and DC).'
            $changes++
        } else {
            Write-Host '[OK]   USB selective suspend AC=0 DC=0 verified on SCHEME_CURRENT.'
            $unchanged++
        }
    } else {
        $failed++
        Write-Host ('[FAIL] USB selective suspend AC/DC not 0 after apply (AC=' + [string]$powerAfter.AC + ' DC=' + [string]$powerAfter.DC + ').') -ForegroundColor Red
    }

    Write-Host ''
    Write-Host '--- [2/6] USB Root Hub / Generic Hub selective power-off disable ---'
    $hubInstances = @(Get-UsbHubPowerInstances)
    if ($hubInstances.Count -eq 0) {
        Write-Host '[INFO] No root hub MSPower_DeviceEnable instances found; skipped gracefully.'
    } else {
        foreach ($inst in $hubInstances) {
            $id = [string]$inst.InstanceName
            try {
                if (-not [bool]$inst.Enable) {
                    Write-Host ('[OK]   Already disabled: ' + $id)
                    $unchanged++
                    continue
                }
                $inst.Enable = $false
                Set-CimInstance -InputObject $inst -ErrorAction Stop
                Write-Host ('[OK]   Disabled hub power-off: ' + $id)
                $changes++
            } catch {
                $warnings++
                Write-Host ('[WARN] Could not update ' + $id + ': ' + $_.Exception.Message) -ForegroundColor Yellow
            }
        }
    }

    Write-Host ''
    Write-Host '--- [3/6] Suppress U-Key virtual CD-ROM AutoPlay popups (NoDriveTypeAutoRun) ---'
    foreach ($target in $script:RegistryTargets) {
        try {
            $action = Set-RegistryTargetValue -Target $target
            $label = ([string]$target.Hive + '\' + [string]$target.Key + '\' + [string]$target.Name)
            if ($action -eq 'unchanged') {
                Write-Host ('[OK]   Already 0xB5: ' + $label)
                $unchanged++
            } else {
                Write-Host ('[OK]   Set 0xB5 (DWORD): ' + $label)
                $changes++
            }
        } catch {
            $failed++
            Write-Host ('[FAIL] Registry write error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host '--- [4/6] SmartCard & Certificate Propagation services (Automatic + Running) ---'
    foreach ($svcName in $script:SmartCardServices) {
        try {
            $snap = Get-ServiceBackupSnapshot -Name $svcName
            if (-not [bool]$snap.Exists) {
                $failed++
                Write-Host ('[FAIL] Service not installed: ' + $svcName) -ForegroundColor Red
                continue
            }
            if ([string]$snap.StartMode -ne 'Auto') {
                Set-Service -Name $svcName -StartupType Automatic -ErrorAction Stop
                Write-Host ('[OK]   StartupType set Automatic: ' + $svcName)
                $changes++
            } else {
                Write-Host ('[OK]   StartupType already Automatic: ' + $svcName)
                $unchanged++
            }
            $snap2 = Get-ServiceBackupSnapshot -Name $svcName
            if ([string]$snap2.State -ne 'Running') {
                Start-Service -Name $svcName -ErrorAction Stop
                $snap3 = Get-ServiceBackupSnapshot -Name $svcName
                if ([string]$snap3.State -ne 'Running') {
                    $failed++
                    Write-Host ('[FAIL] Service did not reach Running: ' + $svcName) -ForegroundColor Red
                } else {
                    Write-Host ('[OK]   Started: ' + $svcName)
                    $changes++
                }
            } else {
                Write-Host ('[OK]   Already Running: ' + $svcName)
                $unchanged++
            }
        } catch {
            $failed++
            Write-Host ('[FAIL] ' + $svcName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host '--- [5/6] Microsoft Edge SleepingTabsBlockedForUrls whitelist (merge-safe) ---'
    try {
        $addedPatterns = @(Add-EdgeWhitelistPatterns)
        if ($addedPatterns.Count -eq 0) {
            Write-Host '[OK]   All 6 bank/local URL patterns already whitelisted (no duplicates added).'
            $unchanged++
        } else {
            foreach ($pattern in $addedPatterns) {
                Write-Host ('[OK]   Added whitelist entry: ' + $pattern)
            }
            $changes += $addedPatterns.Count
        }
        $edgeAfter = Get-EdgeWhitelistState
        if (-not [bool]$edgeAfter.Compliant) {
            $failed++
            Write-Host ('[FAIL] Edge whitelist still missing: ' + (@($edgeAfter.Missing) -join ', ')) -ForegroundColor Red
        }
    } catch {
        $failed++
        Write-Host ('[FAIL] Edge whitelist error: ' + $_.Exception.Message) -ForegroundColor Red
    }

    Write-Host ''
    Write-Host '--- [6/6] High-DPI AppCompat Layers (GDIDPISCALING DPIUNAWARE) ---'
    if ($exeList.Count -eq 0) {
        Write-Host '[INFO] No installed ABC/ICBC/PSBC bank GUI executables discovered under Program Files / Program Files (x86); Layers left untouched.'
    } else {
        foreach ($exePath in $exeList) {
            try {
                $action = Set-HighDpiLayerForExecutable -ExePath $exePath
                if ($action -eq 'unchanged') {
                    Write-Host ('[OK]   Already GDIDPISCALING DPIUNAWARE: ' + $exePath)
                    $unchanged++
                } else {
                    Write-Host ('[OK]   Registered ~ GDIDPISCALING DPIUNAWARE: ' + $exePath)
                    $changes++
                }
            } catch {
                $failed++
                Write-Host ('[FAIL] Layers write error for ' + $exePath + ': ' + $_.Exception.Message) -ForegroundColor Red
            }
        }
    }

    Write-Host ''
    Write-Host ('[SUMMARY] changes=' + [string]$changes + ' already_ok=' + [string]$unchanged + ' warnings=' + [string]$warnings + ' failed=' + [string]$failed)
    Write-Host ('[BACKUP] ' + $script:BackupPath + ' (first snapshot preserved; use -Restore to revert)')
    if ($failed -gt 0) {
        Write-Host '[RESULT] APPLY COMPLETED WITH FAILURES - inspect [FAIL] lines.' -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] APPLY SUCCESS - bank e-banking readiness applied (idempotent, reversible via -Restore).' -ForegroundColor Green
    return 0
}

function Invoke-Restore {
    Write-Host '=== Caihong Bank E-Bank Optimizer (Restore) ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -Restore.' -ForegroundColor Red
        return 1
    }
    [void](Assert-SafetyInvariants)
    if (-not (Test-Path -LiteralPath $script:BackupPath -PathType Leaf)) {
        Write-Host ('[FAIL] Backup file not found: ' + $script:BackupPath) -ForegroundColor Red
        return 1
    }
    try {
        $backup = Read-BankBackupFile -Path $script:BackupPath
    } catch {
        Write-Host ('[FAIL] Backup file could not be parsed: ' + $_.Exception.Message) -ForegroundColor Red
        return 1
    }

    $restored = 0
    $removed = 0
    $failed = 0

    Write-Host ''
    Write-Host '--- Restoring USB selective suspend AC/DC ---'
    $power = Get-ObjectPropertyValue $backup 'Power'
    if ($null -ne $power) {
        $captured = [bool](Get-ObjectPropertyValue $power 'Captured')
        $ac = Get-ObjectPropertyValue $power 'ACValueIndex'
        $dc = Get-ObjectPropertyValue $power 'DCValueIndex'
        if ($captured -and $null -ne $ac -and $null -ne $dc) {
            if (Set-PowerSchemeUsbSuspend -ACValue ([int]$ac) -DCValue ([int]$dc)) {
                $restored++
                Write-Host ('[RESTORED] USB selective suspend AC=' + [string]$ac + ' DC=' + [string]$dc)
            } else {
                $failed++
                Write-Host '[FAIL] Could not restore USB selective suspend values.' -ForegroundColor Red
            }
        } else {
            Write-Host '[SKIP] Power snapshot was not captured.'
        }
    }

    Write-Host ''
    Write-Host '--- Restoring MSPower_DeviceEnable hub states ---'
    foreach ($entry in @(Get-ObjectPropertyValue $backup 'UsbPower')) {
        if ($null -eq $entry) { continue }
        $instanceName = [string](Get-ObjectPropertyValue $entry 'InstanceName')
        $originalEnable = [bool](Get-ObjectPropertyValue $entry 'Enable')
        try {
            $match = $null
            foreach ($inst in @(Get-UsbHubPowerInstances)) {
                if ([string]$inst.InstanceName -eq $instanceName) { $match = $inst; break }
            }
            if ($null -eq $match) {
                Write-Host ('[SKIP] USB hub instance not present: ' + $instanceName)
                continue
            }
            $match.Enable = $originalEnable
            Set-CimInstance -InputObject $match -ErrorAction Stop
            $restored++
            Write-Host ('[RESTORED] ' + $instanceName + ' Enable=' + [string]$originalEnable)
        } catch {
            $failed++
            Write-Host ('[FAIL] ' + $instanceName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host '--- Restoring AutoPlay / registry values ---'
    foreach ($entry in @(Get-ObjectPropertyValue $backup 'RegistryValues')) {
        if ($null -eq $entry) { continue }
        $lineName = ([string](Get-ObjectPropertyValue $entry 'Hive') + '\' + [string](Get-ObjectPropertyValue $entry 'Key') + '\' + [string](Get-ObjectPropertyValue $entry 'Name'))
        try {
            $action = Restore-RegistryBackupEntry -Entry $entry
            if ($action -eq 'removed') { $removed++ } else { $restored++ }
            Write-Host ('[RESTORED] ' + $lineName + ' (' + [string]$action + ')')
            if (Remove-EmptyRegistryKeyIfCreated -Entry $entry) {
                Write-Host ('[CLEANUP] Removed empty policy registry key created by Apply: ' + [string](Get-ObjectPropertyValue $entry 'Key'))
            }
        } catch {
            $failed++
            Write-Host ('[FAIL]     ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host '--- Restoring Edge SleepingTabsBlockedForUrls whitelist ---'
    $edge = Get-ObjectPropertyValue $backup 'EdgeWhitelist'
    if ($null -ne $edge -and (Test-ObjectHasProperty -Object $edge -Name 'OriginalEntries')) {
        try {
            $edgeChanges = Restore-EdgeWhitelistSnapshot -Snapshot $edge
            $restored++
            Write-Host ('[RESTORED] Edge whitelist reverted to original entries (changes=' + [string]$edgeChanges + '; unrelated user entries preserved).')
        } catch {
            $failed++
            Write-Host ('[FAIL] Edge whitelist restore error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    } else {
        Write-Host '[SKIP] No EdgeWhitelist snapshot section in backup.'
    }

    Write-Host ''
    Write-Host '--- Restoring High-DPI AppCompat Layers entries ---'
    foreach ($entry in @(Get-ObjectPropertyValue $backup 'Layers')) {
        if ($null -eq $entry) { continue }
        $lineName = ([string](Get-ObjectPropertyValue $entry 'Hive') + '\' + [string](Get-ObjectPropertyValue $entry 'Key') + '\' + [string](Get-ObjectPropertyValue $entry 'Name'))
        try {
            $action = Restore-RegistryBackupEntry -Entry $entry
            if ($action -eq 'removed') { $removed++ } else { $restored++ }
            Write-Host ('[RESTORED] ' + $lineName + ' (' + [string]$action + ')')
        } catch {
            $failed++
            Write-Host ('[FAIL]     ' + $lineName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host '--- Restoring SmartCard / CertPropSvc service states ---'
    foreach ($entry in @(Get-ObjectPropertyValue $backup 'Services')) {
        if ($null -eq $entry) { continue }
        $svcName = [string](Get-ObjectPropertyValue $entry 'Name')
        $existed = [bool](Get-ObjectPropertyValue $entry 'Exists')
        $startMode = [string](Get-ObjectPropertyValue $entry 'StartMode')
        $state = [string](Get-ObjectPropertyValue $entry 'State')
        if (-not $existed) {
            Write-Host ('[SKIP] Service did not exist at backup time: ' + $svcName)
            continue
        }
        try {
            $startupType = ConvertTo-ServiceStartupType -StartMode $startMode
            Set-Service -Name $svcName -StartupType $startupType -ErrorAction Stop
            $cim = Get-CimInstance -ClassName Win32_Service -Filter ("Name='" + $svcName + "'") -ErrorAction SilentlyContinue
            $currentState = ''
            if ($null -ne $cim) { $currentState = [string]$cim.State }
            if ($state -eq 'Running' -and $currentState -ne 'Running') {
                Start-Service -Name $svcName -ErrorAction Stop
            } elseif ($state -ne 'Running' -and $currentState -eq 'Running') {
                Stop-Service -Name $svcName -Force -ErrorAction Stop
            }
            $restored++
            Write-Host ('[RESTORED] ' + $svcName + ' StartMode=' + $startMode + ' State=' + $state)
        } catch {
            $failed++
            Write-Host ('[FAIL]     ' + $svcName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }

    Write-Host ''
    Write-Host ('[SUMMARY] restored=' + [string]$restored + ' removed=' + [string]$removed + ' failed=' + [string]$failed)
    if ($failed -gt 0) {
        Write-Host '[RESULT] RESTORE COMPLETED WITH FAILURES - inspect [FAIL] lines.' -ForegroundColor Red
        return 1
    }
    Write-Host '[RESULT] RESTORE SUCCESS - original state restored.' -ForegroundColor Green
    return 0
}

function Invoke-BankingServicesStart {
    Write-Host '=== Caihong Bank E-Bank: start 5 x86 bank background services ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -BankingServicesOnly.' -ForegroundColor Red
        return 1
    }
    [void](Assert-SafetyInvariants)
    $started = 0
    $failed = 0
    foreach ($svcName in $script:BankingServices) {
        try {
            $snap = Get-ServiceBackupSnapshot -Name $svcName
            if (-not [bool]$snap.Exists) {
                Write-Host ('[SKIP] Not installed: ' + $svcName)
                continue
            }
            if ([string]$snap.State -eq 'Running') {
                Write-Host ('[OK]   Already Running: ' + $svcName)
                $started++
                continue
            }
            Start-Service -Name $svcName -ErrorAction Stop
            $started++
            Write-Host ('[STARTED] ' + $svcName)
        } catch {
            $failed++
            Write-Host ('[FAIL] ' + $svcName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }
    Write-Host ('[SUMMARY] started_or_running=' + [string]$started + ' failed=' + [string]$failed)
    if ($failed -gt 0) { return 1 }
    return 0
}

function Invoke-BankingServicesStop {
    Write-Host '=== Caihong Bank E-Bank: stop 5 x86 bank background services ===' -ForegroundColor Cyan
    if (-not (Test-IsAdministrator)) {
        Write-Host '[FAIL] Administrator privileges are required for -StopBankingServices.' -ForegroundColor Red
        return 1
    }
    [void](Assert-SafetyInvariants)
    $stopped = 0
    $failed = 0
    foreach ($svcName in $script:BankingServices) {
        try {
            $snap = Get-ServiceBackupSnapshot -Name $svcName
            if (-not [bool]$snap.Exists) {
                Write-Host ('[SKIP] Not installed: ' + $svcName)
                continue
            }
            if ([string]$snap.State -ne 'Running') {
                Write-Host ('[OK]   Already stopped: ' + $svcName)
                $stopped++
                continue
            }
            Stop-Service -Name $svcName -Force -ErrorAction Stop
            $stopped++
            Write-Host ('[STOPPED] ' + $svcName)
        } catch {
            $failed++
            Write-Host ('[FAIL] ' + $svcName + ' error: ' + $_.Exception.Message) -ForegroundColor Red
        }
    }
    Write-Host ('[SUMMARY] stopped_or_already_stopped=' + [string]$stopped + ' failed=' + [string]$failed)
    if ($failed -gt 0) { return 1 }
    return 0
}

$modeCount = 0
if ($CheckOnly) { $modeCount++ }
if ($Apply) { $modeCount++ }
if ($Restore) { $modeCount++ }
if ($BankingServicesOnly) { $modeCount++ }
if ($StopBankingServices) { $modeCount++ }
if ($modeCount -eq 0) {
    $CheckOnly = $true
    $modeCount = 1
}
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
    } elseif ($BankingServicesOnly) {
        $exitCode = Invoke-BankingServicesStart
    } elseif ($StopBankingServices) {
        $exitCode = Invoke-BankingServicesStop
    }
    exit $exitCode
} catch {
    Write-Host ('[FATAL] ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
