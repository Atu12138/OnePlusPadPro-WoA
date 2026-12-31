<#
.SYNOPSIS
    Audits and verifies Bluetooth A2DP/HFP, CaihongAudio 6-speaker and dual-mic
    endpoints, SwapLR/EqPreset parameters, and Windows microphone audio
    enhancements on OnePlus Pad Pro (caihong / OPD2404, Windows 11 ARM64).

.DESCRIPTION
    Read-only audit by default. Prints PnP/service/version state for CaihongAudio,
    MMDevices render/capture endpoints (format, state, channel count), Windows
    Bluetooth A2DP/HFP services/devnodes/endpoints, the default capture endpoint
    and its Windows Audio Enhancements / mic noise-suppression switch
    (PKEY_AudioEndpoint_Disable_SysFx under FxProperties), plus microphone
    privacy consent.

    Optional actions (require Administrator, all make a JSON backup before the
    first write; an existing backup is never overwritten so -Restore always
    returns to the pre-first-run state):
      -TestSwapLR          Toggle HKLM\...\CaihongAudio\Parameters\SwapLR 0 -> 1 -> 0.
      -TestTones           With -TestSwapLR, play short stereo Left (523 Hz) and
                           Right (784 Hz) tone bursts at each SwapLR step.
      -SetEq <0|1|2|3>     Write EqPreset: 0=Balanced, 1=Voice, 2=Media, 3=Night.
      -EnableMicEnhancements
                           Ensure standard Windows audio enhancements are NOT
                           disabled on the default capture endpoint
                           (Set Disable_SysFx = 0, preserving original value kind).
      -Restore             Restore SwapLR, EqPreset and the mic enhancements switch
                           from the JSON backup.

.PARAMETER TestSwapLR
    Toggle SwapLR 0 -> 1 -> 0 to verify physical left/right speaker routing.

.PARAMETER TestTones
    Optional with -TestSwapLR: play short Left-only / Right-only beep tones.
    Uses System.Media.SoundPlayer (default render endpoint, no extra files).

.PARAMETER SetEq
    Preset index to write to Parameters\EqPreset: 0=Balanced, 1=Voice, 2=Media,
    3=Night. Omit to leave EqPreset untouched.

.PARAMETER EnableMicEnhancements
    Ensure the default capture endpoint's standard Windows audio enhancements
    (which include mic noise suppression / AEC / AGC APO processing) are enabled
    by writing Disable_SysFx = 0 under the endpoint's FxProperties key.

.PARAMETER Restore
    Restore values from the JSON backup created before the first modification.
    Requires Administrator privileges.

.PARAMETER BackupPath
    Optional override for the rollback JSON path. Default:
    %ProgramData%\CaihongDailyPolish\BluetoothHfpAudio_backup.json

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyBluetoothHfpAndAudio.ps1

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyBluetoothHfpAndAudio.ps1 -TestSwapLR -TestTones

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyBluetoothHfpAndAudio.ps1 -SetEq 2 -EnableMicEnhancements

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\VerifyBluetoothHfpAndAudio.ps1 -Restore
#>
[CmdletBinding()]
param(
    [switch]$TestSwapLR,
    [switch]$TestTones,
    [ValidateRange(-1, 3)]
    [int]$SetEq = -1,
    [switch]$EnableMicEnhancements,
    [switch]$Restore,
    [string]$BackupPath = ''
)

$ErrorActionPreference = 'Continue'

$script:Counts = @{ OK = 0; SET = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }
$script:IsAdmin = $false
$script:BackupReady = $false
$script:AllPnpEntities = $null
$script:AllSignedDrivers = $null
$script:AudioComOk = $false
$script:AudioComError = ''
$script:DefaultCapture = @{ Found = $false; Source = ''; Guid = ''; Name = ''; EndpointId = ''; Endpoint = $null }

$script:AudioParamsKeyPs = 'HKLM:\SYSTEM\CurrentControlSet\Services\CaihongAudio\Parameters'
$script:AudioParamsKeyRel = 'SYSTEM\CurrentControlSet\Services\CaihongAudio\Parameters'
$script:MMAudioBase = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio'
$script:MMAudioBaseRel = 'SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio'
$script:DisableSysFxName = '{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5'
$script:FriendlyNameProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},14'
$script:DeviceDescProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},2'
$script:InterfaceNameProp = '{b3f8fa53-0004-438e-9003-51a46e139bfc},6'
$script:DeviceFormatProp = '{f19f064d-082c-4e27-bc73-6882a1bb8e4c},0'
$script:OemFormatProp = '{e4870e26-3cc5-4cd2-ba46-ca0a9a70ed04},3'
$script:EqNames = @('Balanced', 'Voice', 'Media', 'Night')

if ([string]::IsNullOrEmpty($BackupPath)) {
    if ([string]::IsNullOrEmpty($env:ProgramData)) {
        $BackupPath = 'C:\ProgramData\CaihongDailyPolish\BluetoothHfpAudio_backup.json'
    } else {
        $BackupPath = Join-Path $env:ProgramData 'CaihongDailyPolish\BluetoothHfpAudio_backup.json'
    }
}

$script:AudioCSharpSource = @'
using System;
using System.Runtime.InteropServices;

namespace CaihongDailyAudioVerify {
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    internal class MMDeviceEnumeratorComObject { }

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IMMDeviceEnumerator {
        [PreserveSig] int EnumAudioEndpoints(int dataFlow, int stateMask, out IntPtr devices);
        [PreserveSig] int GetDefaultAudioEndpoint(int dataFlow, int role, [MarshalAs(UnmanagedType.Interface)] out IMMDevice device);
        [PreserveSig] int GetDevice([MarshalAs(UnmanagedType.LPWStr)] string id, [MarshalAs(UnmanagedType.Interface)] out IMMDevice device);
        [PreserveSig] int RegisterEndpointNotificationCallback(IntPtr client);
        [PreserveSig] int UnregisterEndpointNotificationCallback(IntPtr client);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IMMDevice {
        [PreserveSig] int Activate(ref Guid iid, uint clsCtx, IntPtr activationParams, [MarshalAs(UnmanagedType.IUnknown)] out object iface);
        [PreserveSig] int OpenPropertyStore(uint access, out IntPtr store);
        [PreserveSig] int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        [PreserveSig] int GetState(out uint state);
    }

    public static class DefaultEndpointProbe {
        public static string GetDefaultEndpointId(int dataFlow, int role) {
            IMMDeviceEnumerator enumerator = null;
            IMMDevice device = null;
            try {
                enumerator = (IMMDeviceEnumerator)new MMDeviceEnumeratorComObject();
                int hr = enumerator.GetDefaultAudioEndpoint(dataFlow, role, out device);
                if (hr != 0 || device == null) {
                    return "";
                }
                string id = "";
                hr = device.GetId(out id);
                if (hr != 0) {
                    return "";
                }
                return id == null ? "" : id;
            } catch {
                return "";
            } finally {
                if (device != null) {
                    try { Marshal.ReleaseComObject(device); } catch { }
                }
                if (enumerator != null) {
                    try { Marshal.ReleaseComObject(enumerator); } catch { }
                }
            }
        }
    }
}
'@

# ---------------------------------------------------------------------------
# Generic helpers
# ---------------------------------------------------------------------------

function Write-Section {
    param([string]$Title)
    Write-Host ''
    Write-Host ('--- ' + $Title + ' ---')
}

function Add-Result {
    param([string]$Status, [string]$Message)
    $key = $Status.ToUpperInvariant()
    if (-not $script:Counts.ContainsKey($key)) { $script:Counts['INFO']++ } else { $script:Counts[$key]++ }
    $tag = '[INFO]'
    if ($key -eq 'OK') { $tag = '[ OK ]' }
    elseif ($key -eq 'SET') { $tag = '[SET ]' }
    elseif ($key -eq 'WARN') { $tag = '[WARN]' }
    elseif ($key -eq 'FAIL') { $tag = '[FAIL]' }
    elseif ($key -eq 'SKIP') { $tag = '[SKIP]' }
    Write-Host ($tag + ' ' + $Message)
}

function Test-IsAdmin {
    try {
        $id = [System.Security.Principal.WindowsIdentity]::GetCurrent()
        $pr = New-Object -TypeName System.Security.Principal.WindowsPrincipal -ArgumentList $id
        return $pr.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Get-RegValueSnapshot {
    param([string]$Path, [string]$Name)
    $snap = @{ Exists = $false; Kind = ''; String = ''; Dword = 0; Base64 = '' }
    if ([string]::IsNullOrEmpty($Path)) { return $snap }
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $snap }
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        $kind = $null
        try { $kind = $key.GetValueKind($Name) } catch { return $snap }
        $raw = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        $snap.Exists = $true
        $snap.Kind = $kind.ToString()
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
            $snap.Dword = [int]$raw
            $snap.String = [string]$raw
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
            $snap.String = [string]$raw
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::Binary) {
            if ($null -ne $raw) { $snap.Base64 = [Convert]::ToBase64String([byte[]]$raw) }
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::String -or $kind -eq [Microsoft.Win32.RegistryValueKind]::ExpandString) {
            if ($null -ne $raw) { $snap.String = [string]$raw }
        } else {
            if ($null -ne $raw) { $snap.String = [string]$raw }
        }
    } catch {
    }
    return $snap
}

