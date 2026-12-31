<#
.SYNOPSIS
    One-Click Windows 11 ARM64 OnePlus Pad Pro (OPD2404 / SM8650 / caihong) Tablet System Polish.

.DESCRIPTION
    Idempotent, reversible PowerShell 5.1-compatible utility covering four areas:
      1. Balanced PCIe ASPM & Wi-Fi 7 (WCN7850) Power Hygiene
         - Restore global SUB_PCIEXPRESS ASPM to Moderate (1) on AC/DC
         - Set wireless power saving: AC Maximum Performance (0), DC Medium Power Saving (1)
         - Preserve/guard WCN7850 per-device PCIe ASPM Opt-Out and qcwlan stability keys intact
      2. UFS 4.0 & 16 GB RAM Storage/Memory Hygiene
         - Ensure NTFS TRIM (DisableDeleteNotify = 0)
         - Disable unnecessary NtfsDisableLastAccessUpdate / NtfsDisable8dot3NameCreation overhead
         - Read-only audit of C: free space, pagefile policy, memory compression (never disables pagefile)
      3. Windows 11 Touch Keyboard & Tablet Ergonomics
         - Configure HKCU\Software\Microsoft\TabletTip\1.7 auto-invoke and tipband visibility
         - Ensure TabletInputService startup is Automatic
         - Optional safe DPI preset via -SetDpi 175 | 200 | 225 (not forced unless requested)
      4. S0ix / Standby Wake-Timer Cleanup
         - Disable noisy AC/DC wake timers (RTCWAKE AC=0 DC=0)
         - Read-only audit of Modern Standby S0 Low Power Idle advertisement

    Full backup/restore is stored as JSON at C:\WinCaihong\tablet_polish_backup.json by default.
    Supports -AuditOnly (read-only), -Apply, -Revert, and -WhatIf (dry-run preview).

.PARAMETER AuditOnly
    Read-only audit mode. Displays current vs target values and guard status without changing anything.

.PARAMETER Apply
    Apply the polish settings idempotently, save backup JSON, and print BEFORE -> AFTER table.

.PARAMETER Revert
    Restore all recorded settings from the JSON backup created by -Apply.

.PARAMETER SetDpi
    Optional per-user DPI scaling preset: 0 (disabled, default), 175, 200, or 225 (percent).
    DPI is never modified unless explicitly requested.

.PARAMETER BackupPath
    Path to JSON backup file (default C:\WinCaihong\tablet_polish_backup.json).

.PARAMETER LogPath
    Path to operation log file (default C:\WinCaihong\tablet_polish.log).

.EXAMPLE
    .\OptimizeTabletSystem.ps1 -AuditOnly
    .\OptimizeTabletSystem.ps1 -Apply
    .\OptimizeTabletSystem.ps1 -Apply -SetDpi 200
    .\OptimizeTabletSystem.ps1 -Apply -WhatIf
    .\OptimizeTabletSystem.ps1 -Revert
#>
[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'Medium')]
param(
    [switch]$AuditOnly,
    [switch]$Apply,
    [switch]$Revert,
    [ValidateSet('0', '175', '200', '225')]
    [int]$SetDpi = 0,
    [string]$BackupPath = 'C:\WinCaihong\tablet_polish_backup.json',
    [string]$LogPath = 'C:\WinCaihong\tablet_polish.log'
)

$ErrorActionPreference = 'Stop'

$script:ScriptVersion = '1.0.0'
$script:MainCmdlet = $PSCmdlet
$script:WhatIfActive = ([bool]$WhatIfPreference) -or $PSCmdlet.MyInvocation.BoundParameters.ContainsKey('WhatIf')
$script:EnableFileLog = $false
$script:LogPath = $LogPath
$script:SummaryRows = New-Object System.Collections.ArrayList

# --- Registry and PowerCfg GUIDs (OPD2404 / SM8650 / WCN7850) ---
$script:FsRegPath = 'HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem'
$script:TabletTipRegPath = 'HKCU:\Software\Microsoft\TabletTip\1.7'
$script:DesktopRegPath = 'HKCU:\Control Panel\Desktop'
$script:WcnPciBase = 'HKLM:\SYSTEM\CurrentControlSet\Enum\PCI'
$script:WcnPciGuid = 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'
$script:NetClassPath = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}'

$script:SubPcieExpress = 'SUB_PCIEXPRESS'
$script:SettingPcieAspm = 'EE12F906-D277-404B-B6DA-E5FA1A576DF5'
$script:SubWireless = '19cbb8fa-5279-450e-9fac-8a3d5fedd0c1'
$script:SettingWirelessPower = '12bbebe6-58d6-4636-95bb-3217ef867c1a'
$script:SubSleep = 'SUB_SLEEP'
$script:SettingRtcWake = 'BD3B718A-0680-4D9D-8AB2-E1D2B4AC806D'

function Write-PolishLog {
    param(
        [string]$Message,
        [string]$Level = 'INFO'
    )
    $line = "[$Level] $Message"
    # Write-Host uses the Information stream so helper functions returning objects/booleans stay clean
    Write-Host $line
    if ($script:EnableFileLog -and (-not [string]::IsNullOrWhiteSpace($script:LogPath))) {
        try {
            Add-Content -Path $script:LogPath -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
        } catch {
        }
    }
}

function Add-SummaryRow {
    param(
        [string]$Category,
        [string]$Setting,
        [string]$Before,
        [string]$After,
        [string]$Action
    )
    [void]$script:SummaryRows.Add([PSCustomObject]@{
        Category = $Category
        Setting  = $Setting
        Before   = $Before
        After    = $After
        Action   = $Action
    })
}

function Test-IsAdministrator {
    try {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Ensure-ParentDirectory {
    param([string]$FilePath)
    if ([string]::IsNullOrWhiteSpace($FilePath)) { return }
    $parent = Split-Path -Parent $FilePath
    if (-not [string]::IsNullOrWhiteSpace($parent) -and (-not (Test-Path -LiteralPath $parent))) {
        New-Item -ItemType Directory -Path $parent -Force -ErrorAction Stop | Out-Null
    }
}

function Get-ObjectPropertyValue {
    param(
        [object]$Object,
        [string]$Name,
        $Default = $null
    )
    if ($null -eq $Object) { return $Default }
    $prop = $Object.PSObject.Properties[$Name]
    if ($null -eq $prop) { return $Default }
    return $prop.Value
}

function Get-RegistryDword {
    param(
        [string]$Path,
        [string]$Name
    )
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $null }
        $item = Get-ItemProperty -Path $Path -ErrorAction SilentlyContinue
        if ($null -eq $item) { return $null }
        $prop = $item.PSObject.Properties[$Name]
        if ($null -eq $prop) { return $null }
        $signed = [int64]$prop.Value
        if ($signed -lt 0) { return [uint64]($signed + 4294967296) }
        return [uint64]($signed -band 0xFFFFFFFF)
    } catch {
        return $null
    }
}

function Set-RegistryDword {
    param(
        [string]$Path,
        [string]$Name,
        [uint64]$Value
    )
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    $unsigned = [uint64]($Value -band 4294967295)
    if ($unsigned -gt 2147483647) {
        $store = [int]([int64]$unsigned - 4294967296)
    } else {
        $store = [int]$unsigned
    }
    New-ItemProperty -Path $Path -Name $Name -PropertyType DWord -Value $store -Force -ErrorAction Stop | Out-Null
}

function Remove-RegistryPropertyIfExists {
    param(
        [string]$Path,
        [string]$Name
    )
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $item = Get-ItemProperty -Path $Path -ErrorAction SilentlyContinue
    if ($item -and $item.PSObject.Properties[$Name]) {
        Remove-ItemProperty -Path $Path -Name $Name -ErrorAction SilentlyContinue
    }
}

