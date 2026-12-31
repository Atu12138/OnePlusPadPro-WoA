<#
.SYNOPSIS
    Read-only live verification helper for Type-C DP Alt-Mode, Camera (QcomCamera v5.1.0.0) and
    Bluetooth HFP / Audio (QcomBt7850 v2.2.5.1 + CaihongAudio v1.2.8.0) on OnePlus Pad Pro (OPD2404).

.DESCRIPTION
    Non-destructive / read-only diagnostics. This script NEVER writes registry values, NEVER
    restarts or reconfigures services or drivers, NEVER launches apps and NEVER runs pnputil.
    Log files are opened with FileShare.ReadWrite | FileShare.Delete so running drivers are not
    disturbed.

    Sections:
      A. Type-C DP Alt-Mode (-TestDp)
         - QcomUsb PnP status / driver version / Enum registry instance values
         - QcomUsb orientation telemetry from C:\Users\Public\winsheng_usb.log (ORI=, 4LN=, dpaux=,
           aux_ok=, aux_ori=, dpnocb=, PHY mode=)
         - Adreno750 Target 1 DP log lines from C:\Users\Public\adreno750.log (LINK TRAINED,
           LINK TRAIN FAILED, DPU10 CTL1 LIVE/disabled, DxgkCbIndicateChildStatus(target=1),
           CommitVidPn tgt1=, dp: audio enabled)
         - Active displays via Win32 EnumDisplayDevices / EnumDisplaySettings
         - MMDevices Render endpoints for DP / HDMI audio

      B. Camera (-TestCamera)
         - QcomCamera PnP status / driver version (expected 5.1.0.0) / FrameServer service state
         - C:\Users\Public\caihong_cam_stream.log (or caihong_cam.log / qcomcamera.log / winsheng_cam.log)
           AE/AWB stats: [CAM_AE_AWB] lines (y=, ema=, rgb=, exp=, gx64=, wb=)
         - DirectShow VideoInputDeviceCategory + WinRT MediaCapture / Ks capture interface
           enumeration + PnP Camera/Image devices + saved preview frame files

      C. Bluetooth HFP / Audio (-TestBluetooth)
         - QcomBt7850 PnP status / driver version (expected 2.2.5.1) + winsheng_bt.log summary
         - HFP / Hands-Free audio endpoint enumeration (Render and Capture, BTHHFENUM / Hands-Free)
         - CaihongAudio PnP / driver version (expected 1.2.8.0), SwapLR / EqPreset parameters,
           6-speaker render endpoint (2 ch @ 48000 Hz / 16-bit to 6x AW88261 via 8-slot TDM),
           [AMP] AW88261 probe mask and caihong_audio.log status

.PARAMETER CheckOnly
    Run all read-only sections (this is also the default when no -Test* switch is given).

.PARAMETER TestCamera
    Run the Camera section only.

.PARAMETER TestBluetooth
    Run the Bluetooth HFP / Audio section only.

.PARAMETER TestDp
    Run the Type-C DP Alt-Mode section only.

.PARAMETER AdrenoLogPath
    Adreno750 driver log path (default C:\Users\Public\adreno750.log).

.PARAMETER UsbLogPath
    QcomUsb driver log path (default C:\Users\Public\winsheng_usb.log).

.PARAMETER CameraLogPath
    Primary QcomCamera stream log path (default C:\Users\Public\caihong_cam_stream.log).

.PARAMETER BtLogPath
    QcomBt7850 driver log path (default C:\Users\Public\winsheng_bt.log).

.PARAMETER AudioLogPath
    CaihongAudio driver log path (default C:\Users\Public\caihong_audio.log).

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyDpAndComms.ps1 -CheckOnly

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyDpAndComms.ps1 -TestDp

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyDpAndComms.ps1 -TestCamera -TestBluetooth
#>
[CmdletBinding()]
param(
    [switch]$CheckOnly,
    [switch]$TestCamera,
    [switch]$TestBluetooth,
    [switch]$TestDp,
    [string]$AdrenoLogPath = 'C:\Users\Public\adreno750.log',
    [string]$UsbLogPath = 'C:\Users\Public\winsheng_usb.log',
    [string]$CameraLogPath = 'C:\Users\Public\caihong_cam_stream.log',
    [string]$BtLogPath = 'C:\Users\Public\winsheng_bt.log',
    [string]$AudioLogPath = 'C:\Users\Public\caihong_audio.log'
)

$ErrorActionPreference = 'Continue'
$script:ScriptVersion = '1.0.0'
$script:Counts = @{ OK = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }
$script:RunAll = ([bool]$CheckOnly) -or ((-not $TestCamera) -and (-not $TestBluetooth) -and (-not $TestDp))
$script:RunDp = $script:RunAll -or [bool]$TestDp
$script:RunCamera = $script:RunAll -or [bool]$TestCamera
$script:RunBluetooth = $script:RunAll -or [bool]$TestBluetooth

$script:ExpectedQcomUsbVersion = '2.6.3.0'
$script:ExpectedCameraVersion = '5.1.0.0'
$script:ExpectedBtVersion = '2.2.5.1'
$script:ExpectedAudioVersion = '1.2.8.0'

$script:AeLumaMin = 85
$script:AeLumaMax = 160
$script:AwbGainMinX64 = 42
$script:AwbGainMaxX64 = 118
$script:ExpectedSpeakerChannels = 2
$script:ExpectedSpeakerRate = 48000
$script:ExpectedSpeakerBits = 16
$script:ExpectedAmpMask = 0x3F
$script:EqNames = @('Balanced', 'Voice', 'Media', 'Night')

$script:AudioParamsKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\CaihongAudio\Parameters'
$script:MmAudioBase = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio'
$script:DshVideoInputCategory = '{860bb310-5d01-11d0-bd3b-00a0c911ce86}'
$script:KsCategoryVideoCamera = '{e5323777-f976-4f5b-9b55-b94699c46e44}'
$script:KsCategoryCapture = '{65e8773d-8f56-11d0-a3b9-00a0c9223196}'

$script:FriendlyNameProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},14'
$script:DeviceDescProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},2'
$script:InterfaceNameProp = '{b3f8fa53-0004-438e-9003-51a46e139bfc},6'
$script:DeviceFormatProp = '{f19f064d-082c-4e27-bc73-6882a1bb8e4c},0'
$script:OemFormatProp = '{e4870e26-3cc5-4cd2-ba46-ca0a9a70ed04},3'

$script:DisplayProbeSource = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

namespace CaihongCommsVerify {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DISPLAY_DEVICE {
        public int cb;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceString;
        public int StateFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceID;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceKey;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DEVMODE {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public short dmSpecVersion;
        public short dmDriverVersion;
        public short dmSize;
        public short dmDriverExtra;
        public int dmFields;
        public int dmPositionX;
        public int dmPositionY;
        public int dmDisplayOrientation;
        public int dmDisplayFixedOutput;
        public short dmColor;
        public short dmDuplex;
        public short dmYResolution;
        public short dmTTOption;
        public short dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel;
        public int dmPelsWidth;
        public int dmPelsHeight;
        public int dmDisplayFlags;
        public int dmDisplayFrequency;
        public int dmICMMethod;
        public int dmICMIntent;
        public int dmMediaType;
        public int dmDitherType;
        public int dmReserved1;
        public int dmReserved2;
        public int dmPanningWidth;
        public int dmPanningHeight;
    }

    public static class DisplayProbe {
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool EnumDisplayDevices(string lpDevice, uint iDevNum, ref DISPLAY_DEVICE lpDisplayDevice, uint dwFlags);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool EnumDisplaySettings(string deviceName, int modeNum, ref DEVMODE devMode);

        public static string[] GetDisplays() {
            List<string> lines = new List<string>();
            uint i = 0;
            while (true) {
                DISPLAY_DEVICE dd = new DISPLAY_DEVICE();
                dd.cb = Marshal.SizeOf(typeof(DISPLAY_DEVICE));
                if (!EnumDisplayDevices(null, i, ref dd, 0)) {
                    break;
                }
                string mode = "-";
                DEVMODE dm = new DEVMODE();
                dm.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
                if (EnumDisplaySettings(dd.DeviceName, -1, ref dm)) {
                    mode = dm.dmPelsWidth + "x" + dm.dmPelsHeight + "@" + dm.dmDisplayFrequency + "Hz/" + dm.dmBitsPerPel + "bpp";
                }
                lines.Add("ADAPTER|" + dd.DeviceName + "|" + dd.DeviceString + "|" + dd.StateFlags + "|" + dd.DeviceID + "|" + dd.DeviceKey + "|" + mode);
                uint m = 0;
                while (true) {
                    DISPLAY_DEVICE mon = new DISPLAY_DEVICE();
                    mon.cb = Marshal.SizeOf(typeof(DISPLAY_DEVICE));
                    if (!EnumDisplayDevices(dd.DeviceName, m, ref mon, 0)) {
                        break;
                    }
                    lines.Add("MONITOR|" + dd.DeviceName + "|" + mon.DeviceName + "|" + mon.DeviceString + "|" + mon.StateFlags + "|" + mon.DeviceID + "|" + mon.DeviceKey);
                    m++;
                }
                i++;
            }
            return lines.ToArray();
        }
    }
}
'@

function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('==== ' + $Title + ' ====')
}