function Get-DwordLikeValue {
    param([string]$Path, [string]$Name)
    $out = @{ Exists = $false; Kind = ''; Value = $null }
    if ([string]::IsNullOrEmpty($Path)) { return $out }
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $out }
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        $kind = $null
        try { $kind = $key.GetValueKind($Name) } catch { return $out }
        $val = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        $out.Exists = $true
        $out.Kind = $kind.ToString()
        if ($kind -eq [Microsoft.Win32.RegistryValueKind]::DWord) {
            $out.Value = [int]$val
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::QWord) {
            $out.Value = [int64]$val
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::Binary) {
            $b = [byte[]]$val
            if ($null -ne $b -and $b.Length -ge 4) {
                $out.Value = [BitConverter]::ToInt32($b, 0)
            } elseif ($null -ne $b -and $b.Length -ge 1) {
                $out.Value = [int]$b[0]
            }
        } elseif ($kind -eq [Microsoft.Win32.RegistryValueKind]::String) {
            $parsed = 0
            if ([int]::TryParse([string]$val, [ref]$parsed)) { $out.Value = $parsed }
        }
    } catch {
    }
    return $out
}

function Get-SnapField {
    param($Snap, [string]$Name, $Default = $null)
    if ($null -eq $Snap) { return $Default }
    if ($Snap -is [System.Collections.IDictionary]) {
        if ($Snap.Contains($Name)) { return $Snap[$Name] }
        return $Default
    }
    $p = $Snap.PSObject.Properties[$Name]
    if ($null -ne $p) { return $p.Value }
    return $Default
}

function Format-SnapshotBrief {
    param($Snap)
    if ($null -eq $Snap) { return 'none' }
    $exists = [bool](Get-SnapField -Snap $Snap -Name 'Exists' -Default $false)
    if (-not $exists) { return 'value absent' }
    $kind = [string](Get-SnapField -Snap $Snap -Name 'Kind' -Default '')
    if ($kind -eq 'DWord') { return ('{0} (DWORD)' -f [int](Get-SnapField -Snap $Snap -Name 'Dword' -Default 0)) }
    if ($kind -eq 'Binary') { return ('binary ' + [string](Get-SnapField -Snap $Snap -Name 'Base64' -Default '')) }
    return ('"' + [string](Get-SnapField -Snap $Snap -Name 'String' -Default '') + '" (' + $kind + ')')
}

function Restore-RegValueSnapshot {
    param([string]$Path, [string]$Name, $Snap)
    if ($null -eq $Snap) { return 'NOOP' }
    $exists = [bool](Get-SnapField -Snap $Snap -Name 'Exists' -Default $false)
    if (-not $exists) {
        if (Test-Path -LiteralPath $Path) {
            $key = Get-Item -LiteralPath $Path -ErrorAction Stop
            $cur = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            if ($null -ne $cur) {
                Remove-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction Stop
                return 'SET'
            }
        }
        return 'NOOP'
    }
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    $kind = [string](Get-SnapField -Snap $Snap -Name 'Kind' -Default '')
    if ($kind -eq 'DWord') {
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([int](Get-SnapField -Snap $Snap -Name 'Dword' -Default 0)) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
    } elseif ($kind -eq 'QWord') {
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([int64]([string](Get-SnapField -Snap $Snap -Name 'String' -Default '0'))) -PropertyType QWord -Force -ErrorAction Stop | Out-Null
    } elseif ($kind -eq 'String') {
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([string](Get-SnapField -Snap $Snap -Name 'String' -Default '')) -PropertyType String -Force -ErrorAction Stop | Out-Null
    } elseif ($kind -eq 'ExpandString') {
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([string](Get-SnapField -Snap $Snap -Name 'String' -Default '')) -PropertyType ExpandString -Force -ErrorAction Stop | Out-Null
    } elseif ($kind -eq 'Binary') {
        $b64 = [string](Get-SnapField -Snap $Snap -Name 'Base64' -Default '')
        $bytes = [Convert]::FromBase64String($b64)
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([byte[]]$bytes) -PropertyType Binary -Force -ErrorAction Stop | Out-Null
    } else {
        return 'WARN'
    }
    return 'SET'
}

function Get-ServiceOrDriverInfo {
    param([string]$Name)
    $info = @{ Exists = $false; Kind = ''; State = ''; StartMode = ''; DisplayName = ''; PathName = '' }
    try {
        $rows = @(Get-CimInstance -ClassName Win32_Service -Filter ("Name='" + $Name + "'") -ErrorAction Stop)
        if ($rows.Count -gt 0) {
            $w = $rows[0]
            $info.Exists = $true
            $info.Kind = 'Service'
            $info.State = [string]$w.State
            $info.StartMode = [string]$w.StartMode
            $info.DisplayName = [string]$w.DisplayName
            $info.PathName = [string]$w.PathName
            return $info
        }
    } catch {
    }
    try {
        $rows = @(Get-CimInstance -ClassName Win32_SystemDriver -Filter ("Name='" + $Name + "'") -ErrorAction Stop)
        if ($rows.Count -gt 0) {
            $d = $rows[0]
            $info.Exists = $true
            $info.Kind = 'Driver'
            $info.State = [string]$d.State
            $info.StartMode = [string]$d.StartMode
            $info.DisplayName = [string]$d.DisplayName
            $info.PathName = [string]$d.PathName
            return $info
        }
    } catch {
    }
    return $info
}

function Get-AllPnpEntities {
    if ($null -eq $script:AllPnpEntities) {
        try {
            $script:AllPnpEntities = @(Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop)
        } catch {
            $script:AllPnpEntities = @()
        }
    }
    return $script:AllPnpEntities
}

function Get-PnpDriverVersion {
    param([string]$InstanceId)
    $ver = ''
    try {
        $p = Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction Stop
        if ($null -ne $p -and $null -ne $p.Data) { $ver = [string]$p.Data }
    } catch {
    }
    if ([string]::IsNullOrEmpty($ver)) {
        if ($null -eq $script:AllSignedDrivers) {
            try {
                $script:AllSignedDrivers = @(Get-CimInstance -ClassName Win32_PnPSignedDriver -ErrorAction Stop)
            } catch {
                $script:AllSignedDrivers = @()
            }
        }
        foreach ($sd in $script:AllSignedDrivers) {
            $did = [string]$sd.DeviceID
            if ($did -eq $InstanceId) { $ver = [string]$sd.DriverVersion; break }
            if ($did.StartsWith($InstanceId, [System.StringComparison]::OrdinalIgnoreCase)) { $ver = [string]$sd.DriverVersion; break }
        }
    }
    if ($null -eq $ver) { return '' }
    return $ver
}

function Get-SystemRootSafe {
    if (-not [string]::IsNullOrEmpty($env:SystemRoot)) { return $env:SystemRoot }
    return 'C:\Windows'
}

function Get-EndpointStateText {
    param($State)
    if ($null -eq $State) { return 'Unknown' }
    $v = [int]$State
    if ($v -eq 1) { return 'Active' }
    if ($v -eq 2) { return 'Disabled' }
    if ($v -eq 4) { return 'NotPresent' }
    if ($v -eq 8) { return 'Unplugged' }
    return ('State=' + [string]$v)
}

function ConvertFrom-AudioFormatBlob {
    param([byte[]]$Bytes, [string]$Source)
    if ($null -eq $Bytes -or $Bytes.Length -lt 16) { return $null }
    $maxOff = [Math]::Min(96, $Bytes.Length - 16)
    $candidates = @()
    $candidates += 0
    $candidates += 8
    for ($off = 0; $off -le $maxOff; $off += 2) {
        if ($off -ne 0 -and $off -ne 8) { $candidates += $off }
    }
    foreach ($off in $candidates) {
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
        return @{ Channels = [int]$ch; Rate = [int]$rate; Bits = [int]$bits; Mask = [uint32]$mask; Source = $Source }
    }
    return $null
}

