#Requires -Version 5.1
<#
.SYNOPSIS
    Builds and installs Caihong Control Center for OnePlus Pad Pro (OPD2404 / caihong).

.DESCRIPTION
    Compiles CaihongControlCenter.cs together with CaihongArmouryUI.cs using the
    built-in .NET Framework 4.x csc.exe (zero NuGet / SDK dependencies) into
    C:\WinCaihong\CaihongControlCenter.exe, creates a Start Menu shortcut and an
    interactive logon Scheduled Task with highest privileges, then launches the
    tray utility. The ROG Armoury Crate SE style overlay, dashboard and HUD live
    in CaihongArmouryUI.cs (same namespace).

.PARAMETER Uninstall
    Stops the running utility, removes the scheduled task, Start Menu shortcut,
    installed executable and empty install directory.

.PARAMETER NoLaunch
    Compile and register autostart but do not start the utility immediately.

.PARAMETER PurgeConfig
    With -Uninstall, also removes %APPDATA%\CaihongControlCenter.

.PARAMETER InstallDir
    Installation directory. Default: C:\WinCaihong

.PARAMETER NoElevate
    Internal switch used after UAC self-elevation; skips the elevation check.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_control_center.ps1
    powershell -ExecutionPolicy Bypass -File .\install_control_center.ps1 -Uninstall
#>
[CmdletBinding()]
param(
    [switch]$Uninstall,
    [switch]$NoLaunch,
    [switch]$PurgeConfig,
    [switch]$NoElevate,
    [ValidateNotNullOrEmpty()]
    [string]$InstallDir = 'C:\WinCaihong'
)

$ErrorActionPreference = 'Stop'

$script:TaskName = 'CaihongControlCenter'
$script:ExeName = 'CaihongControlCenter.exe'
$script:ShortcutName = 'Caihong Control Center.lnk'
$script:SourceName = 'CaihongControlCenter.cs'
$script:ArmourySourceName = 'CaihongArmouryUI.cs'

function Write-Step {
    param([Parameter(Mandatory = $true)][string]$Text)
    Write-Host ('[CaihongControlCenter] ' + $Text)
}

function Test-IsAdmin {
    try {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    }
    catch {
        return $false
    }
}

# -----------------------------------------------------------------------------
# Self-elevation (UAC): re-launch with the same switches and -NoElevate
# -----------------------------------------------------------------------------
if (-not $NoElevate -and -not (Test-IsAdmin)) {
    $scriptFile = $PSCommandPath
    if ([string]::IsNullOrEmpty($scriptFile)) {
        $scriptFile = $MyInvocation.MyCommand.Definition
    }
    $argList = @(
        '-NoProfile',
        '-ExecutionPolicy', 'Bypass',
        '-File', ('"' + $scriptFile + '"'),
        '-InstallDir', ('"' + $InstallDir + '"')
    )
    if ($Uninstall) { $argList += '-Uninstall' }
    if ($NoLaunch) { $argList += '-NoLaunch' }
    if ($PurgeConfig) { $argList += '-PurgeConfig' }
    $argList += '-NoElevate'
    $argLine = $argList -join ' '

    Write-Host '[CaihongControlCenter] Administrator privileges are required. Requesting UAC elevation...'
    try {
        $proc = Start-Process -FilePath 'powershell.exe' -ArgumentList $argLine -Verb RunAs -Wait -PassThru
        if ($null -ne $proc) {
            exit $proc.ExitCode
        }
        exit 1
    }
    catch {
        Write-Host ('[CaihongControlCenter] Elevation was cancelled or failed: ' + $_.Exception.Message) -ForegroundColor Red
        exit 1
    }
}

function Find-Csc {
    $winDir = $env:WINDIR
    if ([string]::IsNullOrEmpty($winDir)) { $winDir = 'C:\Windows' }
    $candidates = @(
        (Join-Path $winDir 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'),
        (Join-Path $winDir 'Microsoft.NET\FrameworkArm64\v4.0.30319\csc.exe'),
        (Join-Path $winDir 'Microsoft.NET\Framework\v4.0.30319\csc.exe')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) {
            return $candidate
        }
    }
    return $null
}

function Stop-ControlCenterProcess {
    $procs = @(Get-Process -Name 'CaihongControlCenter' -ErrorAction SilentlyContinue)
    foreach ($p in $procs) {
        try {
            $p.CloseMainWindow() | Out-Null
        }
        catch { }
    }
    if ($procs.Count -gt 0) {
        Start-Sleep -Milliseconds 450
    }
    $remaining = @(Get-Process -Name 'CaihongControlCenter' -ErrorAction SilentlyContinue)
    foreach ($p in $remaining) {
        try {
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        }
        catch { }
    }
    if ($remaining.Count -gt 0) {
        Start-Sleep -Milliseconds 250
    }
}