function Get-PowerCfgValue {
    param(
        [ValidateSet('AC', 'DC')]
        [string]$PowerSource,
        [string]$SubGroupGuid,
        [string]$SettingGuid
    )
    try {
        $lines = & powercfg /query SCHEME_CURRENT $SubGroupGuid $SettingGuid 2>$null
        if ($LASTEXITCODE -ne 0 -or -not $lines) { return $null }
        $text = ($lines -join "`n")
        if ($PowerSource -eq 'AC') {
            $pattern = '(?:Current AC Power Setting Index)[^\r\n]*?0x([0-9a-fA-F]+)'
        } else {
            $pattern = '(?:Current DC Power Setting Index)[^\r\n]*?0x([0-9a-fA-F]+)'
        }
        $m = [regex]::Match($text, $pattern, [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
        if ($m.Success) {
            return [Convert]::ToInt32($m.Groups[1].Value, 16)
        }
        # Locale-independent fallback: AC and DC index values are the last two 0x... lines
        $hexMatches = [regex]::Matches($text, '0x([0-9a-fA-F]+)')
        if ($hexMatches.Count -ge 2) {
            if ($PowerSource -eq 'AC') {
                $idx = $hexMatches.Count - 2
            } else {
                $idx = $hexMatches.Count - 1
            }
            return [Convert]::ToInt32($hexMatches[$idx].Groups[1].Value, 16)
        }
    } catch {
        return $null
    }
    return $null
}

function Set-PowerCfgValue {
    param(
        [ValidateSet('AC', 'DC')]
        [string]$PowerSource,
        [string]$SubGroupGuid,
        [string]$SettingGuid,
        [int]$Value
    )
    if ($PowerSource -eq 'AC') {
        & powercfg /setacvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value | Out-Null
    } else {
        & powercfg /setdcvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value | Out-Null
    }
    if ($LASTEXITCODE -ne 0) {
        throw "powercfg failed (exit $LASTEXITCODE) for $SubGroupGuid/$SettingGuid $PowerSource=$Value"
    }
}

function Sync-ActivePowerScheme {
    & powercfg /setactive SCHEME_CURRENT | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Write-PolishLog ("powercfg /setactive SCHEME_CURRENT returned exit code {0}" -f $LASTEXITCODE) 'WARN'
    }
}

function Invoke-FsUtilQuery {
    param([string]$FsName)
    try {
        $out = & fsutil behavior query $FsName 2>$null
        if ($LASTEXITCODE -ne 0 -or -not $out) { return $null }
        $text = ($out -join "`n")
        if ($FsName -eq 'DisableDeleteNotify') {
            $m = [regex]::Match($text, 'NTFS\s+DisableDeleteNotify\s*=\s*(\d+)', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
            if (-not $m.Success) {
                $m = [regex]::Match($text, 'DisableDeleteNotify\s*=\s*(\d+)', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
            }
            if ($m.Success) { return [int]$m.Groups[1].Value }
        } elseif ($FsName -eq 'DisableLastAccess') {
            $m = [regex]::Match($text, 'DisableLastAccess\s*=\s*(\d+)', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
            if ($m.Success) { return [int]$m.Groups[1].Value }
        } elseif ($FsName -eq 'Disable8dot3') {
            $m = [regex]::Match($text, 'Disable8dot3(?:\s+Name\s+Creation)?\s*=\s*(\d+)', [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
            if ($m.Success) { return [int]$m.Groups[1].Value }
        }
    } catch {
        return $null
    }
    return $null
}

function ConvertFrom-NtfsDisableLastAccessRaw {
    param([uint64]$Raw)
    if ($Raw -ge 2147483648) {
        return [int](($Raw -band 2147483647) -band 3)
    }
    if ($Raw -le 3) {
        return [int]$Raw
    }
    return [int]($Raw -band 3)
}

function Get-FsUtilLogicalValue {
    param(
        [string]$FsName,
        [string]$RegFallbackName
    )
    $val = Invoke-FsUtilQuery -FsName $FsName
    if ($null -ne $val) { return $val }
    if (-not [string]::IsNullOrEmpty($RegFallbackName)) {
        $raw = Get-RegistryDword -Path $script:FsRegPath -Name $RegFallbackName
        if ($null -ne $raw) {
            if ($FsName -eq 'DisableLastAccess') {
                return (ConvertFrom-NtfsDisableLastAccessRaw -Raw $raw)
            }
            if ($FsName -eq 'DisableDeleteNotify' -and $raw -le 2) {
                return [int]$raw
            }
            return [int]$raw
        }
    }
    return $null
}

function Set-FsUtilLogicalValue {
    param(
        [string]$FsName,
        [int]$Value,
        [string]$RegFallbackName
    )
    $ok = $false
    & fsutil behavior set $FsName $Value 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) {
        $ok = $true
    } elseif ($FsName -eq 'DisableDeleteNotify') {
        & fsutil behavior set DisableDeleteNotify NTFS $Value 2>$null | Out-Null
        if ($LASTEXITCODE -eq 0) { $ok = $true }
    }

    if (-not $ok -and (-not [string]::IsNullOrEmpty($RegFallbackName))) {
        if ($FsName -eq 'DisableLastAccess') {
            $raw = [uint64]2147483648 + [uint64]($Value -band 3)
            Set-RegistryDword -Path $script:FsRegPath -Name $RegFallbackName -Value $raw
            $ok = $true
        } else {
            Set-RegistryDword -Path $script:FsRegPath -Name $RegFallbackName -Value ([uint64]$Value)
            $ok = $true
        }
    }
    if (-not $ok) {
        throw "Failed to set fsutil behavior $FsName = $Value"
    }

    # Keep companion NTFS registry DWORD consistent when present
    if (-not [string]::IsNullOrEmpty($RegFallbackName)) {
        $desiredRaw = $null
        if ($FsName -eq 'DisableLastAccess') {
            $desiredRaw = [uint64]2147483648 + [uint64]($Value -band 3)
        } elseif ($FsName -eq 'Disable8dot3' -or $FsName -eq 'DisableDeleteNotify') {
            $desiredRaw = [uint64]$Value
        }
        if ($null -ne $desiredRaw) {
            $curReg = Get-RegistryDword -Path $script:FsRegPath -Name $RegFallbackName
            if ($null -ne $curReg -and $curReg -ne $desiredRaw) {
                Set-RegistryDword -Path $script:FsRegPath -Name $RegFallbackName -Value $desiredRaw
            }
        }
    }
}

function Get-ServiceStartupMode {
    param([string]$ServiceName)
    try {
        $svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
        if ($null -eq $svc) { return $null }
        try {
            $st = $svc.StartType
            if ($null -ne $st) { return [string]$st }
        } catch {
        }
        $cim = Get-CimInstance -ClassName Win32_Service -Filter ("Name='{0}'" -f $ServiceName) -ErrorAction SilentlyContinue
        if ($cim) {
            $sm = [string]$cim.StartMode
            if ($sm -eq 'Auto') { return 'Automatic' }
            return $sm
        }
    } catch {
        return $null
    }
    return $null
}

function Set-ServiceStartupMode {
    param(
        [string]$ServiceName,
        [string]$Mode
    )
    $normalized = ''
    if ($Mode -match '^(?i)auto') {
        $normalized = 'Automatic'
    } elseif ($Mode -match '^(?i)manual') {
        $normalized = 'Manual'
    } elseif ($Mode -match '^(?i)disabled') {
        $normalized = 'Disabled'
    } else {
        throw "Unsupported service startup mode '$Mode' for $ServiceName"
    }
    Set-Service -Name $ServiceName -StartupType $normalized -ErrorAction Stop
    if ($normalized -eq 'Automatic') {
        try {
            $svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
            if ($svc -and $svc.Status -ne 'Running') {
                Start-Service -Name $ServiceName -ErrorAction SilentlyContinue
            }
        } catch {
        }
    }
}

function Get-ManagedSettingsSpecs {
    param([int]$DpiPercent)
    $specs = New-Object System.Collections.ArrayList

    # --- 1. Balanced PCIe ASPM & Wi-Fi 7 (WCN7850) Power Hygiene ---
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'PcieAspmAc'
        Category     = 'PCIe/ASPM'
        Setting      = 'Global PCIe ASPM (AC)'
        Description  = 'Restore global SUB_PCIEXPRESS ASPM to Moderate (1) on AC so UFS/storage can use low-power states'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubPcieExpress
        SettingGuid  = $script:SettingPcieAspm
        PowerSource  = 'AC'
        TargetValue  = 1
        TargetLabel  = 'Moderate (1)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'PcieAspmDc'
        Category     = 'PCIe/ASPM'
        Setting      = 'Global PCIe ASPM (DC)'
        Description  = 'Restore global SUB_PCIEXPRESS ASPM to Moderate (1) on DC'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubPcieExpress
        SettingGuid  = $script:SettingPcieAspm
        PowerSource  = 'DC'
        TargetValue  = 1
        TargetLabel  = 'Moderate (1)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'WifiPowerAc'
        Category     = 'Wi-Fi Power'
        Setting      = 'Wireless Power Saving (AC)'
        Description  = 'Set AC wireless adapter power saving to Maximum Performance (0)'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubWireless
        SettingGuid  = $script:SettingWirelessPower
        PowerSource  = 'AC'
        TargetValue  = 0
        TargetLabel  = 'Max Performance (0)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'WifiPowerDc'
        Category     = 'Wi-Fi Power'
        Setting      = 'Wireless Power Saving (DC)'
        Description  = 'Set DC wireless adapter power saving to Medium Power Saving (1)'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubWireless
        SettingGuid  = $script:SettingWirelessPower
        PowerSource  = 'DC'
        TargetValue  = 1
        TargetLabel  = 'Medium Saving (1)'
    })

    # --- 2. UFS 4.0 & 16 GB RAM Storage/Memory Hygiene ---
    [void]$specs.Add([PSCustomObject]@{
        Id              = 'NtfsTrim'
        Category        = 'Storage/UFS'
        Setting         = 'NTFS TRIM (DisableDeleteNotify)'
        Description     = 'Ensure NTFS TRIM / UFS discard is enabled (DisableDeleteNotify = 0)'
        Kind            = 'FsUtil'
        FsName          = 'DisableDeleteNotify'
        RegFallbackName = 'DisableDeleteNotify'
        TargetValue     = 0
        TargetLabel     = 'Enabled (0)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id              = 'NtfsLastAccess'
        Category        = 'Storage/UFS'
        Setting         = 'NtfsDisableLastAccessUpdate'
        Description     = 'Disable last-access timestamp updates via fsutil DisableLastAccess=1 (NtfsDisableLastAccessUpdate=0x80000001)'
        Kind            = 'FsUtil'
        FsName          = 'DisableLastAccess'
        RegFallbackName = 'NtfsDisableLastAccessUpdate'
        TargetValue     = 1
        TargetLabel     = 'Disabled (1)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id              = 'Ntfs8dot3'
        Category        = 'Storage/UFS'
        Setting         = 'NtfsDisable8dot3NameCreation'
        Description     = 'Disable 8.3 short-name creation via fsutil Disable8dot3=1 (NtfsDisable8dot3NameCreation=1)'
        Kind            = 'FsUtil'
        FsName          = 'Disable8dot3'
        RegFallbackName = 'NtfsDisable8dot3NameCreation'
        TargetValue     = 1
        TargetLabel     = 'Disabled (1)'
    })

    # --- 3. Windows 11 Touch Keyboard & Tablet Ergonomics ---
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'TabletTipAutoInvoke'
        Category     = 'Touch/Ergonomics'
        Setting      = 'Touch Keyboard Auto-Invoke'
        Description  = 'Enable HKCU\Software\Microsoft\TabletTip\1.7 EnableDesktopModeAutoInvoke = 1'
        Kind         = 'RegDword'
        RegPath      = $script:TabletTipRegPath
        ValueName    = 'EnableDesktopModeAutoInvoke'
        TargetValue  = 1
        TargetLabel  = 'Enabled (1)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'TabletTipBandVisibility'
        Category     = 'Touch/Ergonomics'
        Setting      = 'Touch Keyboard Tipband Visibility'
        Description  = 'Enable HKCU\Software\Microsoft\TabletTip\1.7 TipbandDesiredVisibility = 1'
        Kind         = 'RegDword'
        RegPath      = $script:TabletTipRegPath
        ValueName    = 'TipbandDesiredVisibility'
        TargetValue  = 1
        TargetLabel  = 'Visible (1)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'TabletInputServiceStart'
        Category     = 'Touch/Ergonomics'
        Setting      = 'TabletInputService Startup'
        Description  = 'Ensure TabletInputService starts automatically'
        Kind         = 'ServiceStartup'
        ServiceName  = 'TabletInputService'
        TargetValue  = 'Automatic'
        TargetLabel  = 'Automatic'
    })

    # Optional DPI preset (only applied when -SetDpi explicitly requested)
    if ($DpiPercent -gt 0) {
        $logPixels = [int][math]::Round(96.0 * ($DpiPercent / 100.0))
        [void]$specs.Add([PSCustomObject]@{
            Id           = 'DpiLogPixels'
            Category     = 'DPI (optional)'
            Setting      = 'Desktop LogPixels'
            Description  = ("Optional DPI preset requested: {0}% (LogPixels={1})" -f $DpiPercent, $logPixels)
            Kind         = 'RegDword'
            RegPath      = $script:DesktopRegPath
            ValueName    = 'LogPixels'
            TargetValue  = $logPixels
            TargetLabel  = ("{0} ({1}%)" -f $logPixels, $DpiPercent)
        })
        [void]$specs.Add([PSCustomObject]@{
            Id           = 'DpiWin8Scaling'
            Category     = 'DPI (optional)'
            Setting      = 'Win8DpiScaling'
            Description  = ("Enable modern DPI scaling for optional {0}% preset" -f $DpiPercent)
            Kind         = 'RegDword'
            RegPath      = $script:DesktopRegPath
            ValueName    = 'Win8DpiScaling'
            TargetValue  = 1
            TargetLabel  = 'Enabled (1)'
        })
        [void]$specs.Add([PSCustomObject]@{
            Id           = 'DpiDesktopOverride'
            Category     = 'DPI (optional)'
            Setting      = 'DesktopDPIOverride'
            Description  = ("Clear legacy DPI override for optional {0}% preset" -f $DpiPercent)
            Kind         = 'RegDword'
            RegPath      = $script:DesktopRegPath
            ValueName    = 'DesktopDPIOverride'
            TargetValue  = 0
            TargetLabel  = '0'
        })
    }

    # --- 4. S0ix / Standby Wake-Timer Cleanup ---
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'WakeTimersAc'
        Category     = 'S0ix/Wake'
        Setting      = 'Wake Timers (RTCWAKE AC)'
        Description  = 'Disable AC wake timers (BD3B718A-0680-4D9D-8AB2-E1D2B4AC806D = 0)'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubSleep
        SettingGuid  = $script:SettingRtcWake
        PowerSource  = 'AC'
        TargetValue  = 0
        TargetLabel  = 'Disabled (0)'
    })
    [void]$specs.Add([PSCustomObject]@{
        Id           = 'WakeTimersDc'
        Category     = 'S0ix/Wake'
        Setting      = 'Wake Timers (RTCWAKE DC)'
        Description  = 'Disable DC wake timers so tablet does not randomly wake up in backpack'
        Kind         = 'PowerCfg'
        SubGroup     = $script:SubSleep
        SettingGuid  = $script:SettingRtcWake
        PowerSource  = 'DC'
        TargetValue  = 0
        TargetLabel  = 'Disabled (0)'
    })

    return $specs
}

