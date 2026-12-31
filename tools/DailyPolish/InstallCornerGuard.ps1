# InstallCornerGuard.ps1
# Installer / controller for CaihongCornerGuard v1.2.0 (OnePlus Pad Pro rounded-corner safe-area manager).
# Windows PowerShell 5.1+ compatible. No administrator rights required (HKCU only).
#
# v1.2.0 notes:
#   - numeric modes 0/1/2 and names off/workarea-only/smart are BOTH accepted everywhere
#     (CLI --mode, HKCU Mode, and this installer -Mode).
#   - default safe mode workarea-only: 32 px auto inset @ 3000x2120 + TopInsetPx 0.
#   - smart mode: 36 px auto inset @ 3000x2120 + 12 px default top inset when TopInsetPx == 0.
#   - Control Center (ArmouryCornerGuard.TryInvokeCli) runs:
#       CaihongCornerGuard.exe --mode <0|1|2> --inset <px>
#     which now saves config, applies --once immediately (SPI_SETWORKAREA + zero-flicker
#     SetWindowPos nudge of maximized windows), and either reloads a running daemon via
#     Local\CaihongCornerGuard_Reload or spawns a detached --daemon child.
#   - log file: C:\WinCaihong\CaihongCornerGuard.log
#
# Examples:
#   .\InstallCornerGuard.ps1
#       Compile CaihongCornerGuard.cs, install to C:\WinCaihong\CaihongCornerGuard.exe (the exact
#       path invoked by CaihongControlCenter ArmouryCornerGuard.TryInvokeCli), apply DEFAULT SAFE
#       mode (workarea-only: SPI_SETWORKAREA 32 px auto inset @ 3000x2120 + zero-flicker
#       maximized-window nudge + TaskbarAl=1 centered taskbar, ZERO AppBars, ZERO Shell_TrayWnd
#       SetWindowPos fighting), register hidden logon launcher, start daemon.
#   .\InstallCornerGuard.ps1 -Mode smart -Inset 36 -TopInset 12
#   .\InstallCornerGuard.ps1 -Mode 2 -Inset 28 -TopInset 0       # numeric mode aliases 0/1/2
#   .\InstallCornerGuard.ps1 -Mode workarea-only
#   .\InstallCornerGuard.ps1 -Mode smart -ResizeTaskbar   # explicit opt-in only (OFF by default)
#   .\InstallCornerGuard.ps1 -Once
#   .\InstallCornerGuard.ps1 -Status
#   .\InstallCornerGuard.ps1 -Restore
#   .\InstallCornerGuard.ps1 -Uninstall

[CmdletBinding()]
param(
    [ValidateSet('smart', 'workarea-only', 'off', '0', '1', '2')]
    [string]$Mode = 'workarea-only',

    [int]$Inset = -1,

    [int]$TopInset = -1,

    [switch]$AutoInset,

    [ValidateSet('internal', 'primary', 'all')]
    [string]$Monitor = 'internal',

    [switch]$NoCenterTaskbar,

    [switch]$HideWidgets,

    [switch]$ResizeTaskbar,

    [switch]$NoAutoBypass,

    [switch]$Once,

    [switch]$NoStartup,

    [switch]$Restore,

    [switch]$Uninstall,

    [switch]$Status,

    [string]$InstallDir = 'C:\WinCaihong'
)

$ErrorActionPreference = 'Stop'

# Normalize numeric mode aliases (0=off, 1=workarea-only, 2=smart) to canonical names.
switch ($Mode) {
    '0' { $Mode = 'off' }
    '1' { $Mode = 'workarea-only' }
    '2' { $Mode = 'smart' }
    default { $Mode = $Mode.ToLowerInvariant() }
}

$scriptDir = $PSScriptRoot
if ([string]::IsNullOrEmpty($scriptDir)) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
}

$sourceCs = Join-Path $scriptDir 'CaihongCornerGuard.cs'
if (-not (Test-Path -LiteralPath $sourceCs)) {
    throw "CaihongCornerGuard.cs not found next to installer: $sourceCs"
}

if ([string]::IsNullOrEmpty($InstallDir)) {
    $InstallDir = 'C:\WinCaihong'
}

$exePath = Join-Path $InstallDir 'CaihongCornerGuard.exe'
$vbsPath = Join-Path $InstallDir 'CaihongCornerGuardLauncher.vbs'
$runKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runValueName = 'CaihongCornerGuard'
$configKeyPath = 'HKCU:\Software\CaihongWoA\CornerGuard'