function Invoke-Compile {
    param(
        [Parameter(Mandatory = $true)][string]$Csc,
        [Parameter(Mandatory = $true)][string[]]$Sources,
        [Parameter(Mandatory = $true)][string]$OutputExe
    )

    $outDir = Split-Path -Parent $OutputExe
    if (-not (Test-Path -LiteralPath $outDir)) {
        New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    }

    $tmpExe = $OutputExe + '.new'
    if (Test-Path -LiteralPath $tmpExe) {
        Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
    }

    $winDir = $env:WINDIR
    if ([string]::IsNullOrEmpty($winDir)) { $winDir = 'C:\Windows' }
    $fxCandidates = @(
        (Split-Path -Parent $Csc),
        (Join-Path $winDir 'Microsoft.NET\Framework64\v4.0.30319'),
        (Join-Path $winDir 'Microsoft.NET\FrameworkArm64\v4.0.30319'),
        (Join-Path $winDir 'Microsoft.NET\Framework\v4.0.30319')
    )
    $fxDir = $fxCandidates[0]
    foreach ($cand in $fxCandidates) {
        if ((Test-Path -LiteralPath (Join-Path $cand 'System.Windows.Forms.dll')) -and
            (Test-Path -LiteralPath (Join-Path $cand 'System.Web.Extensions.dll'))) {
            $fxDir = $cand
            break
        }
    }

    $refNames = @(
        'System.dll',
        'System.Core.dll',
        'System.Windows.Forms.dll',
        'System.Drawing.dll',
        'System.Management.dll',
        'System.Web.Extensions.dll'
    )

    $cscArgs = @(
        '/nologo',
        '/noconfig',
        '/target:winexe',
        '/optimize+',
        '/platform:anycpu',
        '/codepage:65001',
        '/warn:4',
        ('/out:"' + $tmpExe + '"')
    )
    foreach ($refName in $refNames) {
        $refPath = Join-Path $fxDir $refName
        if (-not (Test-Path -LiteralPath $refPath)) {
            throw ('Required .NET Framework reference assembly not found: ' + $refPath)
        }
        $cscArgs += ('/r:"' + $refPath + '"')
    }
    foreach ($src in $Sources) {
        if ([string]::IsNullOrWhiteSpace($src)) {
            throw 'Invoke-Compile received an empty source path.'
        }
        if (-not (Test-Path -LiteralPath $src)) {
            throw ('Source file not found: ' + $src)
        }
        $cscArgs += ('"' + $src + '"')
    }

    Write-Step ('Compiling with ' + $Csc)
    $argLine = $cscArgs -join ' '
    $proc = Start-Process -FilePath $Csc -ArgumentList $argLine -NoNewWindow -Wait -PassThru
    if ($proc.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $tmpExe) {
            Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
        }
        throw ('csc.exe compilation failed with exit code ' + $proc.ExitCode + '. Review the compiler output above.')
    }
    if (-not (Test-Path -LiteralPath $tmpExe)) {
        throw 'csc.exe reported success but no output executable was produced.'
    }

    if (Test-Path -LiteralPath $OutputExe) {
        Remove-Item -LiteralPath $OutputExe -Force -ErrorAction SilentlyContinue
    }
    Move-Item -LiteralPath $tmpExe -Destination $OutputExe -Force
    $info = Get-Item -LiteralPath $OutputExe
    $kb = [math]::Round($info.Length / 1024.0, 1)
    Write-Step ('Built: ' + $OutputExe + ' (' + $kb + ' KB)')
}