function Format-PowerCfgLabel {
    param(
        [string]$SettingGuid,
        $Value
    )
    if ($null -eq $Value) { return '<unset>' }
    $v = [int]$Value
    if ($SettingGuid -eq $script:SettingPcieAspm) {
        if ($v -eq 0) { return 'Off (0)' }
        if ($v -eq 1) { return 'Moderate (1)' }
        if ($v -eq 2) { return 'Max Saving (2)' }
        return [string]$v
    }
    if ($SettingGuid -eq $script:SettingWirelessPower) {
        if ($v -eq 0) { return 'Max Perf (0)' }
        if ($v -eq 1) { return 'Medium (1)' }
        if ($v -eq 2) { return 'Max Saving (2)' }
        return [string]$v
    }
    if ($SettingGuid -eq $script:SettingRtcWake) {
        if ($v -eq 0) { return 'Disabled (0)' }
        if ($v -eq 1) { return 'Enabled (1)' }
        if ($v -eq 2) { return 'Important (2)' }
        return [string]$v
    }
    return [string]$v
}

function Format-SettingValue {
    param(
        [object]$Spec,
        $Value
    )
    if ($null -eq $Value) { return '<unset>' }
    if ($Spec.Kind -eq 'PowerCfg') {
        return (Format-PowerCfgLabel -SettingGuid $Spec.SettingGuid -Value $Value)
    }
    if ($Spec.Kind -eq 'FsUtil') {
        $v = [int]$Value
        if ($Spec.FsName -eq 'DisableDeleteNotify') {
            if ($v -eq 0) { return 'Enabled/TRIM (0)' }
            return ("Disabled ({0})" -f $v)
        }
        return [string]$v
    }
    return [string]$Value
}