function Add-Result {
    param(
        [ValidateSet('OK', 'WARN', 'FAIL', 'INFO', 'SKIP')]
        [string]$Level,
        [string]$Message
    )
    if ($script:Counts.ContainsKey($Level)) {
        $script:Counts[$Level] = [int]$script:Counts[$Level] + 1
    }
    Write-Host ('[' + $Level + '] ' + $Message)
}

function Read-LogText {
    param(
        [string]$Path,
        [int]$MaxBytes = 262144
    )
    if ([string]::IsNullOrEmpty($Path)) { return $null }
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $fs = $null
    $sr = $null
    try {
        $share = [System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete
        $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, $share)
        $len = $fs.Length
        if ($len -gt [int64]$MaxBytes) {
            [void]$fs.Seek(($len - [int64]$MaxBytes), [System.IO.SeekOrigin]::Begin)
        }
        $sr = New-Object -TypeName System.IO.StreamReader -ArgumentList @($fs, [System.Text.Encoding]::UTF8, $true)
        return $sr.ReadToEnd()
    } catch {
        return $null
    } finally {
        if ($null -ne $sr) { $sr.Dispose() }
        if ($null -ne $fs) { $fs.Dispose() }
    }
}

function Get-LogLines {
    param([string]$Text)
    if ([string]::IsNullOrEmpty($Text)) { return @() }
    return @($Text -split '\r?\n')
}

function Get-LastLineMatching {
    param(
        [string[]]$Lines,
        [string]$Pattern
    )
    $found = $null
    foreach ($ln in @($Lines)) {
        if ([string]$ln -match $Pattern) { $found = [string]$ln }
    }
    return $found
}

function Get-LinesMatching {
    param(
        [string[]]$Lines,
        [string]$Pattern
    )
    $hits = New-Object System.Collections.ArrayList
    foreach ($ln in @($Lines)) {
        if ([string]$ln -match $Pattern) { [void]$hits.Add([string]$ln) }
    }
    return @($hits)
}

function Get-LastMatchIndex {
    param(
        [string[]]$Lines,
        [string]$Pattern
    )
    $idx = -1
    for ($i = 0; $i -lt $Lines.Count; $i++) {
        if ([string]$Lines[$i] -match $Pattern) { $idx = $i }
    }
    return $idx
}