function Find-CscExe {
    $candidates = @(
        (Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'),
        (Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'),
        (Join-Path $env:WINDIR 'Microsoft.NET\FrameworkArm64\v4.0.30319\csc.exe')
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c) {
            return $c
        }
    }
    $netDir = Join-Path $env:WINDIR 'Microsoft.NET'
    if (Test-Path -LiteralPath $netDir) {
        $found = Get-ChildItem -LiteralPath $netDir -Filter 'csc.exe' -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -like '*v4.0.30319*' } | Select-Object -First 1
        if ($null -ne $found) {
            return $found.FullName
        }
    }
    return $null
}

function Invoke-NativeChecked {
    param(
        [string]$FilePath,
        [string[]]$Arguments
    )
    $savedEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & $FilePath @Arguments 2>&1
        $exitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $savedEap
    }
    if ($null -ne $output) {
        foreach ($line in $output) {
            Write-Host $line.ToString()
        }
    }
    return $exitCode
}

function Stop-RunningCornerGuard {
    # Gracefully stop a previously installed daemon (v1.0/v1.1/v1.2) so the existing
    # C:\WinCaihong\CaihongCornerGuard.exe is unlocked before csc.exe overwrites it.
    if (Test-Path -LiteralPath $exePath) {
        try {
            $null = Invoke-NativeChecked -FilePath $exePath -Arguments @('--restore')
        }
        catch { }
    }
    $procs = @(Get-Process -Name 'CaihongCornerGuard' -ErrorAction SilentlyContinue)
    foreach ($p in $procs) {
        try {
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        }
        catch { }
    }
    if ($procs.Count -gt 0) {
        Start-Sleep -Milliseconds 400
    }
}

function Remove-StartupRegistration {
    if (Test-Path -LiteralPath $runKeyPath) {
        $existing = Get-ItemProperty -LiteralPath $runKeyPath -Name $runValueName -ErrorAction SilentlyContinue
        if ($null -ne $existing) {
            Remove-ItemProperty -LiteralPath $runKeyPath -Name $runValueName -ErrorAction SilentlyContinue
            Write-Host "Removed logon launcher registration ($runValueName)."
        }
    }
}

if ($Status) {
    Write-Host "CornerGuard install dir: $InstallDir"
    if (Test-Path -LiteralPath $exePath) {
        & $exePath --status
    }
    else {
        Write-Host "Not compiled/installed yet (missing $exePath)."
    }
    if (Test-Path -LiteralPath $runKeyPath) {
        $runProp = Get-ItemProperty -LiteralPath $runKeyPath -Name $runValueName -ErrorAction SilentlyContinue
        if ($null -ne $runProp) {
            Write-Host "Logon launcher: $($runProp.$runValueName)"
        }
        else {
            Write-Host "Logon launcher: not registered"
        }
    }
    return
}

if ($Uninstall) {
    if (Test-Path -LiteralPath $exePath) {
        $null = Invoke-NativeChecked -FilePath $exePath -Arguments @('--restore')
    }
    Remove-StartupRegistration
    if (Test-Path -LiteralPath $vbsPath) {
        Remove-Item -LiteralPath $vbsPath -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $exePath) {
        Remove-Item -LiteralPath $exePath -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $InstallDir) {
        $remaining = Get-ChildItem -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
        if ($null -eq $remaining) {
            Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
        }
    }
    if (Test-Path -LiteralPath $configKeyPath) {
        Remove-Item -LiteralPath $configKeyPath -Recurse -Force -ErrorAction SilentlyContinue
    }
    Write-Host 'CaihongCornerGuard uninstalled and system restored.'
    return
}

if ($Restore) {
    if (Test-Path -LiteralPath $exePath) {
        $null = Invoke-NativeChecked -FilePath $exePath -Arguments @('--restore')
    }
    Remove-StartupRegistration
    Write-Host 'CaihongCornerGuard restored (WorkArea, taskbar, and tracked Explorer prefs).'
    return
}

if ($Mode -eq 'off') {
    if (Test-Path -LiteralPath $exePath) {
        $null = Invoke-NativeChecked -FilePath $exePath -Arguments @('--restore')
    }
    Remove-StartupRegistration
    Write-Host 'CaihongCornerGuard restored (mode off).'
    return
}