function Format-AudioFormatText {
    param($Format)
    if ($null -eq $Format) { return 'Format=unknown' }
    $s = ('{0} ch @ {1} Hz / {2}-bit' -f $Format.Channels, $Format.Rate, $Format.Bits)
    if ([uint32]$Format.Mask -ne 0) { $s = $s + (' (mask=0x{0:X})' -f [uint32]$Format.Mask) }
    $s = $s + (' [' + [string]$Format.Source + ']')
    return $s
}

function Get-AudioEndpointList {
    param([string]$Flow)
    $items = @()
    $base = $script:MMAudioBase + '\' + $Flow
    if (-not (Test-Path -LiteralPath $base)) { return $items }
    $children = @(Get-ChildItem -LiteralPath $base -ErrorAction SilentlyContinue)
    foreach ($k in $children) {
        $guid = [string]$k.PSChildName
        $epPath = $base + '\' + $guid
        $ep = $null
        try { $ep = Get-Item -LiteralPath $epPath -ErrorAction Stop } catch { continue }
        $stateVal = $null
        try {
            $sv = $ep.GetValue('DeviceState')
            if ($null -ne $sv) { $stateVal = [int]$sv }
        } catch {
        }
        $friendly = ''
        $desc = ''
        $iface = ''
        $oemBlob = $null
        $devBlob = $null
        $propsPath = $epPath + '\Properties'
        if (Test-Path -LiteralPath $propsPath) {
            try {
                $pk = Get-Item -LiteralPath $propsPath -ErrorAction Stop
                $tmp = $pk.GetValue($script:FriendlyNameProp)
                if ($null -ne $tmp) { $friendly = [string]$tmp }
                $tmp = $pk.GetValue($script:DeviceDescProp)
                if ($null -ne $tmp) { $desc = [string]$tmp }
                $tmp = $pk.GetValue($script:InterfaceNameProp)
                if ($null -ne $tmp) { $iface = [string]$tmp }
                $b = $pk.GetValue($script:OemFormatProp)
                if ($null -ne $b -and ($b -is [byte[]])) { $oemBlob = [byte[]]$b }
                $b2 = $pk.GetValue($script:DeviceFormatProp)
                if ($null -ne $b2 -and ($b2 -is [byte[]])) { $devBlob = [byte[]]$b2 }
            } catch {
            }
        }
        $epId = '{0.0.0.00000000}.' + $guid
        if ($Flow -eq 'Capture') { $epId = '{0.0.1.00000000}.' + $guid }
        $parentId = ''
        try {
            $swdPath = 'HKLM:\SYSTEM\CurrentControlSet\Enum\SWD\MMDEVAPI\' + $epId
            if (Test-Path -LiteralPath $swdPath) {
                $pk2 = Get-Item -LiteralPath $swdPath -ErrorAction Stop
                $pv = $pk2.GetValue('ParentId')
                if ($null -ne $pv) { $parentId = [string]$pv }
            }
        } catch {
        }
        $fmt = $null
        if ($null -ne $oemBlob) { $fmt = ConvertFrom-AudioFormatBlob -Bytes $oemBlob -Source 'OEM' }
        if ($null -eq $fmt -and $null -ne $devBlob) { $fmt = ConvertFrom-AudioFormatBlob -Bytes $devBlob -Source 'Device' }
        $name = $friendly
        if ([string]::IsNullOrEmpty($name)) { $name = $desc }
        if ([string]::IsNullOrEmpty($name)) { $name = $iface }
        if ([string]::IsNullOrEmpty($name)) { $name = $guid }
        $joined = $friendly + ' | ' + $desc + ' | ' + $iface + ' | ' + $parentId + ' | ' + $guid
        $isCaihong = $false
        if ($joined -match '(?i)OnePlus Pad Pro|CaihongAudio|CAIH0005|CAIHAUD') { $isCaihong = $true }
        $isBt = $false
        if ($parentId -match '(?i)BTHENUM|BTHHFENUM|BTHLE|^BTH\\') {
            $isBt = $true
        } elseif ($joined -match '(?i)bluetooth|bthhf|a2dp|hands-?free|headset|headphone|stereo') {
            $isBt = $true
        }
        $items += [PSCustomObject]@{
            Flow = $Flow
            Guid = $guid
            EndpointId = $epId
            Friendly = $name
            Desc = $desc
            Interface = $iface
            ParentId = $parentId
            State = $stateVal
            IsCaihong = $isCaihong
            IsBluetooth = $isBt
            Format = $fmt
            JoinedText = $joined
        }
    }
    return $items
}

function Initialize-AudioCom {
    if ($script:AudioComOk) { return $true }
    try {
        if (-not ('CaihongDailyAudioVerify.DefaultEndpointProbe' -as [type])) {
            Add-Type -TypeDefinition $script:AudioCSharpSource -Language CSharp -ErrorAction Stop
        }
        $script:AudioComOk = $true
        return $true
    } catch {
        $script:AudioComError = $_.Exception.Message
        $script:AudioComOk = $false
        return $false
    }
}

function Get-DefaultEndpointId {
    param([int]$DataFlow, [int]$Role)
    if (-not (Initialize-AudioCom)) { return '' }
    try {
        $id = [CaihongDailyAudioVerify.DefaultEndpointProbe]::GetDefaultEndpointId($DataFlow, $Role)
        if ($null -eq $id) { return '' }
        return [string]$id
    } catch {
        $script:AudioComError = $_.Exception.Message
        return ''
    }
}

function Get-EndpointByEndpointId {
    param($List, [string]$EndpointId)
    if ([string]::IsNullOrEmpty($EndpointId)) { return $null }
    $m = [regex]::Match($EndpointId, '(\{[0-9A-Fa-f\-]+\})\s*$')
    if (-not $m.Success) { return $null }
    $guid = $m.Groups[1].Value
    foreach ($ep in $List) {
        if ($ep.Guid -ieq $guid) { return $ep }
    }
    return $null
}

function Resolve-DefaultCaptureEndpoint {
    $res = @{ Found = $false; Source = ''; Guid = ''; Name = ''; EndpointId = ''; Endpoint = $null }
    $capList = @(Get-AudioEndpointList -Flow 'Capture')
    $id = Get-DefaultEndpointId -DataFlow 1 -Role 0
    if (-not [string]::IsNullOrEmpty($id)) {
        $res.EndpointId = $id
        $m = [regex]::Match($id, '(\{[0-9A-Fa-f\-]+\})\s*$')
        if ($m.Success) {
            $guid = $m.Groups[1].Value
            $ep = Get-EndpointByEndpointId -List $capList -EndpointId $id
            $res.Found = $true
            $res.Source = 'COM IMMDeviceEnumerator.GetDefaultAudioEndpoint(capture, console)'
            $res.Guid = $guid
            if ($null -ne $ep) {
                $res.Name = $ep.Friendly
                $res.Endpoint = $ep
            } else {
                $res.Name = $guid
            }
            return $res
        }
    }
    foreach ($ep in $capList) {
        if ($ep.IsCaihong -and $ep.State -eq 1) {
            $res.Found = $true
            $res.Source = 'Fallback: active CaihongAudio capture endpoint (COM probe unavailable)'
            $res.Guid = $ep.Guid
            $res.Name = $ep.Friendly
            $res.Endpoint = $ep
            $res.EndpointId = $ep.EndpointId
            return $res
        }
    }
    foreach ($ep in $capList) {
        if ($ep.State -eq 1) {
            $res.Found = $true
            $res.Source = 'Fallback: first active capture endpoint (COM probe unavailable)'
            $res.Guid = $ep.Guid
            $res.Name = $ep.Friendly
            $res.Endpoint = $ep
            $res.EndpointId = $ep.EndpointId
            return $res
        }
    }
    return $res
}