function Get-RegexIntValue {
    param(
        [string]$Text,
        [string]$Pattern
    )
    if ([string]::IsNullOrEmpty($Text)) { return $null }
    $m = [regex]::Match($Text, $Pattern, [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $m.Success) { return $null }
    if ($m.Groups.Count -gt 1) {
        try { return [Convert]::ToInt32($m.Groups[1].Value, 10) } catch { return $null }
    }
    return $null
}

function Get-RegexHexValue {
    param(
        [string]$Text,
        [string]$Pattern
    )
    if ([string]::IsNullOrEmpty($Text)) { return $null }
    $m = [regex]::Match($Text, $Pattern, [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $m.Success) { return $null }
    if ($m.Groups.Count -gt 1) {
        try { return [Convert]::ToInt32($m.Groups[1].Value, 16) } catch { return $null }
    }
    return $null
}

function Get-RegexTextValue {
    param(
        [string]$Text,
        [string]$Pattern
    )
    if ([string]::IsNullOrEmpty($Text)) { return '' }
    $m = [regex]::Match($Text, $Pattern, [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $m.Success) { return '' }
    if ($m.Groups.Count -gt 1) { return [string]$m.Groups[1].Value }
    return [string]$m.Value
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

function Write-ServiceStateInfo {
    param(
        [string]$Label,
        [string]$Name
    )
    $st = Get-ServiceStateSummary -Name $Name
    if ($null -eq $st) {
        Add-Result 'INFO' ($Label + ' service ' + $Name + ': not found')
    } else {
        Add-Result 'INFO' ($Label + ' service ' + $Name + ': State=' + [string]$st.State + ' StartMode=' + [string]$st.StartMode)
    }
}

function Get-PnpDeviceRows {
    param(
        [string[]]$ServiceNames,
        [string[]]$InstancePatterns,
        [string[]]$ClassNames
    )
    $rows = New-Object System.Collections.ArrayList
    try {
        $all = @(Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop)
    } catch {
        return @($rows)
    }
    foreach ($d in $all) {
        $match = $false
        $svc = [string]$d.Service
        $cls = [string]$d.PNPClass
        $id = [string]$d.PNPDeviceID
        foreach ($s in @($ServiceNames)) {
            if ($svc -ieq $s) { $match = $true; break }
        }
        if (-not $match) {
            foreach ($c in @($ClassNames)) {
                if ($cls -ieq $c) { $match = $true; break }
            }
        }
        if (-not $match) {
            foreach ($p in @($InstancePatterns)) {
                if ($id -like $p) { $match = $true; break }
            }
        }
        if ($match) {
            [void]$rows.Add([PSCustomObject]@{
                Name = [string]$d.Name
                PNPDeviceID = $id
                Service = $svc
                PNPClass = $cls
                Status = [string]$d.Status
                ConfigManagerErrorCode = $d.ConfigManagerErrorCode
                DriverVersion = ''
                InfName = ''
            })
        }
    }
    try {
        $signedAll = @(Get-CimInstance -ClassName Win32_PnPSignedDriver -ErrorAction Stop)
        foreach ($r in $rows) {
            foreach ($sd in $signedAll) {
                if ([string]$sd.DeviceID -eq [string]$r.PNPDeviceID) {
                    $r.DriverVersion = [string]$sd.DriverVersion
                    $r.InfName = [string]$sd.InfName
                    break
                }
            }
        }
    } catch {
    }
    return @($rows)
}

function Get-VersionParts {
    param([string]$VersionText)
    $m = [regex]::Match([string]$VersionText, '(\d+)\.(\d+)\.(\d+)\.(\d+)')
    if ($m.Success) {
        return @([int]$m.Groups[1].Value, [int]$m.Groups[2].Value, [int]$m.Groups[3].Value, [int]$m.Groups[4].Value)
    }
    return @()
}

function Test-VersionAtLeast {
    param(
        [string]$Actual,
        [string]$Expected
    )
    $a = @(Get-VersionParts -VersionText $Actual)
    $e = @(Get-VersionParts -VersionText $Expected)
    if (($a.Count -lt 4) -or ($e.Count -lt 4)) { return $false }
    for ($i = 0; $i -lt 4; $i++) {
        if ([int]$a[$i] -gt [int]$e[$i]) { return $true }
        if ([int]$a[$i] -lt [int]$e[$i]) { return $false }
    }
    return $true
}

function Invoke-PnpAudit {
    param(
        [string]$Label,
        [string[]]$ServiceNames,
        [string[]]$InstancePatterns,
        [string[]]$ClassNames,
        [string]$ExpectedVersion = '',
        [string]$DriverFilePath = ''
    )
    $rows = @(Get-PnpDeviceRows -ServiceNames $ServiceNames -InstancePatterns $InstancePatterns -ClassNames $ClassNames)
    if ($rows.Count -eq 0) {
        Add-Result 'WARN' ($Label + ': PnP device not found. Services=[' + (@($ServiceNames) -join ', ') + '] Patterns=[' + (@($InstancePatterns) -join ', ') + '] Classes=[' + (@($ClassNames) -join ', ') + ']')
        return @()
    }
    foreach ($r in $rows) {
        $statusOk = ([string]$r.Status -eq 'OK')
        $lvl = 'OK'
        if (-not $statusOk) { $lvl = 'FAIL' }
        $verTxt = [string]$r.DriverVersion
        if ($verTxt -eq '') { $verTxt = 'unknown' }
        $line = ($Label + ' PnP: ' + [string]$r.Name + ' | ' + [string]$r.PNPDeviceID + ' | Class=' + [string]$r.PNPClass + ' | Service=' + [string]$r.Service + ' | Status=' + [string]$r.Status + ' | Problem=' + [string]$r.ConfigManagerErrorCode + ' | DriverVersion=' + $verTxt + ' | Inf=' + [string]$r.InfName)
        Add-Result $lvl $line
        if ($statusOk -and ($ExpectedVersion -ne '')) {
            if ([string]$r.DriverVersion -eq '') {
                Add-Result 'WARN' ($Label + ' driver version unknown (expected ' + $ExpectedVersion + ')')
            } elseif (Test-VersionAtLeast -Actual ([string]$r.DriverVersion) -Expected $ExpectedVersion) {
                if ([string]$r.DriverVersion -eq $ExpectedVersion) {
                    Add-Result 'OK' ($Label + ' driver version ' + [string]$r.DriverVersion + ' matches expected ' + $ExpectedVersion)
                } else {
                    Add-Result 'OK' ($Label + ' driver version ' + [string]$r.DriverVersion + ' >= expected ' + $ExpectedVersion + ' (newer)')
                }
            } else {
                Add-Result 'WARN' ($Label + ' driver version ' + [string]$r.DriverVersion + ' is older than expected ' + $ExpectedVersion)
            }
        }
    }
    if ($DriverFilePath -ne '') {
        if (Test-Path -LiteralPath $DriverFilePath) {
            try {
                $fi = Get-Item -LiteralPath $DriverFilePath -ErrorAction Stop
                $fv = [string]$fi.VersionInfo.FileVersion
                $msg = ($Label + ' driver file ' + $DriverFilePath + ': FileVersion=' + $fv + ' | Size=' + [string]$fi.Length + ' B | Modified=' + $fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))
                if (($ExpectedVersion -ne '') -and (-not (Test-VersionAtLeast -Actual $fv -Expected $ExpectedVersion))) {
                    Add-Result 'WARN' ($msg + ' (older than expected ' + $ExpectedVersion + ')')
                } else {
                    Add-Result 'INFO' $msg
                }
            } catch {
            }
        }
    }
    return @($rows)
}

function ConvertFrom-AudioFormatBlob {
    param(
        [byte[]]$Bytes,
        [string]$Source
    )
    if ($null -eq $Bytes -or $Bytes.Length -lt 16) { return $null }
    $maxOff = [Math]::Min(96, $Bytes.Length - 16)
    $candidates = New-Object System.Collections.ArrayList
    [void]$candidates.Add(0)
    [void]$candidates.Add(8)
    for ($off = 0; $off -le $maxOff; $off += 2) {
        if ($off -ne 0 -and $off -ne 8) { [void]$candidates.Add($off) }
    }
    foreach ($off in @($candidates)) {
        if ($off -lt 0 -or ($off + 16) -gt $Bytes.Length) { continue }
        $tag = [BitConverter]::ToUInt16($Bytes, $off)
        if ($tag -ne 0xFFFE -and $tag -ne 1 -and $tag -ne 3) { continue }
        $ch = [BitConverter]::ToUInt16($Bytes, $off + 2)
        $rate = [BitConverter]::ToUInt32($Bytes, $off + 4)
        $bits = [BitConverter]::ToUInt16($Bytes, $off + 14)
        if ($ch -lt 1 -or $ch -gt 16) { continue }
        if ($rate -lt 8000 -or $rate -gt 384000) { continue }
        if ($bits -lt 8 -or $bits -gt 64) { continue }
        $mask = [uint32]0
        if ($tag -eq 0xFFFE -and ($off + 24) -le $Bytes.Length) {
            $mask = [BitConverter]::ToUInt32($Bytes, $off + 20)
        }
        return [PSCustomObject]@{ Channels = [int]$ch; Rate = [int]$rate; Bits = [int]$bits; Mask = [uint32]$mask; Source = $Source }
    }
    return $null
}

function Format-AudioFormatText {
    param($Format)
    if ($null -eq $Format) { return 'Format=unknown' }
    $s = ('{0} ch @ {1} Hz / {2}-bit' -f [int]$Format.Channels, [int]$Format.Rate, [int]$Format.Bits)
    if ([uint32]$Format.Mask -ne 0) { $s = $s + (' (mask=0x{0:X})' -f [uint32]$Format.Mask) }
    $s = $s + (' [' + [string]$Format.Source + ']')
    return $s
}

function Get-EndpointStateText {
    param([int]$State)
    if ($State -eq 1) { return 'Active' }
    if ($State -eq 2) { return 'Disabled' }
    if ($State -eq 4) { return 'NotPresent' }
    if ($State -eq 8) { return 'Unplugged' }
    return ('Unknown(' + [string]$State + ')')
}

function Get-MmAudioEndpoints {
    param([ValidateSet('Render', 'Capture')][string]$Flow)
    $items = New-Object System.Collections.ArrayList
    $base = $script:MmAudioBase + '\' + $Flow
    if (-not (Test-Path -LiteralPath $base)) { return @($items) }
    foreach ($k in @(Get-ChildItem -LiteralPath $base -ErrorAction SilentlyContinue)) {
        $guid = [string]$k.PSChildName
        $epPath = Join-Path $base $guid
        $stateVal = -1
        try {
            $epKey = Get-Item -LiteralPath $epPath -ErrorAction Stop
            $sv = $epKey.GetValue('DeviceState')
            if ($null -ne $sv) { $stateVal = [int]$sv }
        } catch {
        }
        $friendly = ''
        $desc = ''
        $iface = ''
        $blob = $null
        $propsPath = Join-Path $epPath 'Properties'
        if (Test-Path -LiteralPath $propsPath) {
            try {
                $pk = Get-Item -LiteralPath $propsPath -ErrorAction Stop
                $v = $pk.GetValue($script:FriendlyNameProp)
                if ($null -ne $v) { $friendly = [string]$v }
                $v = $pk.GetValue($script:DeviceDescProp)
                if ($null -ne $v) { $desc = [string]$v }
                $v = $pk.GetValue($script:InterfaceNameProp)
                if ($null -ne $v) { $iface = [string]$v }
                $b = $pk.GetValue($script:DeviceFormatProp)
                if ($null -ne $b -and ($b -is [byte[]])) { $blob = [byte[]]$b }
                if ($null -eq $blob) {
                    $b2 = $pk.GetValue($script:OemFormatProp)
                    if ($null -ne $b2 -and ($b2 -is [byte[]])) { $blob = [byte[]]$b2 }
                }
            } catch {
            }
        }
        $epId = '{0.0.0.00000000}.' + $guid
        if ($Flow -eq 'Capture') { $epId = '{0.0.1.00000000}.' + $guid }
        $parentId = ''
        $swdPath = 'HKLM:\SYSTEM\CurrentControlSet\Enum\SWD\MMDEVAPI\' + $epId
        if (Test-Path -LiteralPath $swdPath) {
            try {
                $pk2 = Get-Item -LiteralPath $swdPath -ErrorAction Stop
                $pv = $pk2.GetValue('ParentId')
                if ($null -ne $pv) { $parentId = [string]$pv }
            } catch {
            }
        }
        $name = $friendly
        if ([string]::IsNullOrEmpty($name)) { $name = $desc }
        if ([string]::IsNullOrEmpty($name)) { $name = $iface }
        if ([string]::IsNullOrEmpty($name)) { $name = $guid }
        $fmt = ConvertFrom-AudioFormatBlob -Bytes $blob -Source 'Registry'
        [void]$items.Add([PSCustomObject]@{
            Flow = $Flow
            Guid = $guid
            EndpointId = $epId
            Name = $name
            Friendly = $friendly
            Desc = $desc
            Interface = $iface
            ParentId = $parentId
            State = $stateVal
            Format = $fmt
            JoinedText = ($friendly + ' | ' + $desc + ' | ' + $iface + ' | ' + $parentId)
        })
    }
    return @($items)
}

function Get-RegistryDwordOrDefault {
    param(
        [string]$Path,
        [string]$Name,
        [int]$DefaultValue
    )
    $res = [PSCustomObject]@{ Exists = $false; Value = $DefaultValue }
    if (-not (Test-Path -LiteralPath $Path)) { return $res }
    try {
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        foreach ($n in @($key.GetValueNames())) {
            if ([string]$n -ieq $Name) {
                $res.Exists = $true
                try { $res.Value = [int]$key.GetValue($Name) } catch { }
                break
            }
        }
    } catch {
    }
    return $res
}

function Get-DisplayProbeRows {
    $rows = New-Object System.Collections.ArrayList
    try {
        if (-not ('CaihongCommsVerify.DisplayProbe' -as [type])) {
            Add-Type -TypeDefinition $script:DisplayProbeSource -Language CSharp -ErrorAction Stop
        }
        foreach ($ln in @([CaihongCommsVerify.DisplayProbe]::GetDisplays())) {
            $parts = ([string]$ln) -split '\|'
            if ($parts.Count -lt 2) { continue }
            if ($parts[0] -eq 'ADAPTER' -and $parts.Count -ge 7) {
                [void]$rows.Add([PSCustomObject]@{ Kind = 'ADAPTER'; Adapter = [string]$parts[1]; Device = [string]$parts[1]; Name = [string]$parts[2]; Flags = [int]$parts[3]; DeviceId = [string]$parts[4]; DeviceKey = [string]$parts[5]; Mode = [string]$parts[6] })
            } elseif ($parts[0] -eq 'MONITOR' -and $parts.Count -ge 7) {
                [void]$rows.Add([PSCustomObject]@{ Kind = 'MONITOR'; Adapter = [string]$parts[1]; Device = [string]$parts[2]; Name = [string]$parts[3]; Flags = [int]$parts[4]; DeviceId = [string]$parts[5]; DeviceKey = [string]$parts[6]; Mode = '' })
            }
        }
    } catch {
        Add-Result 'WARN' ('EnumDisplayDevices probe failed: ' + $_.Exception.Message)
    }
    return @($rows)
}

function Get-DeviceClassInstanceNames {
    param([string]$ClassGuid)
    $names = New-Object System.Collections.ArrayList
    $keyPath = 'HKLM:\SYSTEM\CurrentControlSet\Control\DeviceClasses\' + $ClassGuid
    if (-not (Test-Path -LiteralPath $keyPath)) { return @($names) }
    foreach ($k in @(Get-ChildItem -LiteralPath $keyPath -ErrorAction SilentlyContinue)) {
        [void]$names.Add(([string]$k.PSChildName).Replace('#', '\'))
    }
    return @($names)
}

function Test-CameraAeAwb {
    param([string]$LogText)
    $lines = @(Get-LogLines -Text $LogText)
    $aeLines = @(Get-LinesMatching -Lines $lines -Pattern '\[CAM_AE_AWB\]')
    if ($aeLines.Count -eq 0) {
        Add-Result 'WARN' 'Camera log has no [CAM_AE_AWB] lines yet (open the Windows Camera app once to generate AE/AWB stats).'
        return
    }
    $last = [string]$aeLines[$aeLines.Count - 1]
    $y = Get-RegexIntValue -Text $last -Pattern 'y=(\d+)'
    $ema = Get-RegexIntValue -Text $last -Pattern 'ema=(\d+)'
    $rgb = Get-RegexTextValue -Text $last -Pattern 'rgb=(\d+/\d+/\d+)'
    $exp = Get-RegexIntValue -Text $last -Pattern 'exp=(\d+)'
    $gx64 = Get-RegexIntValue -Text $last -Pattern 'gx64=(\d+)'
    $wb = Get-RegexTextValue -Text $last -Pattern 'wb=(\d+/\d+)'
    $frame = Get-RegexIntValue -Text $last -Pattern 'frame=(\d+)'
    Add-Result 'INFO' ('Camera [CAM_AE_AWB] lines=' + [string]$aeLines.Count + ' | latest: frame=' + [string]$frame + ' y=' + [string]$y + ' ema=' + [string]$ema + ' rgb=' + $rgb + ' exp=' + [string]$exp + ' gx64=' + [string]$gx64 + ' wb=' + $wb)
    if ($null -ne $y) {
        if (($y -ge [int]$script:AeLumaMin) -and ($y -le [int]$script:AeLumaMax)) {
            Add-Result 'OK' ('Camera AE luma converged: y=' + [string]$y + ' within [' + [string]$script:AeLumaMin + '..' + [string]$script:AeLumaMax + '] (mid-tone target ~120/255).')
        } else {
            Add-Result 'WARN' ('Camera AE luma y=' + [string]$y + ' outside [' + [string]$script:AeLumaMin + '..' + [string]$script:AeLumaMax + '] (mid-tone target ~120/255) - AE may still be settling or scene is very dark/bright.')
        }
    } else {
        Add-Result 'WARN' 'Camera [CAM_AE_AWB] latest line has no parsable y= luma field.'
    }
    $awbOk = $true
    if ($null -eq $gx64) {
        $awbOk = $false
    } elseif (($gx64 -lt [int]$script:AwbGainMinX64) -or ($gx64 -gt [int]$script:AwbGainMaxX64)) {
        $awbOk = $false
    }
    foreach ($p in @($wb -split '/')) {
        if ($p -eq '') { continue }
        $n = 0
        if ([int]::TryParse($p, [ref]$n)) {
            if (($n -lt [int]$script:AwbGainMinX64) -or ($n -gt [int]$script:AwbGainMaxX64)) { $awbOk = $false }
        }
    }
    if ($awbOk) {
        Add-Result 'OK' ('Camera AWB gains within clamped range [' + [string]$script:AwbGainMinX64 + '..' + [string]$script:AwbGainMaxX64 + '] (0.65x..1.85x Q8): gx64=' + [string]$gx64 + ' wb=' + $wb)
    } else {
        Add-Result 'WARN' ('Camera AWB gains outside expected clamped range [' + [string]$script:AwbGainMinX64 + '..' + [string]$script:AwbGainMaxX64 + ']: gx64=' + [string]$gx64 + ' wb=' + $wb)
    }
}

function Invoke-DpAudit {
    Write-Section 'Type-C DP Alt-Mode (QcomUsb v2.6.3.0 + Adreno750 Target 1 + DP audio)'

    $null = @(Invoke-PnpAudit -Label 'QcomUsb' -ServiceNames @('QcomUsb') -InstancePatterns @('ACPI\CAIH0006*', 'ROOT\QcomUsb*') -ClassNames @() -ExpectedVersion $script:ExpectedQcomUsbVersion -DriverFilePath 'C:\Windows\System32\drivers\QcomUsb.sys')
    Write-ServiceStateInfo -Label 'QcomUsb' -Name 'QcomUsb'

    $enumRoot = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\CAIH0006'
    if (Test-Path -LiteralPath $enumRoot) {
        $instKeys = @(Get-ChildItem -LiteralPath $enumRoot -ErrorAction SilentlyContinue)
        if ($instKeys.Count -eq 0) {
            Add-Result 'WARN' ('QcomUsb Enum registry: ' + $enumRoot + ' exists but has no instance subkeys.')
        } else {
            foreach ($inst in $instKeys) {
                $props = Get-ItemProperty -LiteralPath $inst.PSPath -ErrorAction SilentlyContinue
                $svcName = ''
                $drv = ''
                $cfgFlags = ''
                if ($null -ne $props) {
                    if ($null -ne $props.Service) { $svcName = [string]$props.Service }
                    if ($null -ne $props.Driver) { $drv = [string]$props.Driver }
                    if ($null -ne $props.ConfigFlags) { $cfgFlags = [string]$props.ConfigFlags }
                }
                Add-Result 'INFO' ('QcomUsb Enum registry: ' + [string]$inst.PSChildName + ' | Service=' + $svcName + ' | Driver=' + $drv + ' | ConfigFlags=' + $cfgFlags)
                $dpPath = Join-Path $inst.PSPath 'Device Parameters'
                if (Test-Path -LiteralPath $dpPath) {
                    $dpKey = Get-Item -LiteralPath $dpPath -ErrorAction SilentlyContinue
                    if ($null -ne $dpKey) {
                        $valNames = @($dpKey.GetValueNames())
                        if ($valNames.Count -gt 0) {
                            Add-Result 'INFO' ('QcomUsb Device Parameters values: ' + ($valNames -join ', ') + ' (live orientation state comes from winsheng_usb.log ORI= telemetry)')
                        } else {
                            Add-Result 'INFO' 'QcomUsb Device Parameters key present (no custom values); live orientation state comes from winsheng_usb.log ORI= telemetry.'
                        }
                    }
                }
            }
        }
    } else {
        Add-Result 'WARN' ('QcomUsb Enum registry key not found: ' + $enumRoot)
    }

    $usbText = Read-LogText -Path $UsbLogPath -MaxBytes 131072
    if ($null -eq $usbText) {
        Add-Result 'WARN' ('QcomUsb log not found: ' + $UsbLogPath + ' (driver may not have loaded or log rotated).')
    } else {
        $usbLines = @(Get-LogLines -Text $usbText)
        $usbBanner = Get-LastLineMatching -Lines $usbLines -Pattern '=== WinQcomUsb .* v\d'
        if ($null -ne $usbBanner) { Add-Result 'OK' ('QcomUsb log banner: ' + ([string]$usbBanner).Trim()) }
        $stLines = @(Get-LinesMatching -Lines $usbLines -Pattern 'ORI=\d+')
        $stLine = $null
        if ($stLines.Count -gt 0) { $stLine = [string]$stLines[$stLines.Count - 1] }
        if ($null -eq $stLine) {
            Add-Result 'WARN' 'QcomUsb log has no ORI= status line yet (winsheng_usb.log).'
        } else {
            $ori = Get-RegexIntValue -Text $stLine -Pattern 'ORI=(\d+)'
            $flips = Get-RegexIntValue -Text $stLine -Pattern 'FLIPS=(\d+)'
            $fourLn = Get-RegexIntValue -Text $stLine -Pattern '4LN=(\d+)'
            $dpaux = Get-RegexIntValue -Text $stLine -Pattern 'dpaux=(\d+)'
            $auxOk = Get-RegexIntValue -Text $stLine -Pattern 'aux_ok=(\d+)'
            $auxOri = Get-RegexIntValue -Text $stLine -Pattern 'aux_ori=(\d+)'
            $dpDefer = Get-RegexIntValue -Text $stLine -Pattern 'dp_defer=(\d+)'
            $dpNoCb = Get-RegexIntValue -Text $stLine -Pattern 'dpnocb=(\d+)'
            $phyMode = Get-RegexIntValue -Text $stLine -Pattern 'PHY mode=(\d+)'
            Add-Result 'OK' ('QcomUsb orientation/DP telemetry: PHY mode=' + [string]$phyMode + ' ORI=' + [string]$ori + ' FLIPS=' + [string]$flips + ' 4LN=' + [string]$fourLn + ' dpaux=' + [string]$dpaux + ' aux_ok=' + [string]$auxOk + ' aux_ori=' + [string]$auxOri + ' dp_defer=' + [string]$dpDefer + ' dpnocb=' + [string]$dpNoCb)
            if (($null -ne $dpNoCb) -and ($dpNoCb -gt 0)) {
                Add-Result 'WARN' ('QcomUsb DP AltMode callback missing events (dpnocb=' + [string]$dpNoCb + ') - Adreno750 DP AltMode callback may not be registered.')
            }
            if (($null -ne $dpaux) -and ($dpaux -gt 0) -and ($null -ne $auxOk) -and ($auxOk -eq 0)) {
                Add-Result 'WARN' ('QcomUsb DP AUX callbacks attempted (' + [string]$dpaux + ') but none succeeded (aux_ok=0).')
            }
        }
    }

    $adrText = Read-LogText -Path $AdrenoLogPath -MaxBytes 262144
    if ($null -eq $adrText) {
        Add-Result 'WARN' ('Adreno750 log not found: ' + $AdrenoLogPath + ' (Target 1 DP log lines unavailable).')
    } else {
        $adrLines = @(Get-LogLines -Text $adrText)
        $dpLineCount = 0
        foreach ($ln in $adrLines) {
            if ([string]$ln -match '(?i)\bDP\b|Target 1|tgt1=|DPU10 CTL1|LINK TRAIN|ALTMODE|dp: audio') { $dpLineCount++ }
        }
        Add-Result 'INFO' ('Adreno750 log: ' + $AdrenoLogPath + ' | lines=' + [string]$adrLines.Count + ' | DP/Target1-related lines=' + [string]$dpLineCount)

        $trainOkIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'dp: LINK TRAINED'
        $trainFailIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'dp: LINK TRAIN FAILED|dp: train failed'
        if (($trainFailIdx -ge 0) -and ($trainFailIdx -gt $trainOkIdx)) {
            Add-Result 'FAIL' ('Adreno750 Target 1 DP link training FAILED on the latest attempt: ' + ([string]$adrLines[$trainFailIdx]).Trim())
        } elseif ($trainOkIdx -ge 0) {
            Add-Result 'OK' ('Adreno750 Target 1 DP link trained: ' + ([string]$adrLines[$trainOkIdx]).Trim())
        } else {
            Add-Result 'INFO' 'Adreno750 log has no dp: LINK TRAINED / dp: LINK TRAIN FAILED line yet (no USB-C DP sink attached since boot).'
        }

        $childOkIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'DxgkCbIndicateChildStatus\(target=1, connected=1\)'
        $childOffIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'DxgkCbIndicateChildStatus\(target=1, connected=0\)'
        if ($childOkIdx -ge 0 -and $childOkIdx -gt $childOffIdx) {
            Add-Result 'OK' 'Adreno750 Target 1 child status: connected=1 (external DP child present).'
        } elseif ($childOffIdx -ge 0) {
            Add-Result 'INFO' 'Adreno750 Target 1 child status: connected=0 (no external DP attached; plug a USB-C DP monitor to test).'
        } else {
            Add-Result 'INFO' 'Adreno750 log has no DxgkCbIndicateChildStatus(target=1, ...) line yet.'
        }

        $ctl1LiveIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'disp: DPU10 CTL1 .* LIVE \d+x\d+@\d+Hz'
        $ctl1OffIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'disp: DPU10 CTL1 \(DP\) pipeline disabled'
        if (($ctl1LiveIdx -ge 0) -and ($ctl1LiveIdx -gt $ctl1OffIdx)) {
            Add-Result 'OK' ('Adreno750 Target 1 DPU10 CTL1 pipeline LIVE: ' + ([string]$adrLines[$ctl1LiveIdx]).Trim())
        } elseif ($ctl1OffIdx -ge 0) {
            Add-Result 'INFO' ('Adreno750 Target 1 DPU10 CTL1 pipeline currently disabled: ' + ([string]$adrLines[$ctl1OffIdx]).Trim())
        } else {
            Add-Result 'INFO' 'Adreno750 log has no DPU10 CTL1 (DP) LIVE/disabled line yet.'
        }

        $vidpnIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'disp: CommitVidPn src=\d+.*tgt1='
        if ($vidpnIdx -ge 0) {
            $vidpnLine = [string]$adrLines[$vidpnIdx]
            $tgt1Val = Get-RegexIntValue -Text $vidpnLine -Pattern 'tgt1=(\d+)'
            if (($null -ne $tgt1Val) -and ($tgt1Val -eq 1)) {
                Add-Result 'OK' ('Adreno750 CommitVidPn: Target 1 present (tgt1=1): ' + $vidpnLine.Trim())
            } else {
                Add-Result 'INFO' ('Adreno750 CommitVidPn: Target 1 not present (tgt1=0): ' + $vidpnLine.Trim())
            }
        }

        $dpAudioIdx = Get-LastMatchIndex -Lines $adrLines -Pattern 'dp: audio enabled rate=\d+ ch=\d+ bits=\d+'
        if ($dpAudioIdx -ge 0) {
            Add-Result 'OK' ('Adreno750 DP audio engine enabled: ' + ([string]$adrLines[$dpAudioIdx]).Trim())
        } else {
            Add-Result 'INFO' 'Adreno750 log has no dp: audio enabled line yet (DP sink EDID audio capabilities not detected).'
        }

        $t1Lines = @(Get-LinesMatching -Lines $adrLines -Pattern 'DxgkCbIndicateChildStatus\(target=1|DPU10 CTL1|dp: LINK TRAINED|dp: LINK TRAIN FAILED|dp: audio enabled|tgt1=')
        if ($t1Lines.Count -gt 0) {
            $showCount = [Math]::Min(5, $t1Lines.Count)
            $startIdx = $t1Lines.Count - $showCount
            for ($i = $startIdx; $i -lt $t1Lines.Count; $i++) {
                Add-Result 'INFO' ('Adreno750 Target 1 log: ' + ([string]$t1Lines[$i]).Trim())
            }
        } else {
            Add-Result 'INFO' 'Adreno750 log has no Target 1 DP lines in the tail window.'
        }
    }

    Write-Section 'Active Displays (Win32 EnumDisplayDevices)'
    $displays = @(Get-DisplayProbeRows)
    $activeAdapters = New-Object System.Collections.ArrayList
    $activeMonitors = New-Object System.Collections.ArrayList
    foreach ($d in $displays) {
        $attached = (([int]$d.Flags -band 1) -ne 0)
        $primary = (([int]$d.Flags -band 4) -ne 0)
        $flagText = '0x' + ([int]$d.Flags).ToString('X')
        if ($d.Kind -eq 'ADAPTER') {
            $desc = ('Adapter ' + [string]$d.Device + ': ' + [string]$d.Name + ' | Flags=' + $flagText + ' (attached=' + [string]$attached + ', primary=' + [string]$primary + ') | Mode=' + [string]$d.Mode + ' | ID=' + [string]$d.DeviceId)
            if ($attached) {
                [void]$activeAdapters.Add($d)
                Add-Result 'OK' $desc
            } else {
                Add-Result 'INFO' $desc
            }
        } else {
            $desc = ('Monitor on ' + [string]$d.Adapter + ': ' + [string]$d.Device + ' | ' + [string]$d.Name + ' | Flags=' + $flagText + ' (attached=' + [string]$attached + ') | ID=' + [string]$d.DeviceId)
            if ($attached) {
                [void]$activeMonitors.Add($d)
                Add-Result 'OK' $desc
            } else {
                Add-Result 'INFO' $desc
            }
        }
    }
    if ($displays.Count -eq 0) {
        Add-Result 'WARN' 'EnumDisplayDevices returned no display adapters.'
    } elseif ($activeAdapters.Count -ge 2) {
        Add-Result 'OK' ('Multi-display active: ' + [string]$activeAdapters.Count + ' active adapters / ' + [string]$activeMonitors.Count + ' active monitors (internal panel + external DP Target 1).')
    } elseif ($activeAdapters.Count -eq 1) {
        Add-Result 'INFO' ('Single active display adapter (' + [string]$activeAdapters.Count + ' active adapter, ' + [string]$activeMonitors.Count + ' active monitor): plug a USB-C DisplayPort monitor to exercise Target 1 (Adreno750 extends the desktop).')
    } else {
        Add-Result 'WARN' 'No active display adapters flagged by EnumDisplayDevices (run in an interactive desktop session).'
    }

    Write-Section 'DP Audio Endpoints (MMDevices Render)'
    $render = @(Get-MmAudioEndpoints -Flow 'Render')
    $dpAudio = New-Object System.Collections.ArrayList
    foreach ($ep in $render) {
        if ([string]$ep.JoinedText -match '(?i)display\s*port|displayport|display audio|dp audio|hdmi|digital output|monitor audio|adreno|sm8650') {
            [void]$dpAudio.Add($ep)
        }
    }
    if ($dpAudio.Count -gt 0) {
        foreach ($ep in $dpAudio) {
            Add-Result 'OK' ('DP/HDMI audio render endpoint: ' + [string]$ep.Name + ' | State=' + (Get-EndpointStateText -State ([int]$ep.State)) + ' | ' + (Format-AudioFormatText -Format $ep.Format) + ' | ParentId=' + [string]$ep.ParentId)
        }
    } else {
        Add-Result 'WARN' 'No DP/HDMI audio render endpoint enumerated in MMDevices (Adreno750 configures the DP audio engine in HW when sink EDID advertises audio; an OS-level endpoint requires a display-audio child path).'
    }
    Add-Result 'INFO' ('MMDevices render endpoints total=' + [string]$render.Count)
}

function Invoke-CameraAudit {
    Write-Section 'Camera (QcomCamera v5.1.0.0 PnP + AE/AWB + capture enumeration)'
    $null = @(Invoke-PnpAudit -Label 'QcomCamera' -ServiceNames @('QcomCamera') -InstancePatterns @('ACPI\CAIH0009*', 'ROOT\QcomCamera*') -ClassNames @() -ExpectedVersion $script:ExpectedCameraVersion -DriverFilePath 'C:\Windows\System32\drivers\QcomCamera.sys')
    Write-ServiceStateInfo -Label 'QcomCamera' -Name 'QcomCamera'
    Write-ServiceStateInfo -Label 'Camera FrameServer' -Name 'FrameServer'

    $logCandidates = New-Object System.Collections.ArrayList
    [void]$logCandidates.Add([string]$CameraLogPath)
    foreach ($p in @('C:\Users\Public\qcomcamera.log', 'C:\Users\Public\caihong_cam.log', 'C:\Users\Public\winsheng_cam.log')) {
        if (-not (@($logCandidates) -contains $p)) { [void]$logCandidates.Add($p) }
    }
    $aeText = $null
    $aeSource = ''
    foreach ($p in @($logCandidates)) {
        if (-not (Test-Path -LiteralPath ([string]$p))) {
            Add-Result 'INFO' ('Camera log not present yet: ' + [string]$p)
            continue
        }
        try {
            $fi = Get-Item -LiteralPath ([string]$p) -ErrorAction Stop
            Add-Result 'INFO' ('Camera log present: ' + [string]$p + ' | Size=' + [string]$fi.Length + ' B | Modified=' + $fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))
        } catch {
        }
        if ($null -eq $aeText) {
            $txt = Read-LogText -Path ([string]$p) -MaxBytes 262144
            if (($null -ne $txt) -and ($txt -match '\[CAM_AE_AWB\]')) {
                $aeText = $txt
                $aeSource = [string]$p
            }
        }
    }
    if ($null -eq $aeText) {
        $primaryTxt = Read-LogText -Path ([string]$CameraLogPath) -MaxBytes 262144
        if ($null -ne $primaryTxt) {
            $aeText = $primaryTxt
            $aeSource = [string]$CameraLogPath
        }
    }
    if ($null -eq $aeText) {
        Add-Result 'WARN' ('No camera log readable (looked for ' + (@($logCandidates) -join ', ') + '). Open the Camera app once to generate logs.')
    } else {
        $camLines = @(Get-LogLines -Text $aeText)
        $banner = Get-LastLineMatching -Lines $camLines -Pattern '=== WinQcomCamera v\d'
        if ($null -ne $banner) { Add-Result 'OK' ('Camera log banner: ' + ([string]$banner).Trim()) }
        Add-Result 'INFO' ('Camera AE/AWB stats source: ' + $aeSource)
        Test-CameraAeAwb -LogText $aeText
        $errLines = @(Get-LinesMatching -Lines $camLines -Pattern '(?i)\bFAILED\b|\bFATAL\b|\bBSOD\b|timeout|\[ERR\]')
        if ($errLines.Count -eq 0) {
            Add-Result 'OK' 'Camera log: no FAILED/FATAL/timeout/[ERR] lines found in the tail window.'
        } else {
            Add-Result 'WARN' ('Camera log: ' + [string]$errLines.Count + ' error-like line(s) found in the tail window (latest below).')
            $show = [Math]::Min(4, $errLines.Count)
            $startIdx = $errLines.Count - $show
            for ($i = $startIdx; $i -lt $errLines.Count; $i++) { Write-Host ('    ' + ([string]$errLines[$i]).Trim()) }
        }
    }

    foreach ($framePath in @('C:\Users\Public\caihong_rear_frame.pgm', 'C:\Users\Public\caihong_front_frame.pgm')) {
        if (Test-Path -LiteralPath $framePath) {
            try {
                $ff = Get-Item -LiteralPath $framePath -ErrorAction Stop
                $ageMin = [Math]::Round(((Get-Date) - $ff.LastWriteTime).TotalMinutes, 1)
                Add-Result 'INFO' ('Camera preview frame: ' + $framePath + ' | Size=' + [string]$ff.Length + ' B | Modified=' + $ff.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss') + ' | Age=' + [string]$ageMin + ' min')
            } catch {
            }
        } else {
            Add-Result 'INFO' ('Camera preview frame not saved yet: ' + $framePath + ' (open the Camera app to capture a frame)')
        }
    }

    $mediaPnp = @(Get-PnpDeviceRows -ServiceNames @() -InstancePatterns @() -ClassNames @('Camera', 'Image'))
    if ($mediaPnp.Count -eq 0) {
        Add-Result 'WARN' 'PnP Camera/Image class device not found (QcomCamera AVStream may not be registered yet).'
    } else {
        foreach ($d in $mediaPnp) {
            Add-Result 'INFO' ('PnP camera device: ' + [string]$d.Name + ' | Class=' + [string]$d.PNPClass + ' | ' + [string]$d.PNPDeviceID + ' | Status=' + [string]$d.Status)
        }
    }

    $dsBase = 'HKLM:\SOFTWARE\Classes\CLSID\' + $script:DshVideoInputCategory + '\Instance'
    $dsNames = New-Object System.Collections.ArrayList
    if (Test-Path -LiteralPath $dsBase) {
        foreach ($k in @(Get-ChildItem -LiteralPath $dsBase -ErrorAction SilentlyContinue)) {
            $fn = ''
            try {
                $v = $k.GetValue('FriendlyName')
                if ($null -ne $v) { $fn = [string]$v }
            } catch {
            }
            if ($fn -eq '') { $fn = [string]$k.PSChildName }
            [void]$dsNames.Add($fn)
        }
    }
    if ($dsNames.Count -gt 0) {
        Add-Result 'OK' ('DirectShow VideoInputDeviceCategory (' + $script:DshVideoInputCategory + ') instances=' + [string]$dsNames.Count + ': ' + (@($dsNames) -join ' ; '))
    } else {
        Add-Result 'WARN' ('DirectShow VideoInputDeviceCategory (' + $script:DshVideoInputCategory + ') has 0 instances.')
    }

    $winrtInst = @(Get-DeviceClassInstanceNames -ClassGuid $script:KsCategoryVideoCamera)
    if ($winrtInst.Count -gt 0) {
        Add-Result 'OK' ('WinRT MediaCapture KSCATEGORY_VIDEO_CAMERA (' + $script:KsCategoryVideoCamera + ') interfaces=' + [string]$winrtInst.Count + ': ' + ((@($winrtInst) | Select-Object -First 4) -join ' ; '))
    } else {
        Add-Result 'WARN' ('WinRT MediaCapture KSCATEGORY_VIDEO_CAMERA (' + $script:KsCategoryVideoCamera + ') has 0 interfaces.')
    }

    $capInst = @(Get-DeviceClassInstanceNames -ClassGuid $script:KsCategoryCapture)
    if ($capInst.Count -gt 0) {
        Add-Result 'OK' ('DirectShow/Ks KSCATEGORY_CAPTURE (' + $script:KsCategoryCapture + ') interfaces=' + [string]$capInst.Count + ': ' + ((@($capInst) | Select-Object -First 4) -join ' ; '))
    } else {
        Add-Result 'WARN' ('DirectShow/Ks KSCATEGORY_CAPTURE (' + $script:KsCategoryCapture + ') has 0 interfaces.')
    }

    if (($dsNames.Count -gt 0) -or ($winrtInst.Count -gt 0) -or ($capInst.Count -gt 0)) {
        Add-Result 'OK' 'Capture device enumeration succeeded in at least one of DirectShow / WinRT MediaCapture / Ks capture classes.'
    } else {
        Add-Result 'WARN' 'No capture interfaces enumerated by DirectShow, WinRT MediaCapture, or Ks capture classes - driver may be loaded without AVStream registration.'
    }
}

function Invoke-BluetoothAudit {
    Write-Section 'Bluetooth HFP / Audio (QcomBt7850 v2.2.5.1 + CaihongAudio v1.2.8.0)'
    $null = @(Invoke-PnpAudit -Label 'QcomBt7850' -ServiceNames @('QcomBt7850') -InstancePatterns @('ACPI\CAIH0007*', 'ACPI\QCOM85B0*', 'ROOT\CAIHBT*') -ClassNames @() -ExpectedVersion $script:ExpectedBtVersion -DriverFilePath 'C:\Windows\System32\drivers\QcomBt7850.sys')
    Write-ServiceStateInfo -Label 'QcomBt7850' -Name 'QcomBt7850'
    Write-ServiceStateInfo -Label 'Bluetooth' -Name 'bthserv'
    $null = @(Invoke-PnpAudit -Label 'CaihongAudio' -ServiceNames @('CaihongAudio') -InstancePatterns @('ACPI\CAIH0005*', 'ROOT\CaihongAudio*', 'ROOT\CAIHAUD*') -ClassNames @() -ExpectedVersion $script:ExpectedAudioVersion -DriverFilePath 'C:\Windows\System32\drivers\CaihongAudio.sys')
    Write-ServiceStateInfo -Label 'CaihongAudio' -Name 'CaihongAudio'

    $btText = Read-LogText -Path $BtLogPath -MaxBytes 131072
    if ($null -eq $btText) {
        Add-Result 'WARN' ('QcomBt7850 log not found: ' + $BtLogPath)
    } else {
        $btLines = @(Get-LogLines -Text $btText)
        $btBanner = Get-LastLineMatching -Lines $btLines -Pattern 'QcomBt7850\.sys v\d'
        if ($null -ne $btBanner) { Add-Result 'OK' ('QcomBt7850 log banner: ' + ([string]$btBanner).Trim()) }
        $fwLine = Get-LastLineMatching -Lines $btLines -Pattern 'BT 5\.3 FW ACTIVE'
        if ($null -ne $fwLine) { Add-Result 'OK' 'QcomBt7850: BT 5.3 firmware download reported ACTIVE.' }
        $sumLine = Get-LastLineMatching -Lines $btLines -Pattern 'irq=\d+.*fb=\d+.*aclDrop=\d+'
        if ($null -ne $sumLine) {
            $irq = Get-RegexIntValue -Text $sumLine -Pattern 'irq=(\d+)'
            $aclDrop = Get-RegexIntValue -Text $sumLine -Pattern 'aclDrop=(\d+)'
            $aclHi = Get-RegexIntValue -Text $sumLine -Pattern 'aclHi=(\d+)'
            $scoDrop = Get-RegexIntValue -Text $sumLine -Pattern 'scoDrop=(\d+)'
            $resume = Get-RegexIntValue -Text $sumLine -Pattern 'resume=(\d+)'
            Add-Result 'INFO' ('QcomBt7850 summary: irq=' + [string]$irq + ' aclDrop=' + [string]$aclDrop + ' aclHi=' + [string]$aclHi + ' scoDrop=' + [string]$scoDrop + ' resume=' + [string]$resume)
        } else {
            Add-Result 'INFO' 'QcomBt7850 log has no runtime summary line yet (irq=... aclDrop=...) - radio may not have carried traffic since boot.'
        }
        $resumeOk = Get-LastLineMatching -Lines $btLines -Pattern '\[RESUME\] UART restore OK'
        if ($null -ne $resumeOk) { Add-Result 'OK' 'QcomBt7850: S0ix resume UART restore OK observed.' }
        $btErrs = @(Get-LinesMatching -Lines $btLines -Pattern '\[ERR\]')
        if ($btErrs.Count -eq 0) {
            Add-Result 'OK' 'QcomBt7850 log: no [ERR] lines in the tail window.'
        } else {
            Add-Result 'WARN' ('QcomBt7850 log: ' + [string]$btErrs.Count + ' [ERR] line(s) in the tail window (latest: ' + (([string]$btErrs[$btErrs.Count - 1]).Trim()) + ')')
        }
    }

    $render = @(Get-MmAudioEndpoints -Flow 'Render')
    $capture = @(Get-MmAudioEndpoints -Flow 'Capture')
    $hfpRender = New-Object System.Collections.ArrayList
    $hfpCapture = New-Object System.Collections.ArrayList
    foreach ($ep in $render) {
        if (([string]$ep.ParentId -match '(?i)BTHHFENUM') -or ([string]$ep.JoinedText -match '(?i)hands-?free|\bHFP\b|bluetooth.*headset')) { [void]$hfpRender.Add($ep) }
    }
    foreach ($ep in $capture) {
        if (([string]$ep.ParentId -match '(?i)BTHHFENUM') -or ([string]$ep.JoinedText -match '(?i)hands-?free|\bHFP\b|bluetooth.*headset')) { [void]$hfpCapture.Add($ep) }
    }
    if ($hfpRender.Count -gt 0) {
        foreach ($ep in $hfpRender) {
            Add-Result 'OK' ('HFP Hands-Free render endpoint: ' + [string]$ep.Name + ' | State=' + (Get-EndpointStateText -State ([int]$ep.State)) + ' | ' + (Format-AudioFormatText -Format $ep.Format) + ' | ParentId=' + [string]$ep.ParentId)
        }
    }
    if ($hfpCapture.Count -gt 0) {
        foreach ($ep in $hfpCapture) {
            Add-Result 'OK' ('HFP Hands-Free capture endpoint: ' + [string]$ep.Name + ' | State=' + (Get-EndpointStateText -State ([int]$ep.State)) + ' | ' + (Format-AudioFormatText -Format $ep.Format) + ' | ParentId=' + [string]$ep.ParentId)
        }
    }
    if (($hfpRender.Count -eq 0) -and ($hfpCapture.Count -eq 0)) {
        Add-Result 'WARN' 'No Hands-Free (HFP) audio endpoint enumerated in MMDevices Render/Capture. Pair an HFP headset and enable the Hands-Free Telephony service on the Bluetooth device.'
    } elseif (($hfpRender.Count -gt 0) -and ($hfpCapture.Count -eq 0)) {
        Add-Result 'WARN' 'HFP render endpoint present but HFP capture (headset mic) endpoint not enumerated yet.'
    } elseif (($hfpRender.Count -eq 0) -and ($hfpCapture.Count -gt 0)) {
        Add-Result 'WARN' 'HFP capture endpoint present but HFP render (headset speaker) endpoint not enumerated yet.'
    } else {
        Add-Result 'OK' 'HFP Hands-Free endpoints enumerated for both Render and Capture (endpoint presence only; run a live HFP call to validate SCO audio).'
    }
    Add-Result 'INFO' 'Note: QcomBt7850 v2.2.5.1 keeps the BthMini SCO capability contract (ScoSupport=HCIBypass, MaxScoChannels=1) with no sideband PCM path; outbound SCO writes are rejected by design, so HFP endpoint presence is not proof of SCO audio.'

    $btDevices = @(Get-PnpDeviceRows -ServiceNames @() -InstancePatterns @('BTHENUM*', 'BTHHFENUM*', 'BTH\*') -ClassNames @('Bluetooth'))
    if ($btDevices.Count -eq 0) {
        Add-Result 'WARN' 'No Bluetooth PnP devices found (radio off or QcomBt7850/BthMini not started).'
    } else {
        Add-Result 'OK' ('Bluetooth PnP devices=' + [string]$btDevices.Count)
        $lim = [Math]::Min(12, $btDevices.Count)
        for ($i = 0; $i -lt $lim; $i++) {
            $d = $btDevices[$i]
            Add-Result 'INFO' ('Bluetooth PnP: ' + [string]$d.Name + ' | Class=' + [string]$d.PNPClass + ' | ' + [string]$d.PNPDeviceID + ' | Status=' + [string]$d.Status)
        }
        if ($btDevices.Count -gt $lim) {
            Add-Result 'INFO' ('Bluetooth PnP: ' + [string]($btDevices.Count - $lim) + ' more device(s) omitted.')
        }
    }

    Write-Section 'CaihongAudio 6-Speaker Render Device and EQ Status'
    $eqInfo = Get-RegistryDwordOrDefault -Path $script:AudioParamsKey -Name 'EqPreset' -DefaultValue 0
    $swapInfo = Get-RegistryDwordOrDefault -Path $script:AudioParamsKey -Name 'SwapLR' -DefaultValue 0
    $eqPreset = [int]$eqInfo.Value
    $swapLr = [int]$swapInfo.Value
    if (($eqPreset -ge 0) -and ($eqPreset -lt $script:EqNames.Count)) {
        $eqSetTxt = 'value not set, default used'
        if ([bool]$eqInfo.Exists) { $eqSetTxt = 'set in registry' }
        Add-Result 'OK' ('CaihongAudio EqPreset=' + [string]$eqPreset + ' (' + [string]$script:EqNames[$eqPreset] + ') [' + $eqSetTxt + ']')
    } else {
        Add-Result 'WARN' ('CaihongAudio EqPreset=' + [string]$eqPreset + ' is outside 0..3 (Balanced/Voice/Media/Night).')
    }
    if (($swapLr -eq 0) -or ($swapLr -eq 1)) {
        $swapTxt = 'normal L/R'
        if ($swapLr -eq 1) { $swapTxt = '180-degree swapped L/R' }
        Add-Result 'OK' ('CaihongAudio SwapLR=' + [string]$swapLr + ' (' + $swapTxt + ')')
    } else {
        Add-Result 'WARN' ('CaihongAudio SwapLR=' + [string]$swapLr + ' is outside 0..1.')
    }

    $caiRender = New-Object System.Collections.ArrayList
    foreach ($ep in $render) {
        if ([string]$ep.JoinedText -match '(?i)CaihongAudio|OnePlus Pad Pro|CAIH0005|CAIHAUD') { [void]$caiRender.Add($ep) }
    }
    if ($caiRender.Count -eq 0) {
        Add-Result 'WARN' 'CaihongAudio render endpoint not found in MMDevices Render (CaihongAudio service may not be running).'
    } else {
        foreach ($ep in $caiRender) {
            $stateTxt = Get-EndpointStateText -State ([int]$ep.State)
            $fmt = $ep.Format
            $fmtTxt = Format-AudioFormatText -Format $fmt
            if ([int]$ep.State -eq 1) {
                $chOk = $true
                if ($null -ne $fmt) {
                    if (([int]$fmt.Channels -ne [int]$script:ExpectedSpeakerChannels) -or ([int]$fmt.Rate -ne [int]$script:ExpectedSpeakerRate) -or ([int]$fmt.Bits -ne [int]$script:ExpectedSpeakerBits)) { $chOk = $false }
                }
                if ($chOk) {
                    Add-Result 'OK' ('CaihongAudio render endpoint active: ' + [string]$ep.Name + ' | State=' + $stateTxt + ' | ' + $fmtTxt + ' | 6x AW88261 amps via 8-slot TDM')
                } else {
                    Add-Result 'WARN' ('CaihongAudio render endpoint active but format differs from expected ' + [string]$script:ExpectedSpeakerChannels + ' ch @ ' + [string]$script:ExpectedSpeakerRate + ' Hz / ' + [string]$script:ExpectedSpeakerBits + '-bit: ' + $fmtTxt)
                }
            } else {
                Add-Result 'WARN' ('CaihongAudio render endpoint present but not Active: ' + [string]$ep.Name + ' | State=' + $stateTxt + ' | ' + $fmtTxt)
            }
        }
        Add-Result 'OK' ('CaihongAudio 6-speaker render endpoint count=' + [string]$caiRender.Count)
    }

    $auText = Read-LogText -Path $AudioLogPath -MaxBytes 131072
    if ($null -eq $auText) {
        Add-Result 'WARN' ('CaihongAudio log not found: ' + $AudioLogPath)
    } else {
        $auLines = @(Get-LogLines -Text $auText)
        $auBanner = Get-LastLineMatching -Lines $auLines -Pattern '=== CaihongAudio v\d'
        if ($null -ne $auBanner) { Add-Result 'OK' ('CaihongAudio log banner: ' + ([string]$auBanner).Trim()) }
        $ampLine = Get-LastLineMatching -Lines $auLines -Pattern '\[AMP\] AW88261 probe'
        if ($null -ne $ampLine) {
            $mask = Get-RegexHexValue -Text $ampLine -Pattern 'a=0x([0-9a-fA-F]+)'
            $count = 0
            if ($null -ne $mask) {
                $bits = [int]$mask
                while ($bits -ne 0) {
                    $bits = $bits -band ($bits - 1)
                    $count++
                }
            }
            if (($null -ne $mask) -and ($count -eq 6) -and ([int]$mask -eq [int]$script:ExpectedAmpMask)) {
                Add-Result 'OK' ('CaihongAudio AW88261 probe: 6/6 amps found (mask=0x3F)')
            } else {
                Add-Result 'WARN' ('CaihongAudio AW88261 probe: ' + [string]$count + '/6 amps found (expected mask 0x3F, got 0x' + ([int]$mask).ToString('X') + ')')
            }
        } else {
            Add-Result 'WARN' 'CaihongAudio log has no [AMP] AW88261 probe line yet.'
        }
        $dspLine = Get-LastLineMatching -Lines $auLines -Pattern '\[DSP\] SwapLR/EqPreset'
        if ($null -ne $dspLine) { Add-Result 'INFO' ('CaihongAudio latest DSP config log: ' + ([string]$dspLine).Trim()) }
        $tdmLine = Get-LastLineMatching -Lines $auLines -Pattern 'AudioReach 8ch TDM graph OPEN OK'
        if ($null -ne $tdmLine) { Add-Result 'OK' 'CaihongAudio: AudioReach 8ch TDM graph OPEN OK observed.' }
        $micLine = Get-LastLineMatching -Lines $auLines -Pattern 'CODEC_TX3 READY'
        if ($null -ne $micLine) { Add-Result 'OK' 'CaihongAudio: dual-mic WCD9395 + SWR TX + AudioReach CODEC_TX3 READY observed.' }
        $cmdTimeouts = @(Get-LinesMatching -Lines $auLines -Pattern '\[AR\] cmd timeout')
        if ($cmdTimeouts.Count -eq 0) {
            Add-Result 'OK' 'CaihongAudio log: no [AR] cmd timeout lines in the tail window.'
        } else {
            Add-Result 'WARN' ('CaihongAudio log: ' + [string]$cmdTimeouts.Count + ' [AR] cmd timeout line(s) in the tail window.')
        }
        $auErrs = @(Get-LinesMatching -Lines $auLines -Pattern '\[ERR\]')
        if ($auErrs.Count -eq 0) {
            Add-Result 'OK' 'CaihongAudio log: no [ERR] lines in the tail window.'
        } else {
            Add-Result 'WARN' ('CaihongAudio log: ' + [string]$auErrs.Count + ' [ERR] line(s) in the tail window (latest: ' + (([string]$auErrs[$auErrs.Count - 1]).Trim()) + ')')
        }
    }
}

function Invoke-Main {
    $modeText = 'CheckOnly (all sections)'
    if (-not $script:RunAll) {
        $parts = New-Object System.Collections.ArrayList
        if ($script:RunDp) { [void]$parts.Add('TestDp') }
        if ($script:RunCamera) { [void]$parts.Add('TestCamera') }
        if ($script:RunBluetooth) { [void]$parts.Add('TestBluetooth') }
        $modeText = (@($parts) -join ',')
    }
    Write-Host ('VerifyDpAndComms.ps1 v' + $script:ScriptVersion + ' | mode=' + $modeText + ' | read-only (no registry/service/driver writes)')
    if ($script:RunDp) { Invoke-DpAudit }
    if ($script:RunCamera) { Invoke-CameraAudit }
    if ($script:RunBluetooth) { Invoke-BluetoothAudit }
    Write-Section 'Summary'
    Write-Host ('[INFO] Result: OK=' + [string]$script:Counts['OK'] + ' WARN=' + [string]$script:Counts['WARN'] + ' FAIL=' + [string]$script:Counts['FAIL'] + ' INFO=' + [string]$script:Counts['INFO'] + ' SKIP=' + [string]$script:Counts['SKIP'])
    Write-Host ('[INFO] Script: VerifyDpAndComms.ps1 v' + $script:ScriptVersion + ' | read-only verification complete')
    if ([int]$script:Counts['FAIL'] -gt 0) {
        Write-Host '[FAIL] One or more checks failed. Review the [FAIL] lines above.'
        exit 1
    }
    Write-Host '[ OK ] Verification finished without hard failures.'
    exit 0
}

Invoke-Main