function Test-ValueMatchesTarget {
    param(
        $Current,
        $Target
    )
    if ($null -eq $Current -or $null -eq $Target) { return $false }
    if (($Current -is [string]) -or ($Target -is [string])) {
        return ([string]$Current).Equals([string]$Target, [System.StringComparison]::OrdinalIgnoreCase)
    }
    return ([uint64]$Current -eq [uint64]$Target)
}

function Get-SettingCurrent {
    param([object]$Spec)
    switch ($Spec.Kind) {
        'PowerCfg' {
            return (Get-PowerCfgValue -PowerSource $Spec.PowerSource -SubGroupGuid $Spec.SubGroup -SettingGuid $Spec.SettingGuid)
        }
        'RegDword' {
            return (Get-RegistryDword -Path $Spec.RegPath -Name $Spec.ValueName)
        }
        'FsUtil' {
            return (Get-FsUtilLogicalValue -FsName $Spec.FsName -RegFallbackName $Spec.RegFallbackName)
        }
        'ServiceStartup' {
            return (Get-ServiceStartupMode -ServiceName $Spec.ServiceName)
        }
    }
    return $null
}

function Set-SettingValue {
    param(
        [object]$Spec,
        $Value
    )
    switch ($Spec.Kind) {
        'PowerCfg' {
            Set-PowerCfgValue -PowerSource $Spec.PowerSource -SubGroupGuid $Spec.SubGroup -SettingGuid $Spec.SettingGuid -Value ([int]$Value)
        }
        'RegDword' {
            Set-RegistryDword -Path $Spec.RegPath -Name $Spec.ValueName -Value ([uint64]$Value)
        }
        'FsUtil' {
            Set-FsUtilLogicalValue -FsName $Spec.FsName -Value ([int]$Value) -RegFallbackName $Spec.RegFallbackName
        }
        'ServiceStartup' {
            Set-ServiceStartupMode -ServiceName $Spec.ServiceName -Mode ([string]$Value)
        }
        default {
            throw "Unknown setting kind: $($Spec.Kind)"
        }
    }
}

function New-SettingBackupEntry {
    param(
        [object]$Spec,
        $BeforeValue,
        [bool]$BeforeExists,
        $AppliedValue
    )
    $entry = [ordered]@{
        Id           = $Spec.Id
        Category     = $Spec.Category
        Setting      = $Spec.Setting
        Description  = $Spec.Description
        Kind         = $Spec.Kind
        Target       = $Spec.TargetLabel
        BeforeValue  = $(if ($null -eq $BeforeValue) { $null } else { [string]$BeforeValue })
        BeforeExists = [bool]$BeforeExists
        AppliedValue = $(if ($null -eq $AppliedValue) { $null } else { [string]$AppliedValue })
    }
    if ($Spec.Kind -eq 'PowerCfg') {
        $entry['SubGroup'] = $Spec.SubGroup
        $entry['SettingGuid'] = $Spec.SettingGuid
        $entry['PowerSource'] = $Spec.PowerSource
    } elseif ($Spec.Kind -eq 'RegDword') {
        $entry['RegPath'] = $Spec.RegPath
        $entry['ValueName'] = $Spec.ValueName
    } elseif ($Spec.Kind -eq 'FsUtil') {
        $entry['FsName'] = $Spec.FsName
        $entry['RegFallbackName'] = $Spec.RegFallbackName
        $entry['RegPath'] = $script:FsRegPath
        $regRaw = $null
        if (-not [string]::IsNullOrEmpty($Spec.RegFallbackName)) {
            $regRaw = Get-RegistryDword -Path $script:FsRegPath -Name $Spec.RegFallbackName
        }
        $entry['BeforeRegExists'] = ($null -ne $regRaw)
        $entry['BeforeRegRaw'] = if ($null -eq $regRaw) { $null } else { [string]$regRaw }
    } elseif ($Spec.Kind -eq 'ServiceStartup') {
        $entry['ServiceName'] = $Spec.ServiceName
    }
    return [PSCustomObject]$entry
}

function Get-Wcn7850PciInstances {
    $list = New-Object System.Collections.ArrayList
    try {
        if (-not (Test-Path -LiteralPath $script:WcnPciBase)) { return $list }
        $devs = Get-ChildItem -Path $script:WcnPciBase -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like 'VEN_17CB&DEV_1107*' }
        foreach ($dev in $devs) {
            $insts = Get-ChildItem -Path $dev.PSPath -ErrorAction SilentlyContinue
            foreach ($inst in $insts) {
                [void]$list.Add($inst.PSPath)
            }
        }
    } catch {
    }
    return $list
}

function Get-Wcn7850NicClassKeys {
    $list = New-Object System.Collections.ArrayList
    try {
        if (-not (Test-Path -LiteralPath $script:NetClassPath)) { return $list }
        foreach ($sub in (Get-ChildItem -Path $script:NetClassPath -ErrorAction SilentlyContinue)) {
            if ($sub.PSChildName -notmatch '^\d{4}$') { continue }
            $props = Get-ItemProperty -Path $sub.PSPath -ErrorAction SilentlyContinue
            if ($null -eq $props) { continue }
            $matched = $false
            if ($props.PSObject.Properties['MatchingDeviceId'] -and ([string]$props.MatchingDeviceId -like '*ven_17cb*dev_1107*')) {
                $matched = $true
            }
            if ((-not $matched) -and $props.PSObject.Properties['ComponentId'] -and ([string]$props.ComponentId -like '*ven_17cb*dev_1107*')) {
                $matched = $true
            }
            if ((-not $matched) -and $props.PSObject.Properties['DriverDesc'] -and ([string]$props.DriverDesc -like '*FastConnect*7800*')) {
                $matched = $true
            }
            if (-not $matched) {
                $ndiPath = Join-Path $sub.PSPath 'Ndi'
                $ndi = Get-ItemProperty -Path $ndiPath -ErrorAction SilentlyContinue
                if ($ndi -and $ndi.PSObject.Properties['Service'] -and ([string]$ndi.Service -eq 'qcwlan')) {
                    $matched = $true
                }
            }
            if ($matched) {
                [void]$list.Add($sub.PSPath)
            }
        }
    } catch {
    }
    return $list
}