function Get-FxPropertyRows {
    param([string]$Path)
    $rows = @()
    if ([string]::IsNullOrEmpty($Path) -or (-not (Test-Path -LiteralPath $Path))) { return $rows }
    try {
        $k = Get-Item -LiteralPath $Path -ErrorAction Stop
        foreach ($n in @($k.GetValueNames())) {
            if ([string]::IsNullOrEmpty([string]$n)) { continue }
            $kind = ''
            try { $kind = $k.GetValueKind($n).ToString() } catch { }
            $raw = $k.GetValue($n, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            $txt = ''
            if ($null -eq $raw) {
                $txt = '(null)'
            } elseif ($raw -is [byte[]]) {
                $b = [byte[]]$raw
                if ($b.Length -le 16) {
                    $txt = 'hex:' + ([BitConverter]::ToString($b) -replace '-', ' ').ToLowerInvariant()
                } else {
                    $txt = ('binary ' + $b.Length + ' bytes')
                }
            } else {
                $txt = [string]$raw
            }
            $rows += [PSCustomObject]@{ Name = [string]$n; Kind = $kind; Text = $txt; Raw = $raw }
        }
    } catch {
    }
    return $rows
}

function Test-MicConsent {
    $scopes = @(
        @{ Root = 'HKLM:\'; Path = 'SOFTWARE\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\microphone'; Label = 'System' },
        @{ Root = 'HKCU:\'; Path = 'SOFTWARE\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\microphone'; Label = 'User' }
    )
    foreach ($s in $scopes) {
        $p = $s.Root + $s.Path
        if (-not (Test-Path -LiteralPath $p)) { continue }
        try {
            $k = Get-Item -LiteralPath $p -ErrorAction Stop
            $v = $k.GetValue('Value')
            if ($null -eq $v) { continue }
            $txt = [string]$v
            if ($txt -eq 'Allow') {
                Add-Result 'OK' ('Microphone privacy consent (' + $s.Label + '): Allow')
            } elseif ($txt -eq 'Deny') {
                Add-Result 'WARN' ('Microphone privacy consent (' + $s.Label + '): Deny - apps cannot record from the capture endpoint')
            } else {
                Add-Result 'INFO' ('Microphone privacy consent (' + $s.Label + '): ' + $txt)
            }
        } catch {
        }
    }
}

# ---------------------------------------------------------------------------
# SwapLR test tone helpers (pure .NET System.Media.SoundPlayer, no files)
# ---------------------------------------------------------------------------

function New-StereoPcmWavBytes {
    param(
        [int]$FrequencyHz,
        [ValidateSet('Left', 'Right', 'Both')]
        [string]$Channel = 'Both',
        [int]$DurationMs = 450,
        [int]$SampleRate = 44100,
        [double]$Amplitude = 0.30
    )
    $numFrames = [int][Math]::Round(($SampleRate * $DurationMs) / 1000.0)
    $dataBytes = $numFrames * 4
    $bytes = [byte[]]::new(44 + $dataBytes)
    [System.Text.Encoding]::ASCII.GetBytes('RIFF').CopyTo($bytes, 0)
    [BitConverter]::GetBytes([int](36 + $dataBytes)).CopyTo($bytes, 4)
    [System.Text.Encoding]::ASCII.GetBytes('WAVE').CopyTo($bytes, 8)
    [System.Text.Encoding]::ASCII.GetBytes('fmt ').CopyTo($bytes, 12)
    [BitConverter]::GetBytes([int]16).CopyTo($bytes, 16)
    [BitConverter]::GetBytes([int16]1).CopyTo($bytes, 20)
    [BitConverter]::GetBytes([int16]2).CopyTo($bytes, 22)
    [BitConverter]::GetBytes([int]$SampleRate).CopyTo($bytes, 24)
    [BitConverter]::GetBytes([int]($SampleRate * 4)).CopyTo($bytes, 28)
    [BitConverter]::GetBytes([int16]4).CopyTo($bytes, 32)
    [BitConverter]::GetBytes([int16]16).CopyTo($bytes, 34)
    [System.Text.Encoding]::ASCII.GetBytes('data').CopyTo($bytes, 36)
    [BitConverter]::GetBytes([int]$dataBytes).CopyTo($bytes, 40)
    $twoPiF = 2.0 * [Math]::PI * [double]$FrequencyHz
    $fadeFrames = [int][Math]::Min(220.0, [double]$numFrames / 4.0)
    if ($fadeFrames -lt 1) { $fadeFrames = 1 }
    $pos = 44
    for ($i = 0; $i -lt $numFrames; $i++) {
        $t = [double]$i / [double]$SampleRate
        $env = 1.0
        if ($i -lt $fadeFrames) {
            $env = [double]$i / [double]$fadeFrames
        } elseif ($i -gt ($numFrames - $fadeFrames - 1)) {
            $env = [double]($numFrames - 1 - $i) / [double]$fadeFrames
        }
        if ($env -lt 0.0) { $env = 0.0 }
        $sample = [int16]([Math]::Sin($twoPiF * $t) * $Amplitude * $env * 32767.0)
        $l = [int16]0
        $r = [int16]0
        if ($Channel -eq 'Left' -or $Channel -eq 'Both') { $l = $sample }
        if ($Channel -eq 'Right' -or $Channel -eq 'Both') { $r = $sample }
        [BitConverter]::GetBytes($l).CopyTo($bytes, $pos)
        [BitConverter]::GetBytes($r).CopyTo($bytes, $pos + 2)
        $pos += 4
    }
    return ,$bytes
}

function Play-TestTone {
    param([int]$FrequencyHz, [string]$Channel, [int]$DurationMs = 450)
    try {
        $bytes = New-StereoPcmWavBytes -FrequencyHz $FrequencyHz -Channel $Channel -DurationMs $DurationMs
        $ms = New-Object System.IO.MemoryStream -ArgumentList (, $bytes)
        $sp = New-Object System.Media.SoundPlayer -ArgumentList $ms
        try {
            $sp.PlaySync()
            return $true
        } finally {
            try { $sp.Dispose() } catch { }
            try { $ms.Dispose() } catch { }
        }
    } catch {
        return $false
    }
}

# ---------------------------------------------------------------------------
# Backup / restore for all mutated values
# ---------------------------------------------------------------------------

function Ensure-AudioBackup {
    if ($script:BackupReady) { return $true }
    if (Test-Path -LiteralPath $BackupPath) {
        Add-Result 'INFO' ('Existing rollback backup kept (never overwritten): ' + $BackupPath)
        $script:BackupReady = $true
        return $true
    }
    try {
        $dir = Split-Path -Parent $BackupPath
        if (-not [string]::IsNullOrEmpty($dir) -and (-not (Test-Path -LiteralPath $dir))) {
            New-Item -ItemType Directory -Path $dir -Force -ErrorAction Stop | Out-Null
        }
        $capGuid = ''
        $capName = ''
        $fxPs = ''
        if ($null -ne $script:DefaultCapture -and [bool]$script:DefaultCapture.Found -and (-not [string]::IsNullOrEmpty([string]$script:DefaultCapture.Guid))) {
            $capGuid = [string]$script:DefaultCapture.Guid
            $capName = [string]$script:DefaultCapture.Name
            $fxPs = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\' + $capGuid + '\FxProperties'
        }
        $backup = [ordered]@{
            SchemaVersion = 1
            Script = 'VerifyBluetoothHfpAndAudio.ps1'
            CreatedUtc = (Get-Date).ToUniversalTime().ToString('o')
            Computer = [string]$env:COMPUTERNAME
            AudioParamsKey = $script:AudioParamsKeyRel
            SwapLR = (Get-RegValueSnapshot -Path $script:AudioParamsKeyPs -Name 'SwapLR')
            EqPreset = (Get-RegValueSnapshot -Path $script:AudioParamsKeyPs -Name 'EqPreset')
            MicEnhancements = [ordered]@{
                EndpointGuid = $capGuid
                EndpointName = $capName
                DisableSysFx = (Get-RegValueSnapshot -Path $fxPs -Name $script:DisableSysFxName)
            }
        }
        $json = ConvertTo-Json -InputObject $backup -Depth 6
        $utf8NoBom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false
        [System.IO.File]::WriteAllText($BackupPath, $json, $utf8NoBom)
        if (-not (Test-Path -LiteralPath $BackupPath)) {
            Add-Result 'FAIL' 'Backup file was not written; aborting modifications.'
            return $false
        }
        Add-Result 'SET' ('Created rollback backup: ' + $BackupPath)
        $script:BackupReady = $true
        return $true
    } catch {
        Add-Result 'FAIL' ('Backup failed; aborting modifications: ' + $_.Exception.Message)
        return $false
    }
}

function Invoke-AudioRestore {
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-Restore requires Administrator privileges. Re-run from an elevated PowerShell.'
        return
    }
    if (-not (Test-Path -LiteralPath $BackupPath)) {
        Add-Result 'FAIL' ('Backup file not found: ' + $BackupPath)
        return
    }
    $b = $null
    try {
        $rawJson = Get-Content -LiteralPath $BackupPath -Raw -ErrorAction Stop
        $b = ConvertFrom-Json -InputObject $rawJson -ErrorAction Stop
    } catch {
        Add-Result 'FAIL' ('Backup JSON parse failed: ' + $_.Exception.Message)
        return
    }
    Add-Result 'INFO' ('Restoring audio settings from: ' + $BackupPath)
    foreach ($regName in @('SwapLR', 'EqPreset')) {
        $snap = Get-SnapField -Snap $b -Name $regName -Default $null
        if ($null -eq $snap) {
            Add-Result 'SKIP' ('Backup has no ' + $regName + ' snapshot.')
            continue
        }
        try {
            $r = Restore-RegValueSnapshot -Path $script:AudioParamsKeyPs -Name $regName -Snap $snap
            if ($r -eq 'SET') {
                Add-Result 'SET' ('Restored ' + $regName + ' to original state: ' + (Format-SnapshotBrief -Snap $snap))
            } elseif ($r -eq 'NOOP') {
                Add-Result 'OK' ($regName + ' already matches original state: ' + (Format-SnapshotBrief -Snap $snap))
            } else {
                Add-Result 'WARN' ('Could not restore ' + $regName + ' (kind=' + [string](Get-SnapField -Snap $snap -Name 'Kind' -Default '') + ').')
            }
        } catch {
            Add-Result 'FAIL' ('Restore ' + $regName + ' failed: ' + $_.Exception.Message)
        }
    }
    $mic = Get-SnapField -Snap $b -Name 'MicEnhancements' -Default $null
    if ($null -eq $mic) {
        Add-Result 'SKIP' 'Backup has no MicEnhancements snapshot.'
        return
    }
    $eg = [string](Get-SnapField -Snap $mic -Name 'EndpointGuid' -Default '')
    $snapFx = Get-SnapField -Snap $mic -Name 'DisableSysFx' -Default $null
    if ([string]::IsNullOrEmpty($eg) -or $null -eq $snapFx) {
        Add-Result 'SKIP' 'Backup has no default-capture FxProperties snapshot.'
        return
    }
    $fxPath = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\' + $eg + '\FxProperties'
    try {
        $r = Restore-RegValueSnapshot -Path $fxPath -Name $script:DisableSysFxName -Snap $snapFx
        if ($r -eq 'SET') {
            Add-Result 'SET' ('Restored audio enhancements switch on capture endpoint ' + $eg + ': ' + (Format-SnapshotBrief -Snap $snapFx))
        } elseif ($r -eq 'NOOP') {
            Add-Result 'OK' 'Audio enhancements switch already matches original state.'
        } else {
            Add-Result 'WARN' ('Could not restore audio enhancements switch (kind=' + [string](Get-SnapField -Snap $snapFx -Name 'Kind' -Default '') + ').')
        }
    } catch {
        Add-Result 'FAIL' ('Restore mic enhancements failed: ' + $_.Exception.Message)
    }
}

function Set-SysFxEnabledValue {
    param([string]$Path, [string]$Name, [int]$NewValue, [string]$OriginalKind)
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force -ErrorAction Stop | Out-Null
    }
    if ($OriginalKind -eq 'Binary') {
        $bytes = [BitConverter]::GetBytes([int]$NewValue)
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([byte[]]$bytes) -PropertyType Binary -Force -ErrorAction Stop | Out-Null
    } else {
        New-ItemProperty -LiteralPath $Path -Name $Name -Value ([int]$NewValue) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
    }
}

# ---------------------------------------------------------------------------
# Actions
# ---------------------------------------------------------------------------

function Invoke-TestSwapLR {
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-TestSwapLR requires Administrator privileges (writes HKLM\...\CaihongAudio\Parameters\SwapLR).'
        return
    }
    Add-Result 'INFO' 'SwapLR test: cycling 0 -> 1 -> 0 with short pauses between steps.'
    if ($TestTones) {
        Add-Result 'INFO' 'Test tones enabled: Left-only 523 Hz then Right-only 784 Hz at each step. Set a comfortable volume first.'
    }
    $orig = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'SwapLR'
    if ($orig.Exists) {
        Add-Result 'INFO' ('Current SwapLR = ' + [string]$orig.Value)
    } else {
        Add-Result 'INFO' 'SwapLR is not set yet (default 0).'
    }
    if (-not (Ensure-AudioBackup)) { return }
    $failed = $false
    try {
        foreach ($step in @(0, 1, 0)) {
            if (-not (Test-Path -LiteralPath $script:AudioParamsKeyPs)) {
                New-Item -Path $script:AudioParamsKeyPs -Force -ErrorAction Stop | Out-Null
            }
            New-ItemProperty -LiteralPath $script:AudioParamsKeyPs -Name 'SwapLR' -Value ([int]$step) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
            $rb = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'SwapLR'
            $rbTxt = 'missing'
            if ($rb.Exists -and $null -ne $rb.Value) { $rbTxt = [string]$rb.Value }
            Add-Result 'SET' ('SwapLR = ' + [string]$step + ' (readback=' + $rbTxt + ')')
            if ((-not $rb.Exists) -or ([int]$rb.Value -ne $step)) {
                $failed = $true
                break
            }
            if ($TestTones) {
                Add-Result 'INFO' ('SwapLR=' + [string]$step + ': playing Left 523 Hz ...')
                $okL = Play-TestTone -FrequencyHz 523 -Channel 'Left' -DurationMs 450
                if (-not $okL) { Add-Result 'WARN' 'Tone playback failed (SoundPlayer or default render endpoint unavailable).' }
                Start-Sleep -Milliseconds 120
                Add-Result 'INFO' ('SwapLR=' + [string]$step + ': playing Right 784 Hz ...')
                $okR = Play-TestTone -FrequencyHz 784 -Channel 'Right' -DurationMs 450
                if (-not $okR) { Add-Result 'WARN' 'Tone playback failed (SoundPlayer or default render endpoint unavailable).' }
                Start-Sleep -Milliseconds 150
            } else {
                Start-Sleep -Milliseconds 250
            }
        }
    } catch {
        Add-Result 'FAIL' ('-TestSwapLR failed: ' + $_.Exception.Message)
        $failed = $true
    }
    if ($failed) {
        try {
            New-ItemProperty -LiteralPath $script:AudioParamsKeyPs -Name 'SwapLR' -Value 0 -PropertyType DWord -Force -ErrorAction Stop | Out-Null
        } catch {
        }
        Add-Result 'WARN' 'SwapLR test hit an error; attempted to leave SwapLR = 0.'
        return
    }
    $final = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'SwapLR'
    if ($final.Exists -and [int]$final.Value -eq 0) {
        Add-Result 'OK' 'SwapLR cycle complete: 0 -> 1 -> 0 (final value 0).'
    } else {
        Add-Result 'FAIL' 'SwapLR final verification failed (expected 0).'
    }
    if ($TestTones) {
        Add-Result 'INFO' 'Compare the Left/Right tone position between the SwapLR=0 and SwapLR=1 steps. If position did not change, the installed CaihongAudio build may cache SwapLR at device start (disable/re-enable the audio device or reboot) or may not read Parameters yet.'
    }
}

