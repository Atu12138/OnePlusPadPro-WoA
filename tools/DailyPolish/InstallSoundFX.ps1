#Requires -Version 5.1
<#
.SYNOPSIS
    Builds, installs and configures Caihong SoundFX (Apple acoustic pack apple-v2)
    for OnePlus Pad Pro (OPD2404 / caihong).

.DESCRIPTION
    Compiles CaihongSoundFX.cs with the built-in .NET Framework 4.x csc.exe
    (C# 5.0, zero NuGet / SDK dependencies) into C:\WinCaihong\CaihongSoundFX.exe,
    generates the 8 built-in 48 kHz / 16-bit / stereo PCM Apple-style WAV sound
    effects into C:\WinCaihong\sounds, seeds the HKCU\Software\CaihongWoA\SoundFX
    configuration defaults and registers an interactive logon Scheduled Task
    (Session 1, Highest privileges) that plays Apple iOS / iPadOS / macOS style
    sounds for screen lock / unlock, folio lid close / open, magnetic keyboard
    attach / detach and AC / fast-charge plug-in events.

    Sound pack versioning: C:\WinCaihong\sounds\.pack_version and
    sound_pack_version.txt hold "apple-v2". Old android-v1 WAVs are refreshed
    automatically on install unless the user places custom.flag in the sounds
    directory (custom WAV overrides are always preserved).

    Playback uses a persistent warm winmm waveOut stream while the display is
    ON (silent 250 ms PCM keepalive chunks), a 45 ms silent wake pre-roll on
    cold starts and a warm release on screen-off so S0ix is never blocked. All
    three display GUIDs (CONSOLE_DISPLAY_STATE, SESSION_DISPLAY_STATUS,
    MONITOR_POWER_ON) plus WTSRegisterSessionNotification are registered.

.PARAMETER Uninstall
    Stops the daemon, removes the Scheduled Task and installed executable.
    Generated and custom sounds in the sounds directory are kept unless
    -PurgeSounds is supplied.

.PARAMETER TestAll
    Plays all 8 built-in sound effects sequentially using the installed
    executable (--test-all) and exits with its exit code.

.PARAMETER Disable
    Sets HKCU\Software\CaihongWoA\SoundFX\Enabled = 0. A running daemon
    hot-reloads this change within one 120 ms watch tick.

.PARAMETER Enable
    Sets HKCU\Software\CaihongWoA\SoundFX\Enabled = 1.

.PARAMETER Volume
    Sets HKCU\Software\CaihongWoA\SoundFX\VolumePercent (1..100).

.PARAMETER NoLaunch
    Compile, generate sounds, seed defaults and register autostart, but do not
    launch the daemon immediately.

.PARAMETER PurgeSounds
    With -Uninstall, also deletes the sounds directory.

.PARAMETER PurgeConfig
    With -Uninstall, also removes HKCU\Software\CaihongWoA\SoundFX.

.PARAMETER InstallDir
    Installation directory. Default: C:\WinCaihong

.PARAMETER NoElevate
    Internal switch used after UAC self-elevation; skips the elevation check.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1 -TestAll
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1 -Volume 80
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1 -Disable
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1 -Enable
    powershell -ExecutionPolicy Bypass -File .\InstallSoundFX.ps1 -Uninstall
#>
[CmdletBinding()]
param(
    [switch]$Uninstall,
    [switch]$TestAll,
    [switch]$Disable,
    [switch]$Enable,
    [ValidateRange(1, 100)]
    [int]$Volume = 75,
    [switch]$NoLaunch,
    [switch]$PurgeSounds,
    [switch]$PurgeConfig,
    [switch]$NoElevate,
    [ValidateNotNullOrEmpty()]
    [string]$InstallDir = 'C:\WinCaihong'
)

$ErrorActionPreference = 'Stop'

$script:TaskName = 'CaihongSoundFX'
$script:ExeName = 'CaihongSoundFX.exe'
$script:SourceName = 'CaihongSoundFX.cs'
$script:ConfigRegPath = 'Software\CaihongWoA\SoundFX'

$hasVolume = $PSBoundParameters.ContainsKey('Volume')
$configMode = ($Disable -or $Enable -or $hasVolume)
$modeCount = 0
if ($Uninstall) { $modeCount++ }
if ($TestAll) { $modeCount++ }
if ($configMode) { $modeCount++ }

if ($modeCount -gt 1) {
    Write-Host '[CaihongSoundFX] ERROR: combine only one of -Uninstall, -TestAll, or config switches (-Disable / -Enable / -Volume).' -ForegroundColor Red
    exit 1
}
if ($Disable -and $Enable) {
    Write-Host '[CaihongSoundFX] ERROR: -Disable and -Enable cannot be used together.' -ForegroundColor Red
    exit 1
}

# Install (no mode switches) and -Uninstall need Administrator rights.
$needsElevation = $Uninstall -or ($modeCount -eq 0)

function Write-Step {
    param([Parameter(Mandatory = $true)][string]$Text)
    Write-Host ('[CaihongSoundFX] ' + $Text)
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

function Find-Csc {
    $winDir = $env:WINDIR
    if ([string]::IsNullOrEmpty($winDir)) { $winDir = 'C:\Windows' }
    $candidates = @(
        (Join-Path $winDir 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'),
        (Join-Path $winDir 'Microsoft.NET\Framework\v4.0.30319\csc.exe')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) {
            return $candidate
        }
    }
    return $null
}

function Stop-SoundFXProcess {
    $procs = @(Get-Process -Name 'CaihongSoundFX' -ErrorAction SilentlyContinue)
    foreach ($p in $procs) {
        try {
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        }
        catch { }
    }
    if ($procs.Count -gt 0) {
        Start-Sleep -Milliseconds 300
    }
}

function Initialize-SoundFXRegistry {
    $key = $null
    try {
        $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($script:ConfigRegPath)
        if ($null -eq $key) {
            throw ('Unable to create HKCU\' + $script:ConfigRegPath)
        }
        $defaults = @(
            @{ Name = 'Enabled'; Value = 1 },
            @{ Name = 'VolumePercent'; Value = 75 },
            @{ Name = 'EnableLock'; Value = 1 },
            @{ Name = 'EnableLid'; Value = 1 },
            @{ Name = 'EnablePogo'; Value = 1 },
            @{ Name = 'EnableCharge'; Value = 1 }
        )
        foreach ($d in $defaults) {
            $existing = $key.GetValue([string]$d.Name)
            if ($null -eq $existing) {
                $key.SetValue([string]$d.Name, [int]$d.Value, [Microsoft.Win32.RegistryValueKind]::DWord)
            }
        }
    }
    finally {
        if ($null -ne $key) { $key.Close() }
    }
}

function Set-SoundFXRegistryValue {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][int]$Value
    )
    $key = $null
    try {
        $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($script:ConfigRegPath)
        if ($null -eq $key) {
            throw ('Unable to open HKCU\' + $script:ConfigRegPath)
        }
        $key.SetValue($Name, $Value, [Microsoft.Win32.RegistryValueKind]::DWord)
    }
    finally {
        if ($null -ne $key) { $key.Close() }
    }
}

function Get-SoundFXRegistryState {
    $names = @('Enabled', 'VolumePercent', 'EnableLock', 'EnableLid', 'EnablePogo', 'EnableCharge')
    $state = @{}
    foreach ($n in $names) { $state[$n] = '?' }
    $key = $null
    try {
        $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($script:ConfigRegPath, $false)
        if ($null -ne $key) {
            foreach ($n in $names) {
                $v = $key.GetValue($n)
                if ($null -ne $v) { $state[$n] = [string]$v }
            }
        }
    }
    catch { }
    finally {
        if ($null -ne $key) { $key.Close() }
    }
    return $state
}

function Invoke-ConfigMode {
    Initialize-SoundFXRegistry
    if ($Disable) {
        Set-SoundFXRegistryValue -Name 'Enabled' -Value 0
    }
    if ($Enable) {
        Set-SoundFXRegistryValue -Name 'Enabled' -Value 1
    }
    if ($hasVolume) {
        Set-SoundFXRegistryValue -Name 'VolumePercent' -Value $Volume
    }
    $st = Get-SoundFXRegistryState
    Write-Step ('Config HKCU\' + $script:ConfigRegPath + ': Enabled=' + $st['Enabled'] + ' VolumePercent=' + $st['VolumePercent'] + ' EnableLock=' + $st['EnableLock'] + ' EnableLid=' + $st['EnableLid'] + ' EnablePogo=' + $st['EnablePogo'] + ' EnableCharge=' + $st['EnableCharge'])
    Write-Step 'Running daemon hot-reloads these settings within one 120 ms watch tick.'
}

function Invoke-TestAll {
    $exePath = Join-Path $InstallDir $script:ExeName
    if (-not (Test-Path -LiteralPath $exePath)) {
        throw ('Installed executable not found: ' + $exePath + '. Run InstallSoundFX.ps1 first.')
    }
    $soundsDir = Join-Path $InstallDir 'sounds'
    Write-Step ('Playing all 8 built-in apple-v2 sound effects via --test-all (' + $exePath + ')...')
    $argLine = '--test-all --sounds-dir "' + $soundsDir + '"'
    $proc = Start-Process -FilePath $exePath -ArgumentList $argLine -NoNewWindow -Wait -PassThru
    if ($null -eq $proc) {
        throw 'Failed to start CaihongSoundFX.exe --test-all.'
    }
    if ($proc.ExitCode -ne 0) {
        throw ('--test-all exited with code ' + $proc.ExitCode + '.')
    }
    Write-Step 'All 8 apple-v2 sound effects played.'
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

function Invoke-Compile {
    param(
        [Parameter(Mandatory = $true)][string]$Csc,
        [Parameter(Mandatory = $true)][string]$Source,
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
    $fxDir = Join-Path $winDir 'Microsoft.NET\Framework64\v4.0.30319'
    if (-not (Test-Path -LiteralPath (Join-Path $fxDir 'System.Windows.Forms.dll'))) {
        $fxDir = Join-Path $winDir 'Microsoft.NET\Framework\v4.0.30319'
    }

    $refNames = @(
        'mscorlib.dll',
        'System.dll',
        'System.Core.dll',
        'System.Drawing.dll',
        'System.Windows.Forms.dll'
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
    $cscArgs += ('"' + $Source + '"')

    Write-Step ('Compiling with ' + $Csc)
    $argLine = $cscArgs -join ' '
    $proc = Start-Process -FilePath $Csc -ArgumentList $argLine -NoNewWindow -Wait -PassThru
    if ($null -eq $proc -or $proc.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $tmpExe) {
            Remove-Item -LiteralPath $tmpExe -Force -ErrorAction SilentlyContinue
        }
        $code = -1
        if ($null -ne $proc) { $code = $proc.ExitCode }
        throw ('csc.exe compilation failed with exit code ' + $code + '. Review the compiler output above.')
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

function Register-AutostartTask {
    param(
        [Parameter(Mandatory = $true)][string]$ExePath,
        [Parameter(Mandatory = $true)][string]$SoundsDir
    )

    $userId = Resolve-InteractiveUser
    Write-Step ('Registering logon Scheduled Task for ' + $userId + ' (Session 1 interactive, Highest privileges)')

    $actionArgs = '--sounds-dir "' + $SoundsDir + '"'
    $action = New-ScheduledTaskAction -Execute $ExePath -Argument $actionArgs -WorkingDirectory (Split-Path -Parent $ExePath)
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User $userId
    $principal = New-ScheduledTaskPrincipal -UserId $userId -LogonType Interactive -RunLevel Highest
    $settingParams = @{
        AllowStartIfOnBatteries = $true
        DontStopIfGoingOnBatteries = $true
        StartWhenAvailable = $true
        ExecutionTimeLimit = [TimeSpan]::Zero
        MultipleInstances = 'IgnoreNew'
        RestartCount = 3
        RestartInterval = (New-TimeSpan -Minutes 1)
    }
    $settings = New-ScheduledTaskSettingsSet @settingParams

    Register-ScheduledTask -TaskName $script:TaskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Description 'OnePlus Pad Pro Apple Acoustic System Sound Effects Daemon (apple-v2, OPD2404 / caihong)' -Force | Out-Null

    Write-Step ('Scheduled Task registered: ' + $script:TaskName)
}

function Invoke-Uninstall {
    Write-Step 'Stopping running CaihongSoundFX process...'
    Stop-SoundFXProcess

    Write-Step 'Removing logon Scheduled Task...'
    $task = Get-ScheduledTask -TaskName $script:TaskName -ErrorAction SilentlyContinue
    if ($null -ne $task) {
        Unregister-ScheduledTask -TaskName $script:TaskName -Confirm:$false -ErrorAction SilentlyContinue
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

    $soundsDir = Join-Path $InstallDir 'sounds'
    if ($PurgeSounds) {
        Write-Step ('Purging sounds directory: ' + $soundsDir)
        if (Test-Path -LiteralPath $soundsDir) {
            Remove-Item -LiteralPath $soundsDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
    else {
        Write-Step ('Sounds kept at ' + $soundsDir + ' (use -PurgeSounds to remove).')
    }

    if ($PurgeConfig) {
        Write-Step ('Removing configuration HKCU\' + $script:ConfigRegPath + '...')
        try {
            [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($script:ConfigRegPath, $false)
        }
        catch { }
    }

    if (Test-Path -LiteralPath $InstallDir) {
        $children = @(Get-ChildItem -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue)
        if ($children.Count -eq 0) {
            Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue
            Write-Step ('Removed empty install directory: ' + $InstallDir)
        }
    }

    Write-Step 'Uninstall complete.'
}

# -----------------------------------------------------------------------------
# Self-elevation (UAC) for install / uninstall only; config and preview modes
# run in the caller's context (HKCU belongs to the interactive user).
# -----------------------------------------------------------------------------
if (-not $NoElevate -and $needsElevation -and -not (Test-IsAdmin)) {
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
    if ($PurgeSounds) { $argList += '-PurgeSounds' }
    if ($PurgeConfig) { $argList += '-PurgeConfig' }
    $argList += '-NoElevate'
    $argLine = $argList -join ' '

    Write-Host '[CaihongSoundFX] Administrator privileges are required. Requesting UAC elevation...'
    try {
        $proc = Start-Process -FilePath 'powershell.exe' -ArgumentList $argLine -Verb RunAs -Wait -PassThru
        if ($null -ne $proc) {
            exit $proc.ExitCode
        }
        exit 1
    }
    catch {
        Write-Host ('[CaihongSoundFX] Elevation was cancelled or failed: ' + $_.Exception.Message) -ForegroundColor Red
        exit 1
    }
}

# -----------------------------------------------------------------------------
# Main
# -----------------------------------------------------------------------------
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
if ([string]::IsNullOrEmpty($scriptDir)) { $scriptDir = (Get-Location).Path }
$sourcePath = Join-Path $scriptDir $script:SourceName
$targetExe = Join-Path $InstallDir $script:ExeName
$soundsDir = Join-Path $InstallDir 'sounds'

try {
    if ($Uninstall) {
        Invoke-Uninstall
        exit 0
    }

    if ($TestAll) {
        Invoke-TestAll
        exit 0
    }

    if ($configMode) {
        Invoke-ConfigMode
        exit 0
    }

    if (-not (Test-Path -LiteralPath $sourcePath)) {
        throw ('Source file not found: ' + $sourcePath)
    }

    $cscPath = Find-Csc
    if ($null -eq $cscPath) {
        throw 'csc.exe (.NET Framework 4.x) was not found. Enable ".NET Framework 4.x" in Windows Features and retry.'
    }

    Write-Step 'Stopping any running CaihongSoundFX instance...'
    Stop-SoundFXProcess

    Invoke-Compile -Csc $cscPath -Source $sourcePath -OutputExe $targetExe

    Write-Step 'Generating apple-v2 sound effects (old pack WAVs refreshed unless custom.flag present)...'
    $genArgs = '--generate-sounds --sounds-dir "' + $soundsDir + '"'
    $pGen = Start-Process -FilePath $targetExe -ArgumentList $genArgs -NoNewWindow -Wait -PassThru
    if ($null -eq $pGen -or $pGen.ExitCode -ne 0) {
        $genCode = -1
        if ($null -ne $pGen) { $genCode = $pGen.ExitCode }
        throw ('Sound generation failed with exit code ' + $genCode + '.')
    }
    $packFile = Join-Path $soundsDir '.pack_version'
    $packVer = 'unknown'
    if (Test-Path -LiteralPath $packFile) {
        $packLine = Get-Content -LiteralPath $packFile -TotalCount 1
        if ($null -ne $packLine) { $packVer = ([string]$packLine).Trim() }
    }
    Write-Step ('Sound pack version: ' + $packVer + ' (48 kHz / 16-bit / stereo PCM, Apple iOS/iPadOS/macOS palette)')

    Initialize-SoundFXRegistry
    $st = Get-SoundFXRegistryState
    Write-Step ('Config HKCU\' + $script:ConfigRegPath + ': Enabled=' + $st['Enabled'] + ' VolumePercent=' + $st['VolumePercent'])

    Register-AutostartTask -ExePath $targetExe -SoundsDir $soundsDir

    if ($NoLaunch) {
        Write-Step 'Skipping immediate launch (-NoLaunch).'
    }
    else {
        $current = [Security.Principal.WindowsIdentity]::GetCurrent().Name
        if ($current -match 'SYSTEM$') {
            Write-Step 'Running under SYSTEM; launching interactive Session 1 daemon via Scheduled Task...'
            Start-ScheduledTask -TaskName $script:TaskName
        }
        else {
            Write-Step 'Launching CaihongSoundFX daemon...'
            $launchArgs = '--sounds-dir "' + $soundsDir + '"'
            Start-Process -FilePath $targetExe -ArgumentList $launchArgs | Out-Null
        }
    }

    Write-Step 'Installation complete. Try: InstallSoundFX.ps1 -TestAll'
    exit 0
}
catch {
    Write-Host ('[CaihongSoundFX] ERROR: ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