function Merge-BackupEntry {
    param(
        [hashtable]$BackupMap,
        [string]$Id,
        [object]$NewEntry
    )
    if ($BackupMap.ContainsKey($Id)) {
        $old = $BackupMap[$Id]
        $merged = [ordered]@{}
        foreach ($p in $old.PSObject.Properties) {
            $merged[$p.Name] = $p.Value
        }
        $merged['AppliedValue'] = $NewEntry.AppliedValue
        return [PSCustomObject]$merged
    }
    return $NewEntry
}

function Process-WcnGuardGroup {
    param(
        [object]$Items,
        [int]$HardwareCount,
        [string]$GroupLabel,
        [string]$Mode,
        [hashtable]$BackupMap,
        [object]$BackupEntries
    )
    $total = $Items.Count
    if ($total -eq 0) {
        Add-SummaryRow -Category 'WCN7850 Guard' -Setting $GroupLabel -Before 'WCN7850 not present' -After 'N/A' -Action 'N/A'
        return
    }
    $intact = 0
    $drifted = 0
    $restored = 0
    foreach ($item in $Items) {
        $cur = Get-RegistryDword -Path $item.RegPath -Name $item.ValueName
        if ($null -ne $cur -and $cur -eq $item.SafeValue) {
            $intact++
            if ($BackupMap.ContainsKey($item.Id)) {
                $old = $BackupMap[$item.Id]
                $merged = [ordered]@{}
                foreach ($p in $old.PSObject.Properties) { $merged[$p.Name] = $p.Value }
                $merged['AppliedValue'] = [string]$item.SafeValue
                [void]$BackupEntries.Add([PSCustomObject]$merged)
            }
            continue
        }
        $drifted++
        $beforeExists = ($null -ne $cur)
        $beforeStr = if ($beforeExists) { [string]$cur } else { '<unset>' }
        if ($Mode -ne 'Apply') { continue }
        $actionDesc = "Re-assert WCN7850 guard $($item.ValueName) = $($item.SafeValue)"
        if ($script:MainCmdlet.ShouldProcess($item.RegPath, $actionDesc)) {
            try {
                Set-RegistryDword -Path $item.RegPath -Name $item.ValueName -Value $item.SafeValue
                $restored++
                $newEntry = [PSCustomObject]([ordered]@{
                    Id           = $item.Id
                    Category     = $item.Category
                    Setting      = $item.Setting
                    Description  = $item.Description
                    Kind         = 'RegDword'
                    Target       = [string]$item.SafeValue
                    RegPath      = $item.RegPath
                    ValueName    = $item.ValueName
                    BeforeValue  = $(if ($beforeExists) { $beforeStr } else { $null })
                    BeforeExists = $beforeExists
                    AppliedValue = [string]$item.SafeValue
                })
                [void]$BackupEntries.Add((Merge-BackupEntry -BackupMap $BackupMap -Id $item.Id -NewEntry $newEntry))
            } catch {
                Write-PolishLog ("Failed to preserve WCN7850 guard {0}: {1}" -f $item.ValueName, $_.Exception.Message) 'WARN'
            }
        }
    }
    if ($Mode -eq 'Audit') {
        $act = if ($drifted -eq 0) { 'GUARD-OK' } else { 'GUARD-WARN' }
        Add-SummaryRow -Category 'WCN7850 Guard' -Setting $GroupLabel -Before ("{0}/{1} intact ({2} drifted)" -f $intact, $total, $drifted) -After ("{0}/{1} intact" -f $total, $total) -Action $act
    } else {
        $remaining = $total - $intact - $restored
        if ($script:WhatIfActive) {
            if ($drifted -eq 0) { $act = 'GUARD-OK' } else { $act = 'WHATIF' }
        } elseif ($drifted -eq 0) {
            $act = 'GUARD-OK'
        } elseif ($restored -gt 0 -and $remaining -eq 0) {
            $act = 'GUARD-RESTORED'
        } else {
            $act = 'GUARD-WARN'
        }
        Add-SummaryRow -Category 'WCN7850 Guard' -Setting $GroupLabel -Before ("{0}/{1} intact ({2} drifted)" -f $intact, $total, $drifted) -After ("{0}/{1} intact" -f ($intact + $restored), $total) -Action $act
    }
}

function Invoke-Wcn7850Guard {
    param(
        [ValidateSet('Audit', 'Apply')]
        [string]$Mode,
        [hashtable]$BackupMap = @{}
    )
    $pciInstances = @(Get-Wcn7850PciInstances)
    $nicKeys = @(Get-Wcn7850NicClassKeys)
    $backupEntries = New-Object System.Collections.ArrayList

    $pciItems = New-Object System.Collections.ArrayList
    foreach ($inst in $pciInstances) {
        $dp = Join-Path $inst 'Device Parameters'
        $guidPath = Join-Path $dp $script:WcnPciGuid
        $legacyPciPath = Join-Path $dp 'PCI'
        $wdfPath = Join-Path $dp 'WDF'
        $instTag = ($inst -replace '[^A-Za-z0-9]', '_')
        $pairs = @(
            @{ Path = $guidPath; Name = 'ASPMOptIn'; Value = 0 },
            @{ Path = $guidPath; Name = 'ASPMOptOut'; Value = 1 },
            @{ Path = $guidPath; Name = 'D3ColdSupported'; Value = 0 },
            @{ Path = $guidPath; Name = 'RecoveryDisabled'; Value = 1 },
            @{ Path = $legacyPciPath; Name = 'ASPMOptIn'; Value = 0 },
            @{ Path = $wdfPath; Name = 'WdfDirectedPowerTransitionEnable'; Value = 0 }
        )
        foreach ($pair in $pairs) {
            $leaf = Split-Path -Leaf $pair.Path
            [void]$pciItems.Add([PSCustomObject]@{
                Id          = ('WcnGuard_' + $instTag + '_' + $pair.Name + '_' + $leaf)
                RegPath     = $pair.Path
                ValueName   = $pair.Name
                SafeValue   = [uint64]$pair.Value
                Category    = 'WCN7850 Guard'
                Setting     = 'Per-Device PCI ASPM Opt-Out'
                Description = ("Preserve WCN7850 PCI stability key {0}\{1}" -f $pair.Path, $pair.Name)
            })
        }
    }

    $nicSafeDwords = [ordered]@{
        TxRxDpcEnable          = 0
        RecoveryPolicy         = 3
        EnableSecondaryStation = 0
        DmaAddressWidth        = 35
        PCIEPolicy             = 1
        ASPMValue              = 0
        S0D3ColdEnable         = 0
        S0IdleEnable           = 0
        psQpower               = 0
        LowPowerListenEnable   = 0
        SlpmEventEnable        = 0
        IdlePowerSave          = 0
        D3TimingOpEnable       = 0
        ftEnable               = 0
    }
    $nicItems = New-Object System.Collections.ArrayList
    foreach ($nic in $nicKeys) {
        $nicTag = Split-Path -Leaf $nic
        foreach ($kv in $nicSafeDwords.GetEnumerator()) {
            [void]$nicItems.Add([PSCustomObject]@{
                Id          = ('WcnGuard_' + $nicTag + '_' + $kv.Key)
                RegPath     = $nic
                ValueName   = $kv.Key
                SafeValue   = [uint64]$kv.Value
                Category    = 'WCN7850 Guard'
                Setting     = 'qcwlan Stability Keys'
                Description = ("Preserve qcwlan stability key {0}\{1}" -f $nic, $kv.Key)
            })
        }
    }

    Process-WcnGuardGroup -Items $pciItems -HardwareCount $pciInstances.Count -GroupLabel 'Per-Device PCI ASPM Opt-Out' -Mode $Mode -BackupMap $BackupMap -BackupEntries $backupEntries
    Process-WcnGuardGroup -Items $nicItems -HardwareCount $nicKeys.Count -GroupLabel 'qcwlan Stability Registry' -Mode $Mode -BackupMap $BackupMap -BackupEntries $backupEntries

    return [PSCustomObject]@{
        BackupEntries = $backupEntries
        PciPresent    = ($pciInstances.Count -gt 0)
        NicPresent    = ($nicKeys.Count -gt 0)
    }
}

