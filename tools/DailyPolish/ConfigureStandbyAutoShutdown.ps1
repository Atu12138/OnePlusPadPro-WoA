<#
.SYNOPSIS
    Configure battery-only Modern Standby automatic clean shutdown guard
    for OnePlus Pad Pro (OPD2404 / SM8650) Windows 11 ARM64.

.DESCRIPTION
    Without Qualcomm proprietary PEP0 (QCOM0C17), SM8650 community WoA tablets
    cannot enter hardware AOSS/DRIPS during Modern Standby, so leaving the
    tablet unplugged overnight in standby can drain the battery before morning.

    This script installs a zero-idle-CPU Windows Scheduled Task triggered on
    Kernel-Power Event ID 506 (Entering Modern Standby). While running on
    battery (never on AC), if the tablet stays continuously in Modern Standby
    for TimeoutMinutes (default 45 min), it flushes NTFS (Write-VolumeCache)
    and performs a clean shutdown so overnight drain stays <1%.

.PARAMETER TimeoutMinutes
    Minutes of continuous battery-only Modern Standby before clean shutdown
    (default 45, valid range 15..720).

.PARAMETER Disable
    Disable and remove the scheduled task and registry policy.
#>
[CmdletBinding()]
param(
    [ValidateRange(15, 720)]
    [int]$TimeoutMinutes = 45,
    [switch]$Disable
)

$ErrorActionPreference = 'Stop'
$taskName = 'CaihongStandbyAutoShutdown'
$regPath  = 'HKLM:\SOFTWARE\WinCaihong\StandbyAutoShutdown'
$installDir = 'C:\WinCaihong'
$workerPath = Join-Path $installDir 'CaihongStandbyAutoShutdown.ps1'

if ($Disable) {
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
    if (Test-Path $regPath) {
        Set-ItemProperty -Path $regPath -Name Enabled -Type DWord -Value 0 -ErrorAction SilentlyContinue
    }
    Write-Output "Standby auto-shutdown guard DISABLED."
    exit 0
}

New-Item -ItemType Directory -Force -Path $installDir | Out-Null
New-Item -Path $regPath -Force | Out-Null
Set-ItemProperty -Path $regPath -Name Enabled -Type DWord -Value 1
Set-ItemProperty -Path $regPath -Name TimeoutMinutes -Type DWord -Value $TimeoutMinutes

$workerScript = @'
$ErrorActionPreference = 'SilentlyContinue'
$logPath = 'C:\Users\Public\standby_autoshutdown.log'
$regPath = 'HKLM:\SOFTWARE\WinCaihong\StandbyAutoShutdown'

function Write-GuardLog([string]$msg) {
    try {
        if ((Test-Path $logPath) -and ((Get-Item $logPath).Length -gt 32768)) {
            Remove-Item $logPath -Force -ErrorAction SilentlyContinue
        }
        Add-Content -Path $logPath -Value ("{0} {1}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $msg) -Encoding UTF8
    } catch {}
}

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class GuardPower {
    [StructLayout(LayoutKind.Sequential)]
    public struct SYSTEM_POWER_STATUS {
        public byte ACLineStatus;
        public byte BatteryFlag;
        public byte BatteryLifePercent;
        public byte SystemStatusFlag;
        public int BatteryLifeTime;
        public int BatteryFullLifeTime;
    }
    [DllImport("kernel32.dll")]
    public static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS sps);
    public static int GetAcStatus() {
        SYSTEM_POWER_STATUS s;
        if (!GetSystemPowerStatus(out s)) return -1;
        return (int)s.ACLineStatus;
    }
}
"@

function Test-InModernStandby {
    $ev = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Power'; Id=@(506,507)} -MaxEvents 1 -ErrorAction SilentlyContinue
    if (-not $ev) { return $false }
    return ($ev.Id -eq 506)
}

$cfg = Get-ItemProperty -Path $regPath -ErrorAction SilentlyContinue
if (-not $cfg -or [int]$cfg.Enabled -ne 1) {
    exit 0
}
$timeoutMin = [int]$cfg.TimeoutMinutes
if ($timeoutMin -lt 15) { $timeoutMin = 45 }

if ([GuardPower]::GetAcStatus() -eq 1) {
    Write-GuardLog "Standby entered on AC power -> skip auto-shutdown"
    exit 0
}

$enterUtc = [DateTime]::UtcNow
Write-GuardLog ("Standby guard armed (battery, timeout={0} min)" -f $timeoutMin)

while ($true) {
    Start-Sleep -Seconds 60

    $cfg = Get-ItemProperty -Path $regPath -ErrorAction SilentlyContinue
    if (-not $cfg -or [int]$cfg.Enabled -ne 1) {
        Write-GuardLog "Disabled via registry -> cancel"
        exit 0
    }
    if ([GuardPower]::GetAcStatus() -eq 1) {
        Write-GuardLog "AC charger connected -> cancel"
        exit 0
    }
    if (-not (Test-InModernStandby)) {
        # Give a brief 12s grace window in case of transient Austerity 507->506 bounce
        Start-Sleep -Seconds 12
        if (-not (Test-InModernStandby)) {
            Write-GuardLog "System exited Modern Standby -> cancel"
            exit 0
        }
    }

    $elapsedMin = ([DateTime]::UtcNow - $enterUtc).TotalMinutes
    if ($elapsedMin -ge $timeoutMin) {
        Write-GuardLog ("Battery standby reached {0:F1} min (>= {1} min) -> flushing NTFS and shutting down cleanly" -f $elapsedMin, $timeoutMin)
        try { Write-VolumeCache -DriveLetter C } catch {}
        Start-Sleep -Milliseconds 500
        & shutdown.exe /s /t 0 /f /d p:0:0
        exit 0
    }
}
'@

Set-Content -Path $workerPath -Value $workerScript -Encoding UTF8

# Build Event-Triggered Task XML (Kernel-Power Event ID 506 -> Entering Modern Standby)
$taskXml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.4" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>OnePlus Pad Pro WoA: cleanly flush NTFS and shut down after prolonged battery-only Modern Standby</Description>
  </RegistrationInfo>
  <Triggers>
    <EventTrigger>
      <Enabled>true</Enabled>
      <Subscription>&lt;QueryList&gt;&lt;Query Id="0" Path="System"&gt;&lt;Select Path="System"&gt;*[System[Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=506]]&lt;/Select&gt;&lt;/Query&gt;&lt;/QueryList&gt;</Subscription>
    </EventTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>S-1-5-18</UserId>
      <RunLevel>HighestAvailable</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <AllowHardTerminate>true</AllowHardTerminate>
    <StartWhenAvailable>false</StartWhenAvailable>
    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>
    <IdleSettings>
      <StopOnIdleEnd>false</StopOnIdleEnd>
      <RestartOnIdle>false</RestartOnIdle>
    </IdleSettings>
    <AllowStartOnDemand>true</AllowStartOnDemand>
    <Enabled>true</Enabled>
    <Hidden>true</Hidden>
    <RunOnlyIfIdle>false</RunOnlyIfIdle>
    <WakeToRun>false</WakeToRun>
    <ExecutionTimeLimit>PT12H</ExecutionTimeLimit>
    <Priority>7</Priority>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>powershell.exe</Command>
      <Arguments>-NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File "$workerPath"</Arguments>
    </Exec>
  </Actions>
</Task>
"@

Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
Register-ScheduledTask -TaskName $taskName -Xml $taskXml -Force | Out-Null
Write-Output ("Standby auto-shutdown guard ENABLED: Task={0} TimeoutMinutes={1}" -f $taskName, $TimeoutMinutes)