function Invoke-SetEq {
    param([int]$Preset)
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-SetEq requires Administrator privileges (writes HKLM\...\CaihongAudio\Parameters\EqPreset).'
        return
    }
    $name = [string]$script:EqNames[$Preset]
    $cur = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'EqPreset'
    if ($cur.Exists -and [int]$cur.Value -eq $Preset) {
        Add-Result 'OK' ('EqPreset already = ' + [string]$Preset + ' (' + $name + '); no change needed.')
        return
    }
    if (-not (Ensure-AudioBackup)) { return }
    try {
        if (-not (Test-Path -LiteralPath $script:AudioParamsKeyPs)) {
            New-Item -Path $script:AudioParamsKeyPs -Force -ErrorAction Stop | Out-Null
        }
        New-ItemProperty -LiteralPath $script:AudioParamsKeyPs -Name 'EqPreset' -Value ([int]$Preset) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
        $rb = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'EqPreset'
        if ($rb.Exists -and [int]$rb.Value -eq $Preset) {
            Add-Result 'SET' ('EqPreset = ' + [string]$Preset + ' (' + $name + ') written and verified.')
            Add-Result 'INFO' 'EqPreset applies when CaihongAudio (re)opens a stream/DSP; stop and restart playback (or reload the audio device) if the current stream keeps the old preset.'
        } else {
            Add-Result 'FAIL' 'EqPreset readback verification failed.'
        }
    } catch {
        Add-Result 'FAIL' ('-SetEq failed: ' + $_.Exception.Message)
    }
}