# 1. Compile CaihongCornerGuard.cs with legacy C# 5.0 compiler (csc.exe /noconfig).
$csc = Find-CscExe
if ($null -eq $csc) {
    throw 'Could not locate .NET Framework 4.x csc.exe (v4.0.30319).'
}
Write-Host "Using compiler: $csc"

if (-not (Test-Path -LiteralPath $InstallDir)) {
    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
}

# Unlock a previously installed/running CaihongCornerGuard.exe (old daemon) before overwrite.
Stop-RunningCornerGuard

$cscArgs = @(
    '/noconfig',
    '/nologo',
    '/target:exe',
    '/optimize+',
    '/platform:anycpu',
    '/r:System.dll',
    ('/out:' + $exePath),
    $sourceCs
)

Write-Host 'Compiling CaihongCornerGuard.cs ...'
$compileExit = Invoke-NativeChecked -FilePath $csc -Arguments $cscArgs
if ($compileExit -ne 0) {
    throw "C# compilation failed with exit code $compileExit."
}
if (-not (Test-Path -LiteralPath $exePath)) {
    throw "Compiled executable not found: $exePath"
}
Write-Host "Compiled: $exePath"

# 2. Build configuration arguments.
$cfgArgs = New-Object System.Collections.Generic.List[string]
$cfgArgs.Add('--mode')
$cfgArgs.Add($Mode)
if ($AutoInset) {
    $cfgArgs.Add('--auto-inset')
}
elseif ($Inset -ge 0) {
    $cfgArgs.Add('--inset')
    $cfgArgs.Add($Inset.ToString())
}
if ($TopInset -ge 0) {
    $cfgArgs.Add('--top-inset')
    $cfgArgs.Add($TopInset.ToString())
}
$cfgArgs.Add('--monitor')
$cfgArgs.Add($Monitor)
if ($NoCenterTaskbar) {
    $cfgArgs.Add('--no-center-taskbar')
}
if ($HideWidgets) {
    $cfgArgs.Add('--hide-widgets')
}
if ($ResizeTaskbar) {
    $cfgArgs.Add('--resize-taskbar')
}
if ($NoAutoBypass) {
    $cfgArgs.Add('--no-auto-bypass')
}

# 3. Apply once immediately.
$applyArgs = New-Object System.Collections.Generic.List[string]
foreach ($a in $cfgArgs) { $applyArgs.Add($a) }
$applyArgs.Add('--once')

Write-Host 'Applying safe-area configuration ...'
$applyArray = $applyArgs.ToArray()
$applyExit = Invoke-NativeChecked -FilePath $exePath -Arguments $applyArray
if ($applyExit -ne 0) {
    throw "Apply failed with exit code $applyExit."
}

if ($Once) {
    Write-Host 'CornerGuard applied once. Daemon not started (-Once).'
    return
}

# 4. Register hidden logon launcher (HKCU Run + WScript hidden wrapper) unless -NoStartup.
if (-not $NoStartup) {
    $vbsContent = @'
Set fso = CreateObject("Scripting.FileSystemObject")
p = fso.GetParentFolderName(WScript.ScriptFullName)
Set sh = CreateObject("WScript.Shell")
sh.Run Chr(34) & p & "\CaihongCornerGuard.exe" & Chr(34) & " --daemon", 0, False
'@
    Set-Content -LiteralPath $vbsPath -Value $vbsContent -Encoding ASCII
    if (-not (Test-Path -LiteralPath $runKeyPath)) {
        New-Item -Path $runKeyPath -Force | Out-Null
    }
    $runCmd = 'wscript.exe //B //NoLogo "' + $vbsPath + '"'
    Set-ItemProperty -LiteralPath $runKeyPath -Name $runValueName -Value $runCmd -Type String
    Write-Host "Registered hidden logon launcher ($runValueName)."
}

# 5. Start background daemon (hidden window; existing daemon is notified to reload).
Write-Host 'Starting CornerGuard daemon ...'
Start-Process -FilePath $exePath -ArgumentList @('--daemon') -WindowStyle Hidden
Start-Sleep -Milliseconds 1200

$statusExit = Invoke-NativeChecked -FilePath $exePath -Arguments @('--status')
if ($statusExit -ne 0) {
    throw "Status query failed with exit code $statusExit."
}
Write-Host 'CaihongCornerGuard installed and running.'