function Resolve-InteractiveUser {
    $current = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    if ($current -and $current -notmatch 'SYSTEM$|LOCAL SERVICE$|NETWORK SERVICE$') {
        return $current
    }
    try {
        $cs = Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction SilentlyContinue
        if ($cs -and -not [string]::IsNullOrWhiteSpace($cs.UserName)) {
            return $cs.UserName
        }
    }
    catch { }
    try {
        $exp = Get-CimInstance -ClassName Win32_Process -Filter "Name='explorer.exe'" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($exp) {
            $owner = Invoke-CimMethod -InputObject $exp -MethodName GetOwner -ErrorAction SilentlyContinue
            if ($owner -and -not [string]::IsNullOrWhiteSpace($owner.User)) {
                if (-not [string]::IsNullOrWhiteSpace($owner.Domain)) {
                    return ($owner.Domain + '\' + $owner.User)
                }
                return $owner.User
            }
        }
    }
    catch { }
    return $current
}

function New-StartMenuShortcut {
    param([Parameter(Mandatory = $true)][string]$ExePath)

    $current = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    if ($current -match 'SYSTEM$') {
        $programs = [Environment]::GetFolderPath('CommonPrograms')
    }
    else {
        $programs = [Environment]::GetFolderPath('Programs')
    }
    $lnkPath = Join-Path $programs $script:ShortcutName
    $wsh = New-Object -ComObject WScript.Shell
    try {
        $shortcut = $wsh.CreateShortcut($lnkPath)
        $shortcut.TargetPath = $ExePath
        $shortcut.WorkingDirectory = Split-Path -Parent $ExePath
        $shortcut.Description = 'OnePlus Pad Pro Control Center (OPD2404 / caihong)'
        $shortcut.IconLocation = $ExePath + ',0'
        $shortcut.Save()
    }
    finally {
        try { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($wsh) } catch { }
    }
    Write-Step ('Start Menu shortcut created: ' + $lnkPath)
}

function Register-AutostartTask {
    param([Parameter(Mandatory = $true)][string]$ExePath)

    $userId = Resolve-InteractiveUser
    Write-Step ('Registering logon Scheduled Task for ' + $userId + ' (Interactive, Highest privileges)')

    $action = New-ScheduledTaskAction -Execute $ExePath -WorkingDirectory (Split-Path -Parent $ExePath)
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User $userId
    $principal = New-ScheduledTaskPrincipal -UserId $userId -LogonType Interactive -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet `
        -AllowStartIfOnBatteries `
        -DontStopIfGoingOnBatteries `
        -StartWhenAvailable `
        -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -MultipleInstances IgnoreNew `
        -RestartCount 3 `
        -RestartInterval (New-TimeSpan -Minutes 1)

    Register-ScheduledTask `
        -TaskName $script:TaskName `
        -Action $action `
        -Trigger $trigger `
        -Principal $principal `
        -Settings $settings `
        -Description 'OnePlus Pad Pro Control Center and Magnetic Keyboard Bluetooth Handoff Daemon' `
        -Force | Out-Null

    Write-Step ('Scheduled Task registered: ' + $script:TaskName)
}

function Invoke-Uninstall {
    Write-Step 'Stopping running Caihong Control Center process...'
    Stop-ControlCenterProcess

    Write-Step 'Removing logon Scheduled Task...'
    $task = Get-ScheduledTask -TaskName $script:TaskName -ErrorAction SilentlyContinue
    if ($null -ne $task) {
        Unregister-ScheduledTask -TaskName $script:TaskName -Confirm:$false -ErrorAction SilentlyContinue
    }

    Write-Step 'Removing Start Menu shortcut...'
    $programs = [Environment]::GetFolderPath('Programs')
    $lnkPath = Join-Path $programs $script:ShortcutName
    if (Test-Path -LiteralPath $lnkPath) {
        Remove-Item -LiteralPath $lnkPath -Force -ErrorAction SilentlyContinue
    }

    Write-Step 'Removing installed executable...'
    $exePath = Join-Path $InstallDir $script:ExeName
    if (Test-Path -LiteralPath $exePath) {
        Remove-Item -LiteralPath $exePath -Force -ErrorAction SilentlyContinue
    }
    $tmpExe = $exePath + '.new'
    if (Test-Path -LiteralPath $tmpExe) {
        Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
    }

    if (Test-Path -LiteralPath $InstallDir) {
        $children = @(Get-ChildItem -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue)
        if ($children.Count -eq 0) {
            Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
            Write-Step ('Removed empty install directory: ' + $InstallDir)
        }
    }

    $appDataDir = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'CaihongControlCenter'
    if ($PurgeConfig) {
        Write-Step 'Purging user configuration...'
        if (Test-Path -LiteralPath $appDataDir) {
            Remove-Item -LiteralPath $appDataDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
    else {
        Write-Step ('User configuration kept at ' + $appDataDir + ' (use -PurgeConfig to remove).')
    }

    Write-Step 'Uninstall complete.'
}

# -----------------------------------------------------------------------------
# Main
# -----------------------------------------------------------------------------
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
if ([string]::IsNullOrEmpty($scriptDir)) { $scriptDir = (Get-Location).Path }
$sourcePath = Join-Path $scriptDir $script:SourceName
$armourySourcePath = Join-Path $scriptDir $script:ArmourySourceName
$targetExe = Join-Path $InstallDir $script:ExeName

try {
    if ($Uninstall) {
        Invoke-Uninstall
        exit 0
    }

    if (-not (Test-Path -LiteralPath $sourcePath)) {
        throw ('Source file not found: ' + $sourcePath)
    }
    if (-not (Test-Path -LiteralPath $armourySourcePath)) {
        throw ('Source file not found: ' + $armourySourcePath)
    }

    $cscPath = Find-Csc
    if ($null -eq $cscPath) {
        throw 'csc.exe (.NET Framework 4.x) was not found. Enable ".NET Framework 4.x" in Windows Features and retry.'
    }

    Write-Step 'Stopping any running instance before installation/update...'
    Stop-ControlCenterProcess

    Invoke-Compile -Csc $cscPath -Sources @($sourcePath, $armourySourcePath) -OutputExe $targetExe

    $bleSource = Join-Path $scriptDir 'CaihongBleHandoff.cs'
    $bleExe = Join-Path $InstallDir 'CaihongBleHandoff.exe'
    if (Test-Path -LiteralPath $bleSource) {
        $winDir = if ([string]::IsNullOrEmpty($env:WINDIR)) { 'C:\Windows' } else { $env:WINDIR }
        $wmDir = Join-Path $winDir 'System32\WinMetadata'
        $fxDir = Split-Path -Parent $cscPath
        $fxCandidates = @(
            $fxDir,
            (Join-Path $winDir 'Microsoft.NET\Framework64\v4.0.30319'),
            (Join-Path $winDir 'Microsoft.NET\FrameworkArm64\v4.0.30319'),
            (Join-Path $winDir 'Microsoft.NET\Framework\v4.0.30319')
        )
        foreach ($cand in $fxCandidates) {
            if ((Test-Path -LiteralPath (Join-Path $cand 'System.Runtime.WindowsRuntime.dll')) -and
                (Test-Path -LiteralPath (Join-Path $cand 'System.Runtime.InteropServices.WindowsRuntime.dll'))) {
                $fxDir = $cand
                break
            }
        }
        if ((Test-Path -LiteralPath (Join-Path $wmDir 'Windows.Devices.winmd')) -and
            (Test-Path -LiteralPath (Join-Path $wmDir 'Windows.Foundation.winmd'))) {
            Write-Step 'Compiling native WinRT BLE helper CaihongBleHandoff.exe...'
            $bleArgs = @(
                '/nologo', '/noconfig', '/target:exe', '/optimize+', '/platform:anycpu', '/codepage:65001',
                ('/r:"' + (Join-Path $fxDir 'mscorlib.dll') + '"'),
                ('/r:"' + (Join-Path $fxDir 'System.dll') + '"'),
                ('/r:"' + (Join-Path $fxDir 'System.Core.dll') + '"'),
                ('/r:"' + (Join-Path $fxDir 'System.Runtime.dll') + '"'),
                ('/r:"' + (Join-Path $fxDir 'System.Runtime.InteropServices.WindowsRuntime.dll') + '"'),
                ('/r:"' + (Join-Path $fxDir 'System.Runtime.WindowsRuntime.dll') + '"'),
                ('/r:"' + (Join-Path $wmDir 'Windows.Foundation.winmd') + '"'),
                ('/r:"' + (Join-Path $wmDir 'Windows.Devices.winmd') + '"'),
                ('/out:"' + $bleExe + '"'),
                ('"' + $bleSource + '"')
            ) -join ' '
            $pBle = Start-Process -FilePath $cscPath -ArgumentList $bleArgs -NoNewWindow -Wait -PassThru
            if ($pBle.ExitCode -eq 0 -and (Test-Path -LiteralPath $bleExe)) {
                Write-Step ('Built: ' + $bleExe)
            }
            else {
                Write-Step ('Warning: CaihongBleHandoff.exe build exited ' + $pBle.ExitCode + ' (falling back to PowerShell BLE helper)')
            }
        }
    }

    New-StartMenuShortcut -ExePath $targetExe
    Register-AutostartTask -ExePath $targetExe

    if ($NoLaunch) {
        Write-Step 'Skipping immediate launch (-NoLaunch).'
    }
    else {
        $current = [Security.Principal.WindowsIdentity]::GetCurrent().Name
        if ($current -match 'SYSTEM$') {
            Write-Step 'Running under SYSTEM; launching interactive Session 1 tray via Scheduled Task...'
            Start-ScheduledTask -TaskName $script:TaskName
        }
        else {
            Write-Step 'Launching Caihong Control Center...'
            Start-Process -FilePath $targetExe | Out-Null
        }
    }

    Write-Step 'Installation complete. Look for the tablet tray icon near the system clock.'
    exit 0
}
catch {
    Write-Host ('[CaihongControlCenter] ERROR: ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}