function Invoke-EnableMicEnhancements {
    if (-not $script:IsAdmin) {
        Add-Result 'FAIL' '-EnableMicEnhancements requires Administrator privileges (writes the endpoint FxProperties value).'
        return
    }
    $dc = $script:DefaultCapture
    if ($null -eq $dc -or (-not [bool]$dc.Found) -or [string]::IsNullOrEmpty([string]$dc.Guid)) {
        Add-Result 'FAIL' 'Cannot enable mic enhancements: default capture endpoint could not be resolved.'
        return
    }
    $fxPs = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\' + [string]$dc.Guid + '\FxProperties'
    $cur = Get-DwordLikeValue -Path $fxPs -Name $script:DisableSysFxName
    if (-not $cur.Exists) {
        Add-Result 'OK' 'Default capture endpoint already has audio enhancements enabled (Disable_SysFx unset). No change needed.'
        return
    }
    if ([int]$cur.Value -eq 0) {
        Add-Result 'OK' 'Default capture endpoint already has audio enhancements enabled (Disable_SysFx = 0). No change needed.'
        return
    }
    if (-not (Ensure-AudioBackup)) { return }
    try {
        Set-SysFxEnabledValue -Path $fxPs -Name $script:DisableSysFxName -NewValue 0 -OriginalKind ([string]$cur.Kind)
        $after = Get-DwordLikeValue -Path $fxPs -Name $script:DisableSysFxName
        if ($after.Exists -and [int]$after.Value -eq 0) {
            Add-Result 'SET' ('Enabled Windows audio enhancements on default capture endpoint "' + [string]$dc.Name + '" (Disable_SysFx ' + [string]$cur.Value + ' -> 0, kind=' + [string]$cur.Kind + ').')
            Add-Result 'INFO' 'New audio streams pick this up immediately; if a capture stream still sees old processing, restart Windows Audio (audiosrv) or disable/re-enable the capture device.'
        } else {
            Add-Result 'FAIL' 'Failed to verify Disable_SysFx = 0 after writing.'
        }
    } catch {
        Add-Result 'FAIL' ('-EnableMicEnhancements failed: ' + $_.Exception.Message)
    }
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

$script:IsAdmin = Test-IsAdmin

$actionBits = @()
if ($TestSwapLR) { $actionBits += 'TestSwapLR' }
if ($SetEq -ge 0) { $actionBits += ('SetEq=' + [string]$SetEq) }
if ($EnableMicEnhancements) { $actionBits += 'EnableMicEnhancements' }
if ($Restore) { $actionBits = @('Restore') }
$modeText = 'AUDIT (read-only)'
if ($actionBits.Count -gt 0) { $modeText = 'ACTION [' + ($actionBits -join ', ') + ']' }

Write-Section '1. Environment'
Add-Result 'INFO' ('Script: VerifyBluetoothHfpAndAudio.ps1 | Mode: ' + $modeText)
$osCaption = ''
$osVersion = ''
$osBuild = ''
$osArch = ''
try {
    $os = Get-CimInstance -ClassName Win32_OperatingSystem -ErrorAction Stop
    $osCaption = [string]$os.Caption
    $osVersion = [string]$os.Version
    $osBuild = [string]$os.BuildNumber
    $osArch = [string]$os.OSArchitecture
} catch {
}
Add-Result 'INFO' ('Computer: ' + [string]$env:COMPUTERNAME + ' | User: ' + [string]$env:USERNAME + ' | Admin: ' + [string]$script:IsAdmin)
Add-Result 'INFO' ('OS: ' + $osCaption + ' | Version ' + $osVersion + ' | Build ' + $osBuild + ' | ' + $osArch)
try {
    if ($PSVersionTable -and $PSVersionTable.PSVersion) {
        Add-Result 'INFO' ('PowerShell: ' + [string]$PSVersionTable.PSVersion.ToString())
    }
} catch {
}
Add-Result 'INFO' ('Rollback backup path: ' + $BackupPath)

Write-Section '2. CaihongAudio Driver, Service and Parameters'
$allPnp = @(Get-AllPnpEntities)
$audioNodes = @($allPnp | Where-Object {
    $nodeId = [string]$_.PNPDeviceID
    ($nodeId -like 'ACPI\CAIH0005*') -or ($nodeId -like 'ROOT\CAIHAUD*') -or ([string]$_.Service -eq 'CaihongAudio')
})
if ($audioNodes.Count -eq 0) {
    Add-Result 'FAIL' 'CaihongAudio PnP device not found (expected ACPI\CAIH0005 or ROOT\CAIHAUD).'
} else {
    foreach ($n in $audioNodes) {
        $inst = [string]$n.PNPDeviceID
        $ver = Get-PnpDriverVersion -InstanceId $inst
        if ([string]::IsNullOrEmpty($ver)) { $ver = 'unknown' }
        $st = [string]$n.Status
        $prob = [int]$n.ConfigManagerErrorCode
        $line = 'PnP: ' + [string]$n.Name + ' | Instance=' + $inst + ' | Status=' + $st + ' | Problem=' + [string]$prob + ' | DriverVersion=' + $ver
        if ($st -eq 'OK' -and $prob -eq 0) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'FAIL' $line
        }
    }
}
$svc = Get-ServiceOrDriverInfo -Name 'CaihongAudio'
if ($svc.Exists) {
    $svcLine = 'Service: CaihongAudio (' + $svc.Kind + ') | State=' + $svc.State + ' | StartMode=' + $svc.StartMode + ' | Path=' + $svc.PathName
    if ($svc.State -eq 'Running') {
        Add-Result 'OK' $svcLine
    } else {
        Add-Result 'WARN' $svcLine
    }
} else {
    Add-Result 'FAIL' 'Service: CaihongAudio is not registered.'
}
$sysDrv = Join-Path (Join-Path (Get-SystemRootSafe) 'System32') 'drivers\CaihongAudio.sys'
if (Test-Path -LiteralPath $sysDrv) {
    $fv = ''
    try { $fv = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($sysDrv).FileVersion } catch { }
    $it = Get-Item -LiteralPath $sysDrv -ErrorAction SilentlyContinue
    $sz = '?'
    $mt = '?'
    if ($null -ne $it) {
        $sz = [string]$it.Length
        $mt = $it.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
    }
    Add-Result 'INFO' ('Binary: ' + $sysDrv + ' | FileVersion=' + $fv + ' | Size=' + $sz + ' | Modified=' + $mt)
} else {
    Add-Result 'WARN' ('Driver binary not found: ' + $sysDrv)
}
if (Test-Path -LiteralPath $script:AudioParamsKeyPs) {
    Add-Result 'INFO' ('Parameters key: HKLM\' + $script:AudioParamsKeyRel)
} else {
    Add-Result 'WARN' ('Parameters key missing: HKLM\' + $script:AudioParamsKeyRel + ' (driver defaults apply; -TestSwapLR / -SetEq will create it)')
}
$swapSnap = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'SwapLR'
if ($swapSnap.Exists -and $null -ne $swapSnap.Value) {
    $sv = [int]$swapSnap.Value
    $sMeaning = 'normal L/R'
    if ($sv -eq 1) { $sMeaning = 'swapped L/R' }
    Add-Result 'INFO' ('SwapLR = ' + [string]$sv + ' (' + $sMeaning + ') [' + [string]$swapSnap.Kind + ']')
} else {
    Add-Result 'WARN' 'SwapLR = (not set; driver default 0 = normal L/R). Installed CaihongAudio may not expose Parameters\SwapLR yet.'
}
$eqSnap = Get-DwordLikeValue -Path $script:AudioParamsKeyPs -Name 'EqPreset'
if ($eqSnap.Exists -and $null -ne $eqSnap.Value) {
    $ev = [int]$eqSnap.Value
    $eName = 'Unknown'
    if ($ev -ge 0 -and $ev -lt $script:EqNames.Count) { $eName = [string]$script:EqNames[$ev] }
    Add-Result 'INFO' ('EqPreset = ' + [string]$ev + ' (' + $eName + ') [' + [string]$eqSnap.Kind + ']')
} else {
    Add-Result 'WARN' 'EqPreset = (not set; driver default 0 = Balanced). Installed CaihongAudio may not expose Parameters\EqPreset yet.'
}

Write-Section '3. CaihongAudio Endpoints (6-Speaker Render / Dual-Mic Capture)'
$renderList = @(Get-AudioEndpointList -Flow 'Render')
$captureList = @(Get-AudioEndpointList -Flow 'Capture')
$caiRender = @($renderList | Where-Object { $_.IsCaihong })
$caiCap = @($captureList | Where-Object { $_.IsCaihong })
if ($caiRender.Count -eq 0) {
    Add-Result 'FAIL' '6-speaker render endpoint not found in MMDevices\Audio\Render (CaihongAudio is not enumerated).'
} else {
    foreach ($ep in $caiRender) {
        $stateTxt = Get-EndpointStateText -State $ep.State
        $fmtTxt = Format-AudioFormatText -Format $ep.Format
        $line = 'Render: ' + [string]$ep.Friendly + ' | State=' + $stateTxt + ' | ' + $fmtTxt + ' | Guid=' + [string]$ep.Guid
        if ($ep.State -eq 1) {
            Add-Result 'OK' ('6-speaker ' + $line)
        } else {
            Add-Result 'WARN' $line
        }
    }
}
if ($caiCap.Count -eq 0) {
    Add-Result 'FAIL' 'Dual-mic capture endpoint not found in MMDevices\Audio\Capture (CaihongAudio is not enumerated).'
} else {
    foreach ($ep in $caiCap) {
        $stateTxt = Get-EndpointStateText -State $ep.State
        $fmtTxt = Format-AudioFormatText -Format $ep.Format
        $line = 'Capture: ' + [string]$ep.Friendly + ' | State=' + $stateTxt + ' | ' + $fmtTxt + ' | Guid=' + [string]$ep.Guid
        if ($ep.State -eq 1) {
            Add-Result 'OK' ('Dual-mic ' + $line)
        } else {
            Add-Result 'WARN' $line
        }
        if ($null -ne $ep.Format -and $ep.Format.Channels -ne 2) {
            Add-Result 'INFO' ('Capture endpoint registry format reports ' + [string]$ep.Format.Channels + ' channel(s); verify driver channel layout if dual-mic stereo is expected.')
        }
    }
}
$defRenderId = Get-DefaultEndpointId -DataFlow 0 -Role 0
if (-not [string]::IsNullOrEmpty($defRenderId)) {
    $defRenderEp = Get-EndpointByEndpointId -List $renderList -EndpointId $defRenderId
    if ($null -ne $defRenderEp) {
        $drTag = 'non-CaihongAudio'
        if ($defRenderEp.IsCaihong) { $drTag = 'CaihongAudio' }
        if ($defRenderEp.IsBluetooth) { $drTag = 'Bluetooth' }
        Add-Result 'INFO' ('Default render endpoint (Console): ' + [string]$defRenderEp.Friendly + ' | State=' + (Get-EndpointStateText -State $defRenderEp.State) + ' | ' + (Format-AudioFormatText -Format $defRenderEp.Format) + ' | ' + $drTag)
    } else {
        Add-Result 'INFO' ('Default render endpoint (Console) id: ' + $defRenderId)
    }
} elseif (-not $script:AudioComOk) {
    Add-Result 'INFO' ('Default render endpoint COM probe unavailable: ' + $script:AudioComError)
}
foreach ($ep in $renderList) {
    if ((-not $ep.IsCaihong) -and $ep.State -eq 1) {
        Add-Result 'INFO' ('Other active render endpoint: ' + [string]$ep.Friendly + ' | ' + (Format-AudioFormatText -Format $ep.Format))
    }
}
foreach ($ep in $captureList) {
    if ((-not $ep.IsCaihong) -and (-not $ep.IsBluetooth) -and $ep.State -eq 1) {
        Add-Result 'INFO' ('Other active capture endpoint: ' + [string]$ep.Friendly)
    }
}

Write-Section '4. Bluetooth A2DP / HFP Services, Devnodes and Endpoints'
$btServices = @(
    @{ Name = 'BTAGService'; Label = 'Bluetooth Audio Gateway Service (HFP AG)'; Required = $true },
    @{ Name = 'bthserv'; Label = 'Bluetooth Support Service'; Required = $true },
    @{ Name = 'BthHFSrv'; Label = 'Bluetooth Hands-Free Service (if present)'; Required = $false },
    @{ Name = 'BthA2dp'; Label = 'Bluetooth Audio Render Service / A2DP driver'; Required = $true },
    @{ Name = 'BthAvctpSvc'; Label = 'AVCTP Service (AVRCP)'; Required = $false },
    @{ Name = 'BthHFEnum'; Label = 'Bluetooth Hands-Free Enumerator driver'; Required = $false },
    @{ Name = 'BthEnum'; Label = 'Bluetooth Enumerator driver'; Required = $true }
)
foreach ($def in $btServices) {
    $si = Get-ServiceOrDriverInfo -Name $def.Name
    if ($si.Exists) {
        $line = [string]$def.Name + ' [' + [string]$def.Label + '] (' + $si.Kind + '): State=' + $si.State + ' | StartMode=' + $si.StartMode
        if ($si.State -eq 'Running') {
            Add-Result 'OK' $line
        } elseif ($si.Kind -eq 'Driver') {
            Add-Result 'INFO' ($line + ' | demand-loaded kernel driver (loads when a matching Bluetooth audio device connects)')
        } elseif ([bool]$def.Required) {
            Add-Result 'WARN' ($line + ' | stopped; Bluetooth audio may be unavailable while the radio/service is off')
        } else {
            Add-Result 'INFO' ($line + ' | present (on-demand)')
        }
    } else {
        if ([bool]$def.Required) {
            Add-Result 'WARN' ([string]$def.Name + ' (' + [string]$def.Label + '): NOT INSTALLED on this Windows image')
        } else {
            Add-Result 'INFO' ([string]$def.Name + ' (' + [string]$def.Label + '): not present')
        }
    }
}
$drvDir = Join-Path (Get-SystemRootSafe) 'System32\drivers'
$drvFiles = @(
    @{ File = 'BthA2dp.sys'; Label = 'Bluetooth A2DP audio driver'; Required = $true },
    @{ File = 'BthHfEnum.sys'; Label = 'Bluetooth Hands-Free Enumerator (BTHHFENUM)'; Required = $false },
    @{ File = 'BthEnum.sys'; Label = 'Bluetooth Enumerator'; Required = $true },
    @{ File = 'BthHFSrv.sys'; Label = 'Bluetooth Hands-Free Service driver (if present)'; Required = $false }
)
foreach ($df in $drvFiles) {
    $p = Join-Path $drvDir $df.File
    if (Test-Path -LiteralPath $p) {
        $fv = ''
        try { $fv = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($p).FileVersion } catch { }
        $it = Get-Item -LiteralPath $p -ErrorAction SilentlyContinue
        $sz = '?'
        if ($null -ne $it) { $sz = [string]$it.Length }
        Add-Result 'OK' ('Driver file: ' + $df.File + ' | ' + $df.Label + ' | Version=' + $fv + ' | Size=' + $sz)
    } else {
        if ([bool]$df.Required) {
            Add-Result 'WARN' ('Driver file missing: ' + $df.File + ' (' + $df.Label + ')')
        } else {
            Add-Result 'INFO' ('Driver file not present: ' + $df.File + ' (' + $df.Label + ')')
        }
    }
}
$btTransport = @($allPnp | Where-Object {
    $tId = [string]$_.PNPDeviceID
    ($tId -like 'ACPI\CAIH0007*') -or ($tId -like 'ACPI\QCOM85B0*') -or ($tId -like 'ROOT\CAIHBT*') -or ([string]$_.Service -eq 'QcomBt7850')
})
if ($btTransport.Count -gt 0) {
    foreach ($n in $btTransport) {
        $inst = [string]$n.PNPDeviceID
        $ver = Get-PnpDriverVersion -InstanceId $inst
        if ([string]::IsNullOrEmpty($ver)) { $ver = 'unknown' }
        $line = 'BT transport: ' + [string]$n.Name + ' | Instance=' + $inst + ' | Status=' + [string]$n.Status + ' | Problem=' + [string]$n.ConfigManagerErrorCode + ' | DriverVersion=' + $ver
        if (([string]$n.Status -eq 'OK') -and ([int]$n.ConfigManagerErrorCode -eq 0)) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'WARN' $line
        }
    }
} else {
    Add-Result 'INFO' 'QcomBt7850 transport device not found (a generic Bluetooth radio may be in use).'
}
$btAudioNodes = @($allPnp | Where-Object {
    $btId = [string]$_.PNPDeviceID
    $isNode = $false
    if ($btId -like 'BTHHFENUM\*') {
        $isNode = $true
    } elseif ($btId -like 'BTHENUM\*') {
        if ($btId -match '(?i)000011(08|0[abcd]|0[ef]|1[12ef])') {
            $isNode = $true
        } else {
            $nt = [string]$_.Name + ' ' + [string]$_.Service
            if ($nt -match '(?i)A2DP|Hands-?free|Headset|Headphone|Stereo|Audio|Speaker|HFP|HSP') { $isNode = $true }
        }
    }
    $isNode
})
if ($btAudioNodes.Count -eq 0) {
    Add-Result 'INFO' 'No BTHHFENUM / BTHENUM Bluetooth audio PnP nodes found (no paired/connected Bluetooth audio device, or Bluetooth radio is off).'
} else {
    Add-Result 'INFO' ('Bluetooth audio PnP nodes found: ' + [string]$btAudioNodes.Count + ' (BTHHFENUM = HFP hands-free audio enumerator, BTHENUM = A2DP/HFP service nodes).')
    foreach ($n in $btAudioNodes) {
        $btId = [string]$n.PNPDeviceID
        $st = [string]$n.Status
        $prob = [int]$n.ConfigManagerErrorCode
        $line = [string]$n.Name + ' | Instance=' + $btId + ' | Service=' + [string]$n.Service + ' | Status=' + $st + ' | Problem=' + [string]$prob
        if ($st -eq 'OK' -and $prob -eq 0) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'WARN' $line
        }
    }
}
$btEndpoints = @()
foreach ($ep in $renderList) { if ($ep.IsBluetooth) { $btEndpoints += $ep } }
foreach ($ep in $captureList) { if ($ep.IsBluetooth) { $btEndpoints += $ep } }
if ($btEndpoints.Count -eq 0) {
    Add-Result 'INFO' 'No Bluetooth audio endpoints present in MMDevices (no paired/connected Bluetooth headset or speaker on this profile).'
} else {
    $activeBt = 0
    foreach ($ep in $btEndpoints) {
        $stateTxt = Get-EndpointStateText -State $ep.State
        $connTxt = 'inactive'
        if ($ep.State -eq 1) {
            $connTxt = 'connected/active'
            $activeBt++
        } elseif ($ep.State -eq 4 -or $ep.State -eq 8) {
            $connTxt = 'paired, not connected'
        } elseif ($ep.State -eq 2) {
            $connTxt = 'disabled'
        }
        $line = 'BT ' + [string]$ep.Flow + ': ' + [string]$ep.Friendly + ' | State=' + $stateTxt + ' (' + $connTxt + ') | ' + (Format-AudioFormatText -Format $ep.Format) + ' | Guid=' + [string]$ep.Guid
        if ($ep.State -eq 1) {
            Add-Result 'OK' $line
        } else {
            Add-Result 'INFO' $line
        }
    }
    Add-Result 'INFO' ('Bluetooth audio endpoint summary: ' + [string]$btEndpoints.Count + ' total, ' + [string]$activeBt + ' active/connected.')
}