function Load-BackupFile {
    param([string]$Path)
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $null }
        $raw = Get-Content -LiteralPath $Path -Raw -ErrorAction Stop
        if ([string]::IsNullOrWhiteSpace($raw)) { return $null }
        return ($raw | ConvertFrom-Json)
    } catch {
        Write-PolishLog ("Failed to read backup file {0}: {1}" -f $Path, $_.Exception.Message) 'WARN'
        return $null
    }
}

function Save-BackupFile {
    param(
        [string]$Path,
        [object]$BackupObject
    )
    $fullPath = [System.IO.Path]::GetFullPath($Path)
    Ensure-ParentDirectory -FilePath $fullPath
    $json = $BackupObject | ConvertTo-Json -Depth 6
    $utf8Bom = New-Object System.Text.UTF8Encoding($true)
    [System.IO.File]::WriteAllText($fullPath, $json, $utf8Bom)
}

function Invoke-AuditMode {
    param([object]$Specs)
    Write-PolishLog 'Running in AuditOnly mode (read-only; no changes applied).'
    foreach ($spec in $Specs) {
        $cur = Get-SettingCurrent -Spec $spec
        $curLabel = Format-SettingValue -Spec $spec -Value $cur
        $targetLabel = $spec.TargetLabel
        if (Test-ValueMatchesTarget -Current $cur -Target $spec.TargetValue) {
            $action = 'OK'
        } else {
            $action = 'DRIFT'
        }
        Add-SummaryRow -Category $spec.Category -Setting $spec.Setting -Before $curLabel -After $targetLabel -Action $action
    }
    [void](Invoke-Wcn7850Guard -Mode 'Audit' -BackupMap @{})
}

function Invoke-ApplyMode {
    param(
        [object]$Specs,
        [string]$BackupPath,
        [int]$DpiPercent
    )
    Write-PolishLog ("Running in Apply mode (WhatIf={0})." -f $script:WhatIfActive)

    $existingBackup = Load-BackupFile -Path $BackupPath
    $existingMap = @{}
    $createdUtc = (Get-Date).ToUniversalTime().ToString('o')
    if ($existingBackup) {
        $existingSettings = Get-ObjectPropertyValue -Object $existingBackup -Name 'Settings' -Default $null
        if ($existingSettings) {
            foreach ($e in @($existingSettings)) {
                $eid = [string](Get-ObjectPropertyValue -Object $e -Name 'Id' -Default '')
                if (-not [string]::IsNullOrEmpty($eid)) { $existingMap[$eid] = $e }
            }
        }
        $c = [string](Get-ObjectPropertyValue -Object $existingBackup -Name 'CreatedUtc' -Default '')
        if (-not [string]::IsNullOrEmpty($c)) { $createdUtc = $c }
    }

    $newEntries = New-Object System.Collections.ArrayList
    $anyPowerCfgApplied = $false
    $anyDpiChanged = $false

    foreach ($spec in $Specs) {
        $before = Get-SettingCurrent -Spec $spec
        $beforeStr = Format-SettingValue -Spec $spec -Value $before
        $beforeExists = ($null -ne $before)
        $matched = Test-ValueMatchesTarget -Current $before -Target $spec.TargetValue

        $action = 'NO-CHANGE'
        $afterVal = $before
        $afterStr = $beforeStr

        if ($matched) {
            $afterVal = $spec.TargetValue
            $afterStr = Format-SettingValue -Spec $spec -Value $afterVal
        } else {
            $actionDesc = ("Set {0} from {1} to {2}" -f $spec.Setting, $beforeStr, $spec.TargetLabel)
            if ($script:MainCmdlet.ShouldProcess($spec.Setting, $actionDesc)) {
                try {
                    Set-SettingValue -Spec $spec -Value $spec.TargetValue
                    $afterVal = Get-SettingCurrent -Spec $spec
                    $afterStr = Format-SettingValue -Spec $spec -Value $afterVal
                    if (Test-ValueMatchesTarget -Current $afterVal -Target $spec.TargetValue) {
                        $action = 'APPLIED'
                        if ($spec.Kind -eq 'PowerCfg') { $anyPowerCfgApplied = $true }
                        if ($spec.Category -like 'DPI*') { $anyDpiChanged = $true }
                    } else {
                        $action = 'READBACK-DIFF'
                        Write-PolishLog ("Readback mismatch for {0}: expected {1}, got {2}" -f $spec.Id, $spec.TargetLabel, $afterStr) 'WARN'
                    }
                } catch {
                    $action = 'ERROR'
                    $afterStr = 'ERROR'
                    Write-PolishLog ("Failed to apply {0}: {1}" -f $spec.Id, $_.Exception.Message) 'ERROR'
                }
            } else {
                $action = 'WHATIF'
                $afterVal = $spec.TargetValue
                $afterStr = $spec.TargetLabel
            }
        }

        Add-SummaryRow -Category $spec.Category -Setting $spec.Setting -Before $beforeStr -After $afterStr -Action $action

        $newEntry = New-SettingBackupEntry -Spec $spec -BeforeValue $before -BeforeExists $beforeExists -AppliedValue $afterVal
        [void]$newEntries.Add((Merge-BackupEntry -BackupMap $existingMap -Id $spec.Id -NewEntry $newEntry))
    }

    if ($anyPowerCfgApplied -and (-not $script:WhatIfActive)) {
        if ($script:MainCmdlet.ShouldProcess('Power Scheme', 'Activate SCHEME_CURRENT')) {
            Sync-ActivePowerScheme
        }
    }

    $guardResult = Invoke-Wcn7850Guard -Mode 'Apply' -BackupMap $existingMap
    if ($guardResult -and $guardResult.BackupEntries) {
        foreach ($ge in @($guardResult.BackupEntries)) {
            if ($null -ne $ge) { [void]$newEntries.Add($ge) }
        }
    }

    # Preserve any previously recorded backup entries not in current spec set (e.g. older optional DPI preset)
    $seenIds = @{}
    foreach ($ne in $newEntries) { $seenIds[[string]$ne.Id] = $true }
    foreach ($k in $existingMap.Keys) {
        if (-not $seenIds.ContainsKey([string]$k)) {
            [void]$newEntries.Add($existingMap[$k])
        }
    }

    if (-not $script:WhatIfActive) {
        $backupObj = [PSCustomObject]([ordered]@{
            SchemaVersion  = 1
            Script         = 'OptimizeTabletSystem.ps1'
            ScriptVersion  = $script:ScriptVersion
            CreatedUtc     = $createdUtc
            LastAppliedUtc = (Get-Date).ToUniversalTime().ToString('o')
            DpiRequested   = $DpiPercent
            BackupPath     = $BackupPath
            Settings       = @($newEntries.ToArray())
        })
        try {
            Save-BackupFile -Path $BackupPath -BackupObject $backupObj
            Write-PolishLog ("Backup saved: {0} ({1} settings tracked)" -f $BackupPath, ($newEntries.Count)) 'OK'
        } catch {
            Write-PolishLog ("Failed to save backup: {0}" -f $_.Exception.Message) 'ERROR'
        }
    }

    if ($anyDpiChanged -and (-not $script:WhatIfActive)) {
        Write-PolishLog 'DPI change applied: sign out and sign back in for the new scaling to take effect.'
    }
}