Write-Section '5. Default Capture Endpoint / Audio Enhancements / Mic Noise Suppression'
$script:DefaultCapture = Resolve-DefaultCaptureEndpoint
$sysfxVal = @{ Exists = $false; Kind = ''; Value = $null }
if (-not [bool]$script:DefaultCapture.Found) {
    Add-Result 'FAIL' 'Default capture endpoint could not be resolved (COM probe and MMDevices fallback both failed).'
    if (-not [string]::IsNullOrEmpty($script:AudioComError)) {
        Add-Result 'INFO' ('COM probe error: ' + $script:AudioComError)
    }
} else {
    $dc = $script:DefaultCapture
    $epStateTxt = 'Unknown'
    $epFmtTxt = 'Format=unknown'
    $dcStatus = 'OK'
    if ($null -ne $dc.Endpoint) {
        $epStateTxt = Get-EndpointStateText -State $dc.Endpoint.State
        $epFmtTxt = Format-AudioFormatText -Format $dc.Endpoint.Format
        if ($dc.Endpoint.State -ne 1) { $dcStatus = 'WARN' }
    }
    Add-Result $dcStatus ('Default capture endpoint: ' + [string]$dc.Name + ' | State=' + $epStateTxt + ' | ' + $epFmtTxt + ' | Guid=' + [string]$dc.Guid)
    Add-Result 'INFO' ('Resolved via: ' + [string]$dc.Source)
    if ($null -ne $dc.Endpoint) {
        if ($dc.Endpoint.IsCaihong) {
            Add-Result 'OK' 'Default capture endpoint is the CaihongAudio dual-mic array.'
        } else {
            Add-Result 'INFO' 'Default capture endpoint is NOT CaihongAudio (for example a Bluetooth headset mic is currently selected as default).'
        }
    }
    $fxPs = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Capture\' + [string]$dc.Guid + '\FxProperties'
    Add-Result 'INFO' ('FxProperties key: ' + $fxPs)
    $fxRows = @(Get-FxPropertyRows -Path $fxPs)
    $sysfxVal = Get-DwordLikeValue -Path $fxPs -Name $script:DisableSysFxName
    if ($fxRows.Count -eq 0) {
        Add-Result 'INFO' 'FxProperties has no values (or key is missing) -> Windows default: Audio enhancements ENABLED (Disable_SysFx unset).'
    } else {
        foreach ($r in $fxRows) {
            $note = ''
            if ([string]$r.Name -ieq $script:DisableSysFxName) {
                $note = ' <- PKEY_AudioEndpoint_Disable_SysFx (1 = audio enhancements OFF, 0/unset = ON)'
            }
            Add-Result 'INFO' ('FxProperties: ' + [string]$r.Name + ' = ' + [string]$r.Text + ' (' + [string]$r.Kind + ')' + $note)
        }
    }
    if (-not $sysfxVal.Exists) {
        Add-Result 'OK' 'Audio enhancements / mic noise suppression pipeline: ENABLED (Disable_SysFx unset; Windows default is enabled).'
    } elseif ([int]$sysfxVal.Value -eq 0) {
        Add-Result 'OK' 'Audio enhancements / mic noise suppression pipeline: ENABLED (Disable_SysFx = 0).'
    } elseif ([int]$sysfxVal.Value -eq 1) {
        Add-Result 'WARN' 'Audio enhancements / mic noise suppression pipeline: DISABLED (Disable_SysFx = 1). Run -EnableMicEnhancements (elevated) to re-enable standard Windows enhancements.'
    } else {
        Add-Result 'WARN' ('Audio enhancements switch has unexpected value ' + [string]$sysfxVal.Value + ' (Disable_SysFx).')
    }
    $fxSlotCount = 0
    foreach ($r in $fxRows) {
        if ([string]$r.Name -like '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}*') { $fxSlotCount++ }
    }
    Add-Result 'INFO' ('System-effect APO slots bound on this endpoint: ' + [string]$fxSlotCount + ' PKEY_FX_* value(s) ({d04e05a6-594b-4fb6-a80d-01af5eed7d1d}). Mic noise suppression / AEC / AGC run inside this APO pipeline only while audio enhancements are enabled above.')
}
Test-MicConsent

Write-Section '6. Actions / Restore'
if ($Restore) {
    if ($TestSwapLR -or ($SetEq -ge 0) -or $EnableMicEnhancements) {
        Add-Result 'INFO' 'Restore mode: other action switches are ignored.'
    }
    Invoke-AudioRestore
} else {
    if ($TestTones -and (-not $TestSwapLR)) {
        Add-Result 'SKIP' '-TestTones only has an effect together with -TestSwapLR.'
    }
    if ($TestSwapLR) { Invoke-TestSwapLR }
    if ($SetEq -ge 0) { Invoke-SetEq -Preset $SetEq }
    if ($EnableMicEnhancements) { Invoke-EnableMicEnhancements }
    if ((-not $TestSwapLR) -and ($SetEq -lt 0) -and (-not $EnableMicEnhancements)) {
        Add-Result 'SKIP' 'Audit-only mode: no registry values were modified.'
    }
}

Write-Section '7. Summary'
Add-Result 'INFO' ('Result: OK=' + [string]$script:Counts['OK'] + ' SET=' + [string]$script:Counts['SET'] + ' WARN=' + [string]$script:Counts['WARN'] + ' FAIL=' + [string]$script:Counts['FAIL'] + ' INFO=' + [string]$script:Counts['INFO'] + ' SKIP=' + [string]$script:Counts['SKIP'])
Add-Result 'INFO' ('Mode: ' + $modeText + ' | Rollback backup: ' + $BackupPath)
if ($script:Counts['FAIL'] -gt 0) {
    Write-Host '[FAIL] One or more checks failed. Review the [FAIL]/[WARN] lines above.'
    exit 1
}
Write-Host '[ OK ] Verification finished without hard failures.'
exit 0