function Invoke-RevertMode {
    param([string]$BackupPath)
    Write-PolishLog ("Running in Revert mode (WhatIf={0})." -f $script:WhatIfActive)
    $backup = Load-BackupFile -Path $BackupPath
    if ($null -eq $backup) {
        Write-PolishLog ("Backup file not found or unreadable: {0}" -f $BackupPath) 'ERROR'
        return $false
    }
    $settings = Get-ObjectPropertyValue -Object $backup -Name 'Settings' -Default $null
    if ($null -eq $settings) {
        Write-PolishLog ("Backup file has no Settings entries: {0}" -f $BackupPath) 'ERROR'
        return $false
    }

    $anyPowerCfgRestored = $false
    $anyDpiRestored = $false

    foreach ($entry in @($settings)) {
        $category = [string](Get-ObjectPropertyValue -Object $entry -Name 'Category' -Default 'Restored')
        $setting = [string](Get-ObjectPropertyValue -Object $entry -Name 'Setting' -Default (Get-ObjectPropertyValue -Object $entry -Name 'Id' -Default 'Unknown'))
        $kind = [string](Get-ObjectPropertyValue -Object $entry -Name 'Kind' -Default '')
        $beforeExists = [bool](Get-ObjectPropertyValue -Object $entry -Name 'BeforeExists' -Default $false)
        $beforeValue = Get-ObjectPropertyValue -Object $entry -Name 'BeforeValue' -Default $null

        $currentBeforeStr = '<n/a>'
        $restoredAfterStr = '<n/a>'
        $action = 'SKIPPED'

        if ($kind -eq 'PowerCfg') {
            $powerSource = [string](Get-ObjectPropertyValue -Object $entry -Name 'PowerSource' -Default '')
            $subGroup = [string](Get-ObjectPropertyValue -Object $entry -Name 'SubGroup' -Default '')
            $settingGuid = [string](Get-ObjectPropertyValue -Object $entry -Name 'SettingGuid' -Default '')
            $cur = Get-PowerCfgValue -PowerSource $powerSource -SubGroupGuid $subGroup -SettingGuid $settingGuid
            $currentBeforeStr = Format-PowerCfgLabel -SettingGuid $settingGuid -Value $cur
            if ($beforeExists -and ($null -ne $beforeValue)) {
                $targetInt = [int]$beforeValue
                if ($script:MainCmdlet.ShouldProcess($setting, ("Restore {0}/{1} ({2}) to {3}" -f $subGroup, $settingGuid, $powerSource, $targetInt))) {
                    try {
                        Set-PowerCfgValue -PowerSource $powerSource -SubGroupGuid $subGroup -SettingGuid $settingGuid -Value $targetInt
                        $after = Get-PowerCfgValue -PowerSource $powerSource -SubGroupGuid $subGroup -SettingGuid $settingGuid
                        $restoredAfterStr = Format-PowerCfgLabel -SettingGuid $settingGuid -Value $after
                        $action = 'RESTORED'
                        $anyPowerCfgRestored = $true
                    } catch {
                        Write-PolishLog ("Failed to restore {0}: {1}" -f $setting, $_.Exception.Message) 'ERROR'
                        $action = 'ERROR'
                        $restoredAfterStr = 'ERROR'
                    }
                } else {
                    $action = 'WHATIF'
                    $restoredAfterStr = Format-PowerCfgLabel -SettingGuid $settingGuid -Value $targetInt
                }
            } else {
                $restoredAfterStr = $currentBeforeStr
            }
        } elseif ($kind -eq 'RegDword') {
            $regPath = [string](Get-ObjectPropertyValue -Object $entry -Name 'RegPath' -Default '')
            $valueName = [string](Get-ObjectPropertyValue -Object $entry -Name 'ValueName' -Default '')
            $curRaw = Get-RegistryDword -Path $regPath -Name $valueName
            if ($null -eq $curRaw) { $currentBeforeStr = '<unset>' } else { $currentBeforeStr = [string]$curRaw }
            if ($beforeExists -and ($null -ne $beforeValue)) {
                $targetUInt = [uint64]$beforeValue
                if ($script:MainCmdlet.ShouldProcess($valueName, ("Restore registry DWORD {0}\{1} to {2}" -f $regPath, $valueName, $targetUInt))) {
                    try {
                        Set-RegistryDword -Path $regPath -Name $valueName -Value $targetUInt
                        $afterRaw = Get-RegistryDword -Path $regPath -Name $valueName
                        if ($null -eq $afterRaw) { $restoredAfterStr = '<unset>' } else { $restoredAfterStr = [string]$afterRaw }
                        $action = 'RESTORED'
                        if ($regPath -like '*\Control Panel\Desktop*') { $anyDpiRestored = $true }
                    } catch {
                        Write-PolishLog ("Failed to restore registry {0}: {1}" -f $setting, $_.Exception.Message) 'ERROR'
                        $action = 'ERROR'
                        $restoredAfterStr = 'ERROR'
                    }
                } else {
                    $action = 'WHATIF'
                    $restoredAfterStr = [string]$targetUInt
                }
            } else {
                if ($script:MainCmdlet.ShouldProcess($valueName, ("Remove registry DWORD {0}\{1} (absent before apply)" -f $regPath, $valueName))) {
                    try {
                        Remove-RegistryPropertyIfExists -Path $regPath -Name $valueName
                        $afterRaw = Get-RegistryDword -Path $regPath -Name $valueName
                        if ($null -eq $afterRaw) { $restoredAfterStr = '<unset>' } else { $restoredAfterStr = [string]$afterRaw }
                        $action = 'REMOVED'
                        if ($regPath -like '*\Control Panel\Desktop*') { $anyDpiRestored = $true }
                    } catch {
                        Write-PolishLog ("Failed to remove registry {0}: {1}" -f $setting, $_.Exception.Message) 'ERROR'
                        $action = 'ERROR'
                        $restoredAfterStr = 'ERROR'
                    }
                } else {
                    $action = 'WHATIF'
                    $restoredAfterStr = '<removed>'
                }
            }
        } elseif ($kind -eq 'FsUtil') {
            $fsName = [string](Get-ObjectPropertyValue -Object $entry -Name 'FsName' -Default '')
            $regFallback = [string](Get-ObjectPropertyValue -Object $entry -Name 'RegFallbackName' -Default '')
            $curVal = Get-FsUtilLogicalValue -FsName $fsName -RegFallbackName $regFallback
            if ($null -eq $curVal) { $currentBeforeStr = '<unset>' } else { $currentBeforeStr = [string]$curVal }
            if ($beforeExists -and ($null -ne $beforeValue)) {
                $targetInt = [int]$beforeValue
                if ($script:MainCmdlet.ShouldProcess($setting, ("Restore fsutil {0} = {1}" -f $fsName, $targetInt))) {
                    try {
                        Set-FsUtilLogicalValue -FsName $fsName -Value $targetInt -RegFallbackName $regFallback
                        if (-not [string]::IsNullOrEmpty($regFallback)) {
                            $hadReg = [bool](Get-ObjectPropertyValue -Object $entry -Name 'BeforeRegExists' -Default $false)
                            if ($hadReg) {
                                $regRawStr = [string](Get-ObjectPropertyValue -Object $entry -Name 'BeforeRegRaw' -Default '')
                                if (-not [string]::IsNullOrEmpty($regRawStr)) {
                                    Set-RegistryDword -Path $script:FsRegPath -Name $regFallback -Value ([uint64]$regRawStr)
                                }
                            } else {
                                Remove-RegistryPropertyIfExists -Path $script:FsRegPath -Name $regFallback
                            }
                        }
                        $afterVal = Get-FsUtilLogicalValue -FsName $fsName -RegFallbackName $regFallback
                        if ($null -eq $afterVal) { $restoredAfterStr = '<unset>' } else { $restoredAfterStr = [string]$afterVal }
                        $action = 'RESTORED'
                    } catch {
                        Write-PolishLog ("Failed to restore fsutil {0}: {1}" -f $fsName, $_.Exception.Message) 'ERROR'
                        $action = 'ERROR'
                        $restoredAfterStr = 'ERROR'
                    }
                } else {
                    $action = 'WHATIF'
                    $restoredAfterStr = [string]$targetInt
                }
            } else {
                $restoredAfterStr = $currentBeforeStr
            }
        } elseif ($kind -eq 'ServiceStartup') {
            $svcName = [string](Get-ObjectPropertyValue -Object $entry -Name 'ServiceName' -Default '')
            $curMode = Get-ServiceStartupMode -ServiceName $svcName
            if ($null -eq $curMode) { $currentBeforeStr = '<not-found>' } else { $currentBeforeStr = [string]$curMode }
            if ($beforeExists -and ($null -ne $beforeValue)) {
                $targetMode = [string]$beforeValue
                if ($script:MainCmdlet.ShouldProcess($svcName, ("Restore service startup mode to {0}" -f $targetMode))) {
                    try {
                        Set-ServiceStartupMode -ServiceName $svcName -Mode $targetMode
                        $afterMode = Get-ServiceStartupMode -ServiceName $svcName
                        if ($null -eq $afterMode) { $restoredAfterStr = '<not-found>' } else { $restoredAfterStr = [string]$afterMode }
                        $action = 'RESTORED'
                    } catch {
                        Write-PolishLog ("Failed to restore service {0}: {1}" -f $svcName, $_.Exception.Message) 'ERROR'
                        $action = 'ERROR'
                        $restoredAfterStr = 'ERROR'
                    }
                } else {
                    $action = 'WHATIF'
                    $restoredAfterStr = $targetMode
                }
            } else {
                $restoredAfterStr = $currentBeforeStr
            }
        } else {
            $currentBeforeStr = '<unknown-kind>'
            $restoredAfterStr = '<skipped>'
            $action = 'SKIPPED'
        }

        Add-SummaryRow -Category $category -Setting $setting -Before $currentBeforeStr -After $restoredAfterStr -Action $action
    }

    if ($anyPowerCfgRestored -and (-not $script:WhatIfActive)) {
        if ($script:MainCmdlet.ShouldProcess('Power Scheme', 'Activate SCHEME_CURRENT after revert')) {
            Sync-ActivePowerScheme
        }
    }
    if ($anyDpiRestored -and (-not $script:WhatIfActive)) {
        Write-PolishLog 'DPI keys restored: sign out and sign back in for the change to take effect.'
    }
    return $true
}

function Add-InformationalAuditRows {
    # 16 GB RAM / 80 GiB UFS read-only hygiene checks (never modifies pagefile or memory settings)
    try {
        $drive = New-Object -TypeName System.IO.DriveInfo -ArgumentList 'C'
        if ($drive.IsReady -and $drive.TotalSize -gt 0) {
            $freePct = [math]::Round(($drive.AvailableFreeSpace / $drive.TotalSize) * 100.0, 1)
            $freeGiB = [math]::Round($drive.AvailableFreeSpace / 1GB, 2)
            $totalGiB = [math]::Round($drive.TotalSize / 1GB, 2)
            if ($freePct -ge 15.0) { $act = 'AUDIT-OK' } else { $act = 'AUDIT-LOW' }
            Add-SummaryRow -Category 'Storage/UFS' -Setting 'Volume C Free Space' -Before ("{0} GiB / {1} GiB ({2}%)" -f $freeGiB, $totalGiB, $freePct) -After '>=15% for UFS GC' -Action $act
        }
    } catch {
        Add-SummaryRow -Category 'Storage/UFS' -Setting 'Volume C Free Space' -Before '<unavailable>' -After '>=15% for UFS GC' -Action 'AUDIT'
    }

    try {
        $cs = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction Stop
        if ([bool]$cs.AutomaticManagedPagefile) {
            $pfState = 'System-Managed (enabled)'
        } else {
            $pfState = 'Configured (keep enabled)'
        }
        Add-SummaryRow -Category 'Memory/16GB' -Setting 'Pagefile Policy' -Before $pfState -After 'Keep enabled' -Action 'AUDIT'
    } catch {
        Add-SummaryRow -Category 'Memory/16GB' -Setting 'Pagefile Policy' -Before '<unavailable>' -After 'Keep enabled' -Action 'AUDIT'
    }

    try {
        $mm = Get-MMAgent -ErrorAction Stop
        $mc = [string]$mm.MemoryCompression
        Add-SummaryRow -Category 'Memory/16GB' -Setting 'Memory Compression' -Before $mc -After 'Keep enabled' -Action 'AUDIT'
    } catch {
        Add-SummaryRow -Category 'Memory/16GB' -Setting 'Memory Compression' -Before '<unavailable>' -After 'Keep enabled' -Action 'AUDIT'
    }

    try {
        $a = & powercfg /a 2>$null
        if ($LASTEXITCODE -eq 0 -and $a) {
            $txt = ($a -join "`n")
            if (($txt -match '(?i)\(S0\b') -or ($txt -match '(?i)S0\s+Low\s+Power\s+Idle')) {
                $s0State = 'S0 Low Power Idle listed'
            } else {
                $s0State = 'Not listed'
            }
            Add-SummaryRow -Category 'S0ix/Standby' -Setting 'Modern Standby (S0ix)' -Before $s0State -After 'Verify with powercfg /sleepstudy' -Action 'AUDIT'
        }
    } catch {
        Add-SummaryRow -Category 'S0ix/Standby' -Setting 'Modern Standby (S0ix)' -Before '<unavailable>' -After 'Verify with powercfg /sleepstudy' -Action 'AUDIT'
    }
}

# ============================================================================
# Main execution
# ============================================================================
$modeCount = 0
if ($AuditOnly) { $modeCount++ }
if ($Apply) { $modeCount++ }
if ($Revert) { $modeCount++ }

if ($modeCount -gt 1) {
    Write-Output '[ERROR] Specify only one mode: -AuditOnly, -Apply, or -Revert.'
    exit 2
}

if ($modeCount -eq 0) {
    if ($script:WhatIfActive) {
        $Apply = $true
    } else {
        $AuditOnly = $true
    }
}

if ($AuditOnly) {
    $modeName = 'AuditOnly'
} elseif ($Revert) {
    $modeName = 'Revert'
} else {
    $modeName = 'Apply'
}

if ((-not $AuditOnly) -and (-not $script:WhatIfActive)) {
    if (-not (Test-IsAdministrator)) {
        Write-Output '[ERROR] Administrator privileges are required for -Apply/-Revert. Run elevated, or use -AuditOnly / -WhatIf.'
        exit 1
    }
    try {
        Ensure-ParentDirectory -FilePath $script:LogPath
        Set-Content -Path $script:LogPath -Value ("=== OptimizeTabletSystem.ps1 v{0} ({1}, WhatIf={2}) {3} ===" -f $script:ScriptVersion, $modeName, $script:WhatIfActive, (Get-Date -Format 's')) -Encoding UTF8
        $script:EnableFileLog = $true
    } catch {
        $script:EnableFileLog = $false
    }
}

Write-PolishLog ("OptimizeTabletSystem.ps1 v{0} | Mode={1} | WhatIf={2} | SetDpi={3}" -f $script:ScriptVersion, $modeName, $script:WhatIfActive, $SetDpi)

$exitCode = 0
$specs = Get-ManagedSettingsSpecs -DpiPercent $SetDpi

if ($AuditOnly) {
    Invoke-AuditMode -Specs $specs
    Add-InformationalAuditRows
} elseif ($Apply) {
    Invoke-ApplyMode -Specs $specs -BackupPath $BackupPath -DpiPercent $SetDpi
    Add-InformationalAuditRows
} elseif ($Revert) {
    $revertOk = Invoke-RevertMode -BackupPath $BackupPath
    if (-not $revertOk) { $exitCode = 1 }
}

Write-Output ''
Write-Output '==================== Tablet System Polish Summary (BEFORE -> AFTER) ===================='
$script:SummaryRows | Format-Table -Property Category, Setting, Before, After, Action -AutoSize | Out-String -Width 240 | Write-Output
if ($modeName -eq 'Apply' -and (-not $script:WhatIfActive)) {
    Write-Output ("Backup JSON: {0}" -f $BackupPath)
}
Write-Output ("Done. Mode={0} ExitCode={1}" -f $modeName, $exitCode)
exit $exitCode