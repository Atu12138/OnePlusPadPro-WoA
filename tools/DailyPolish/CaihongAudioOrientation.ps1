<#
.SYNOPSIS
    Lightweight, strictly non-destructive user-mode orientation + stereo helper
    for OnePlus Pad Pro (caihong / OPD2404).

.DESCRIPTION
    Monitors Windows.Devices.Sensors.SimpleOrientationSensor (0 deg normal
    landscape vs 180 deg inverted landscape), prints orientation-change events
    and reports the default WASAPI render endpoint (mix format, channel count,
    master/L/R scalar volumes, stereo balance delta, physical speaker mask,
    instantaneous peak meter) plus optional EQ preset guidance.

    Strict non-destructive guarantee:
      - Never calls any WASAPI Set* method (volume, balance, mute are read-only).
      - Never writes registry, powercfg, audio policy or CaihongAudio driver ACDB.
      - Never requires Administrator.
      - Only writes an append-only text log file under
        %LOCALAPPDATA%\CaihongDailyPolish\CaihongAudioOrientation.log (or -LogPath).
      - -TestTone (off by default) creates a temporary WAV in %TEMP%, plays
        Left 523Hz -> Right 784Hz -> Both 440Hz via winmm PlaySound, deletes it.

    Orientation notes (OPD2404):
      - Landscape 0 deg   : normal orientation, top-down speaker ends align L/R.
      - Landscape 180 deg : inverted landscape; physical left/right speaker ends
                            appear swapped relative to the viewer. This helper
                            only logs advisory guidance; it never swaps channels
                            or modifies audio DSP.
      - SimpleOrientationSensor availability depends on Windows sensor platform
        mapping; QcomSensors v3.0.1.0 currently exposes ALS (ACPI\CAIH0008) +
        Accelerometer + Gyroscope. If SimpleOrientationSensor is unavailable or
        returns null, the helper logs a WARN and gracefully continues with
        read-only audio reporting.

.PARAMETER Once
    Sample once: print orientation, WASAPI endpoint report, preset guidance,
    then exit 0 (still honors -TestTone if supplied).

.PARAMETER IntervalMs
    Orientation poll interval in milliseconds (default 1000, range 250..10000).

.PARAMETER DurationSeconds
    Stop automatically after N seconds (default 0 = run until Ctrl+C).

.PARAMETER LogPath
    Append log file path (default %LOCALAPPDATA%\CaihongDailyPolish\CaihongAudioOrientation.log).

.PARAMETER TestTone
    Play a short temp stereo channel-orientation check tone (Left 523Hz,
    Right 784Hz, Both 440Hz). Off by default; temporary file is deleted.

.PARAMETER Preset
    Select EQ preset guidance text: Balanced (default), Voice, Media, Night.
    Documentation only; no driver/system audio setting is changed.

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\CaihongAudioOrientation.ps1 -Once

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\CaihongAudioOrientation.ps1 -DurationSeconds 30 -TestTone -Preset Media
#>
[CmdletBinding()]
param(
    [switch]$Once,
    [ValidateRange(250, 10000)]
    [int]$IntervalMs = 1000,
    [ValidateRange(0, 86400)]
    [int]$DurationSeconds = 0,
    [string]$LogPath = '',
    [switch]$TestTone,
    [ValidateSet('Balanced', 'Voice', 'Media', 'Night')]
    [string]$Preset = 'Balanced'
)

$ErrorActionPreference = 'Continue'

$script:OrientationSensor = $null
$script:OrientationApi = 'Unavailable'
$script:AudioInteropOk = $false

$script:Presets = @{
    Balanced = @{
        Title = 'Balanced (default)'
        UseCase = 'General media/browsing; reference flat response matching CaihongAudio 6x AW88261 / AudioReach Secondary TDM.'
        Bands = @(
            'Low (<120 Hz): 0 dB',
            'Mid (200 Hz - 2 kHz): 0 dB',
            'High (>6 kHz): 0 dB'
        )
    }
    Voice = @{
        Title = 'Voice'
        UseCase = 'Meetings, voice calls, podcasts; improves speech intelligibility on tablet stereo.'
        Bands = @(
            'Low (<150 Hz): -2 dB / mild high-pass',
            'Presence (1 - 3 kHz): +2 dB',
            'Air (>7 kHz): -1 dB'
        )
    }
    Media = @{
        Title = 'Media'
        UseCase = 'Movies and music in landscape; keep 3-5 dB digital headroom to avoid AW88261 clipping.'
        Bands = @(
            'Bass (80 - 120 Hz): +2 dB',
            'Mid (500 Hz - 2 kHz): 0 dB',
            'Treble (8 - 12 kHz): +1.5 dB'
        )
    }
    Night = @{
        Title = 'Night'
        UseCase = 'Late-night low-volume listening; lowers perceived loudness peaks.'
        Bands = @(
            'Bass (<150 Hz): -4 dB',
            'Mid (500 Hz - 2 kHz): +0.5 dB',
            'Treble (>4 kHz): -3 dB'
        )
    }
}

if ([string]::IsNullOrEmpty($LogPath)) {
    if ([string]::IsNullOrEmpty($env:LOCALAPPDATA)) {
        $LogPath = Join-Path ([System.IO.Path]::GetTempPath()) 'CaihongDailyPolish\CaihongAudioOrientation.log'
    } else {
        $LogPath = Join-Path $env:LOCALAPPDATA 'CaihongDailyPolish\CaihongAudioOrientation.log'
    }
}
$script:LogPath = $LogPath

try {
    $logDir = Split-Path -Parent $script:LogPath
    if (-not [string]::IsNullOrEmpty($logDir) -and -not (Test-Path -LiteralPath $logDir)) {
        New-Item -ItemType Directory -Path $logDir -Force -ErrorAction Stop | Out-Null
    }
} catch {
    Write-Host ("[WARN] Cannot create log directory: " + $_.Exception.Message)
}

$script:CSharpSource = @'
using System;
using System.IO;
using System.Text;
using System.Runtime.InteropServices;

namespace CaihongAudioDiag {

    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    public struct PROPERTYKEY {
        public Guid fmtid;
        public uint pid;
    }

    [StructLayout(LayoutKind.Explicit, Size = 24)]
    public struct PROPVARIANT {
        [FieldOffset(0)] public ushort vt;
        [FieldOffset(8)] public IntPtr ptrVal;
        [FieldOffset(8)] public uint uintVal;
    }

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
        [PreserveSig] int OpenPropertyStore(uint access, out IPropertyStore store);
        [PreserveSig] int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        [PreserveSig] int GetState(out uint state);
    }

    [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IPropertyStore {
        [PreserveSig] int GetCount(out uint count);
        [PreserveSig] int GetAt(uint index, out PROPERTYKEY key);
        [PreserveSig] int GetValue(ref PROPERTYKEY key, out PROPVARIANT value);
        [PreserveSig] int SetValue(ref PROPERTYKEY key, ref PROPVARIANT value);
        [PreserveSig] int Commit();
    }

    [ComImport, Guid("1CB9AD4C-DBFA-4C32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IAudioClient {
        [PreserveSig] int Initialize(int shareMode, uint streamFlags, long bufferDuration, long periodicity, IntPtr format, IntPtr sessionGuid);
        [PreserveSig] int GetBufferSize(out uint frames);
        [PreserveSig] int GetStreamLatency(out long latency);
        [PreserveSig] int GetCurrentPadding(out uint frames);
        [PreserveSig] int IsFormatSupported(int shareMode, IntPtr format, out IntPtr closestMatch);
        [PreserveSig] int GetMixFormat(out IntPtr deviceFormat);
        [PreserveSig] int GetDevicePeriod(out long defaultPeriod, out long minPeriod);
        [PreserveSig] int Start();
        [PreserveSig] int Stop();
        [PreserveSig] int Reset();
        [PreserveSig] int SetEventHandle(IntPtr eventHandle);
        [PreserveSig] int GetService(ref Guid riid, [MarshalAs(UnmanagedType.Interface)] out object service);
    }

    [ComImport, Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IAudioEndpointVolume {
        [PreserveSig] int RegisterControlChangeNotify(IntPtr notify);
        [PreserveSig] int UnregisterControlChangeNotify(IntPtr notify);
        [PreserveSig] int GetChannelCount(out uint count);
        [PreserveSig] int SetMasterVolumeLevel(float levelDb, ref Guid ctx);
        [PreserveSig] int SetMasterVolumeLevelScalar(float level, ref Guid ctx);
        [PreserveSig] int GetMasterVolumeLevel(out float levelDb);
        [PreserveSig] int GetMasterVolumeLevelScalar(out float level);
        [PreserveSig] int SetChannelVolumeLevel(uint channel, float levelDb, ref Guid ctx);
        [PreserveSig] int SetChannelVolumeLevelScalar(uint channel, float level, ref Guid ctx);
        [PreserveSig] int GetChannelVolumeLevel(uint channel, out float levelDb);
        [PreserveSig] int GetChannelVolumeLevelScalar(uint channel, out float level);
        [PreserveSig] int SetMute(int mute, ref Guid ctx);
        [PreserveSig] int GetMute(out int mute);
        [PreserveSig] int GetVolumeStepInfo(out uint step, out uint stepCount);
        [PreserveSig] int VolumeStepUp(ref Guid ctx);
        [PreserveSig] int VolumeStepDown(ref Guid ctx);
        [PreserveSig] int QueryHardwareSupport(out uint mask);
        [PreserveSig] int GetVolumeRange(out float minDb, out float maxDb, out float incDb);
    }

    [ComImport, Guid("C02216F6-CA67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    internal interface IAudioMeterInformation {
        [PreserveSig] int GetPeakValue(out float peak);
        [PreserveSig] int GetMeteringChannelCount(out uint count);
        [PreserveSig] int GetChannelsPeakValues(uint count, IntPtr peaks);
        [PreserveSig] int QueryHardwareSupport(out uint mask);
    }

    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    internal class MMDeviceEnumeratorComObject { }

    public class AudioEndpointSnapshot {
        public bool Ok = false;
        public string Error = "";
        public string EndpointId = "";
        public string FriendlyName = "";
        public string DeviceDesc = "";
        public int MixTag = 0;
        public int MixChannels = 0;
        public int MixRate = 0;
        public int MixBits = 0;
        public uint MixChannelMask = 0;
        public int ChannelCount = 0;
        public float MasterScalar = -1.0f;
        public float MasterDb = 0.0f;
        public bool Muted = false;
        public bool HasMute = false;
        public float[] ChannelScalars = new float[0];
        public uint PhysicalSpeakersMask = 0;
        public bool HasPhysicalSpeakers = false;
        public bool HasMeter = false;
        public float PeakValue = -1.0f;
        public int MeterChannels = 0;
    }

    public static class AudioProbe {
        [DllImport("ole32.dll")]
        private static extern int PropVariantClear(ref PROPVARIANT pvar);

        private const uint CLSCTX_ALL = 0x17u;
        private const uint STGM_READ = 0u;

        private static string ReadStringProp(IPropertyStore store, Guid fmtid, uint pid) {
            PROPERTYKEY key = new PROPERTYKEY();
            key.fmtid = fmtid;
            key.pid = pid;
            PROPVARIANT pv = new PROPVARIANT();
            int hr = store.GetValue(ref key, out pv);
            if (hr != 0) return "";
            string s = "";
            try {
                int vt = pv.vt & 0xFFFF;
                if (vt == 31 && pv.ptrVal != IntPtr.Zero) s = Marshal.PtrToStringUni(pv.ptrVal);
                else if (vt == 30 && pv.ptrVal != IntPtr.Zero) s = Marshal.PtrToStringAnsi(pv.ptrVal);
            } finally {
                try { PropVariantClear(ref pv); } catch { }
            }
            return s == null ? "" : s;
        }

        private static bool ReadUIntProp(IPropertyStore store, Guid fmtid, uint pid, out uint value) {
            value = 0u;
            PROPERTYKEY key = new PROPERTYKEY();
            key.fmtid = fmtid;
            key.pid = pid;
            PROPVARIANT pv = new PROPVARIANT();
            int hr = store.GetValue(ref key, out pv);
            if (hr != 0) return false;
            bool ok = false;
            try {
                int vt = pv.vt & 0xFFFF;
                if (vt == 19 || vt == 3 || vt == 11) { value = pv.uintVal; ok = true; }
            } finally {
                try { PropVariantClear(ref pv); } catch { }
            }
            return ok;
        }

        public static AudioEndpointSnapshot Capture() {
            AudioEndpointSnapshot snap = new AudioEndpointSnapshot();
            IMMDeviceEnumerator enumerator = null;
            IMMDevice device = null;
            try {
                enumerator = (IMMDeviceEnumerator)new MMDeviceEnumeratorComObject();
                int hr = enumerator.GetDefaultAudioEndpoint(0, 0, out device);
                if (hr != 0 || device == null) {
                    snap.Error = "GetDefaultAudioEndpoint failed hr=0x" + hr.ToString("X8");
                    return snap;
                }
                string id = "";
                if (device.GetId(out id) == 0) snap.EndpointId = id == null ? "" : id;

                IPropertyStore store = null;
                if (device.OpenPropertyStore(STGM_READ, out store) == 0 && store != null) {
                    snap.FriendlyName = ReadStringProp(store, new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), 14u);
                    snap.DeviceDesc = ReadStringProp(store, new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), 2u);
                    uint mask = 0;
                    if (ReadUIntProp(store, new Guid("1da5d803-d492-4edd-8c23-e0c0ffee7f0e"), 3u, out mask)) {
                        snap.PhysicalSpeakersMask = mask;
                        snap.HasPhysicalSpeakers = true;
                    }
                    try { Marshal.ReleaseComObject(store); } catch { }
                }

                Guid iidClient = new Guid("1CB9AD4C-DBFA-4C32-B178-C2F568A703B2");
                object oClient = null;
                if (device.Activate(ref iidClient, CLSCTX_ALL, IntPtr.Zero, out oClient) == 0 && oClient != null) {
                    IAudioClient client = (IAudioClient)oClient;
                    IntPtr fmtPtr = IntPtr.Zero;
                    try {
                        if (client.GetMixFormat(out fmtPtr) == 0 && fmtPtr != IntPtr.Zero) {
                            byte[] raw = new byte[18];
                            Marshal.Copy(fmtPtr, raw, 0, 18);
                            snap.MixTag = (int)BitConverter.ToUInt16(raw, 0);
                            snap.MixChannels = (int)BitConverter.ToUInt16(raw, 2);
                            snap.MixRate = (int)BitConverter.ToUInt32(raw, 4);
                            snap.MixBits = (int)BitConverter.ToUInt16(raw, 14);
                            if (snap.MixTag == 0xFFFE) {
                                snap.MixChannelMask = (uint)Marshal.ReadInt32(fmtPtr, 20);
                            }
                        }
                    } finally {
                        if (fmtPtr != IntPtr.Zero) Marshal.FreeCoTaskMem(fmtPtr);
                    }
                    Marshal.ReleaseComObject(client);
                }

                Guid iidVol = new Guid("5CDF2C82-841E-4546-9722-0CF74078229A");
                object oVol = null;
                if (device.Activate(ref iidVol, CLSCTX_ALL, IntPtr.Zero, out oVol) == 0 && oVol != null) {
                    IAudioEndpointVolume vol = (IAudioEndpointVolume)oVol;
                    uint chCount = 0;
                    if (vol.GetChannelCount(out chCount) == 0 && chCount > 0) {
                        snap.ChannelCount = (int)chCount;
                        float vScalar = 0.0f;
                        if (vol.GetMasterVolumeLevelScalar(out vScalar) == 0) snap.MasterScalar = vScalar;
                        float vDb = 0.0f;
                        if (vol.GetMasterVolumeLevel(out vDb) == 0) snap.MasterDb = vDb;
                        int mute = 0;
                        if (vol.GetMute(out mute) == 0) { snap.HasMute = true; snap.Muted = (mute != 0); }
                        float[] scalars = new float[chCount];
                        for (uint i = 0; i < chCount; i++) {
                            float cs = -1.0f;
                            vol.GetChannelVolumeLevelScalar(i, out cs);
                            scalars[i] = cs;
                        }
                        snap.ChannelScalars = scalars;
                    }
                    Marshal.ReleaseComObject(vol);
                }

                Guid iidMeter = new Guid("C02216F6-CA67-4B5B-9D00-D008E73E0064");
                object oMeter = null;
                if (device.Activate(ref iidMeter, CLSCTX_ALL, IntPtr.Zero, out oMeter) == 0 && oMeter != null) {
                    IAudioMeterInformation meter = (IAudioMeterInformation)oMeter;
                    float peak = -1.0f;
                    uint mCh = 0;
                    if (meter.GetPeakValue(out peak) == 0) {
                        snap.PeakValue = peak;
                        snap.HasMeter = true;
                    }
                    if (meter.GetMeteringChannelCount(out mCh) == 0) snap.MeterChannels = (int)mCh;
                    Marshal.ReleaseComObject(meter);
                }
                snap.Ok = true;
            } catch (Exception ex) {
                snap.Error = ex.Message;
                snap.Ok = false;
            } finally {
                if (device != null) { try { Marshal.ReleaseComObject(device); } catch { } }
                if (enumerator != null) { try { Marshal.ReleaseComObject(enumerator); } catch { } }
            }
            return snap;
        }
    }

    public static class ToneTools {
        [DllImport("winmm.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool PlaySound(string pszSound, IntPtr hmod, uint fdwSound);

        private static void WriteTone(BinaryWriter w, int rate, double leftHz, double rightHz, int ms) {
            int samples = (int)((long)rate * ms / 1000);
            double gain = 0.28;
            int fade = (int)(rate * 0.015);
            if (fade < 1) fade = 1;
            for (int i = 0; i < samples; i++) {
                double t = (double)i / (double)rate;
                double env = 1.0;
                if (i < fade) env = (double)i / (double)fade;
                if (i > samples - fade) env = (double)(samples - i) / (double)fade;
                short l = 0;
                short r = 0;
                if (leftHz > 0.0) l = (short)(32767.0 * gain * env * Math.Sin(2.0 * Math.PI * leftHz * t));
                if (rightHz > 0.0) r = (short)(32767.0 * gain * env * Math.Sin(2.0 * Math.PI * rightHz * t));
                w.Write(l);
                w.Write(r);
            }
        }

        public static string PlayStereoCheck() {
            string path = Path.Combine(Path.GetTempPath(), "caihong_stereo_check_" + Guid.NewGuid().ToString("N") + ".wav");
            try {
                int rate = 44100;
                int[] segMs = new int[] { 400, 120, 400, 120, 320 };
                double[] leftHz = new double[] { 523.25, 0.0, 0.0, 0.0, 440.0 };
                double[] rightHz = new double[] { 0.0, 0.0, 783.99, 0.0, 440.0 };
                int totalSamples = 0;
                for (int s = 0; s < segMs.Length; s++) totalSamples += (int)((long)rate * segMs[s] / 1000);
                int dataBytes = totalSamples * 4;
                using (FileStream fs = new FileStream(path, FileMode.Create, FileAccess.Write))
                using (BinaryWriter w = new BinaryWriter(fs)) {
                    w.Write(Encoding.ASCII.GetBytes("RIFF"));
                    w.Write(36 + dataBytes);
                    w.Write(Encoding.ASCII.GetBytes("WAVE"));
                    w.Write(Encoding.ASCII.GetBytes("fmt "));
                    w.Write(16);
                    w.Write((short)1);
                    w.Write((short)2);
                    w.Write(rate);
                    w.Write(rate * 4);
                    w.Write((short)4);
                    w.Write((short)16);
                    w.Write(Encoding.ASCII.GetBytes("data"));
                    w.Write(dataBytes);
                    for (int s = 0; s < segMs.Length; s++) {
                        WriteTone(w, rate, leftHz[s], rightHz[s], segMs[s]);
                    }
                }
                bool ok = PlaySound(path, IntPtr.Zero, 0x00020000u);
                if (!ok) return "PlaySound returned false (no audio device?)";
                return "Played stereo check: Left 523Hz -> Right 784Hz -> Both 440Hz";
            } catch (Exception ex) {
                return "Tone error: " + ex.Message;
            } finally {
                try { if (File.Exists(path)) File.Delete(path); } catch { }
            }
        }
    }
}
'@

function Write-Log {
    param([string]$Level, [string]$Message)
    $ts = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
    $line = ("[{0}] [{1}] {2}" -f $ts, $Level, $Message)
    Write-Host $line
    if (-not [string]::IsNullOrEmpty($script:LogPath)) {
        try {
            Add-Content -LiteralPath $script:LogPath -Value $line -Encoding UTF8 -ErrorAction Stop
        } catch {
        }
    }
}

function Initialize-OrientationSensor {
    try {
        $null = [Windows.Devices.Sensors.SimpleOrientationSensor, Windows.Devices.Sensors, ContentType = WindowsRuntime]
        $sensor = [Windows.Devices.Sensors.SimpleOrientationSensor]::GetDefault()
        if ($null -ne $sensor) {
            $script:OrientationSensor = $sensor
            $script:OrientationApi = 'Windows.Devices.Sensors.SimpleOrientationSensor'
            return $true
        }
        $script:OrientationApi = 'SimpleOrientationSensor.GetDefault() returned null (no orientation sensor mapped)'
        return $false
    } catch {
        $script:OrientationApi = 'WinRT SimpleOrientationSensor unavailable: ' + $_.Exception.Message
        return $false
    }
}

function Get-CurrentOrientationInfo {
    $info = @{ Available = $false; Name = 'Unknown'; Degrees = -1; Flat = $false }
    if ($null -eq $script:OrientationSensor) { return $info }
    try {
        $o = $script:OrientationSensor.GetCurrentOrientation()
        $info.Available = $true
        $info.Name = [string]$o
        $num = -1
        try { $num = [int]$o } catch { $num = -1 }
        if ($num -eq 0) { $info.Name = 'NotRotated'; $info.Degrees = 0 }
        elseif ($num -eq 1) { $info.Name = 'Rotated90DegreesCounterClockwise'; $info.Degrees = 90 }
        elseif ($num -eq 2) { $info.Name = 'Rotated180DegreesCounterClockwise'; $info.Degrees = 180 }
        elseif ($num -eq 3) { $info.Name = 'Rotated270DegreesCounterClockwise'; $info.Degrees = 270 }
        elseif ($num -eq 4) { $info.Name = 'Facedown'; $info.Flat = $true; $info.Degrees = -1 }
        elseif ($num -eq 5) { $info.Name = 'Faceup'; $info.Flat = $true; $info.Degrees = -1 }
    } catch {
    }
    return $info
}

function Get-OrientationAudioGuidance {
    param([int]$Degrees, [bool]$Flat)
    if ($Flat) { return 'Flat orientation: speaker L/R ends neutral; stereo imaging unchanged.' }
    if ($Degrees -eq 0) { return 'Landscape 0deg (normal): WASAPI stereo L/R aligns with top-down speaker ends.' }
    if ($Degrees -eq 180) { return 'Landscape 180deg (inverted): physical L/R speaker ends are visually swapped; external apps may sound mirrored. Helper reports only; no DSP/driver change.' }
    if ($Degrees -eq 90 -or $Degrees -eq 270) { return ("Portrait {0}deg: speakers collapse to one side; Balanced/Voice preset guidance may help." -f $Degrees) }
    return 'Orientation neutral/unknown: no stereo swap guidance.'
}

function Get-AudioSnapshot {
    if (-not $script:AudioInteropOk) { return $null }
    try {
        return [CaihongAudioDiag.AudioProbe]::Capture()
    } catch {
        return $null
    }
}

function Format-SpeakerMask {
    param([uint32]$Mask)
    $names = @()
    if (($Mask -band 0x1) -ne 0) { $names += 'FL' }
    if (($Mask -band 0x2) -ne 0) { $names += 'FR' }
    if (($Mask -band 0x4) -ne 0) { $names += 'FC' }
    if (($Mask -band 0x8) -ne 0) { $names += 'LFE' }
    if (($Mask -band 0x10) -ne 0) { $names += 'BL' }
    if (($Mask -band 0x20) -ne 0) { $names += 'BR' }
    if (($Mask -band 0x40) -ne 0) { $names += 'FLC' }
    if (($Mask -band 0x80) -ne 0) { $names += 'FRC' }
    if (($Mask -band 0x100) -ne 0) { $names += 'BC' }
    if (($Mask -band 0x200) -ne 0) { $names += 'SL' }
    if (($Mask -band 0x400) -ne 0) { $names += 'SR' }
    if ($names.Count -eq 0) { return ("0x{0:X}" -f $Mask) }
    return (($names -join '+') + (" (0x{0:X})" -f $Mask))
}

function Get-RegistryAudioEndpoints {
    $items = @()
    $base = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'
    try {
        if (Test-Path -LiteralPath $base) {
            foreach ($k in @(Get-ChildItem -LiteralPath $base -ErrorAction SilentlyContinue)) {
                try {
                    $props = Get-ItemProperty -LiteralPath $k.PSPath -ErrorAction Stop
                    $state = $null
                    if ($null -ne $props.PSObject.Properties['DeviceState']) { $state = $props.DeviceState }
                    if ($state -ne 1) { continue }
                    $name = ''
                    foreach ($p in $props.PSObject.Properties) {
                        if (($p.Name -like '*a45c254e-df1c-4efd-8020-67d146a850e0*') -and ($p.Name -match ',14$')) {
                            $name = [string]$p.Value
                        }
                    }
                    $items += ("{0} | {1}" -f $name, $k.PSChildName)
                } catch {
                }
            }
        }
    } catch {
    }
    return $items
}

function Write-RegistryAudioFallback {
    Write-Log 'INFO' '--- Registry fallback (MMDevices\Audio\Render DeviceState=1, read-only) ---'
    $items = @(Get-RegistryAudioEndpoints)
    if ($items.Count -eq 0) {
        Write-Log 'WARN' 'No active render endpoints found in registry'
    } else {
        foreach ($it in $items) {
            Write-Log 'INFO' ("Render endpoint: " + $it)
        }
    }
}

function Write-AudioReport {
    Write-Log 'INFO' '--- WASAPI default render endpoint report (read-only) ---'
    if (-not $script:AudioInteropOk) {
        Write-Log 'WARN' 'WASAPI C# interop not loaded; falling back to registry enumeration'
        Write-RegistryAudioFallback
        return
    }
    $snap = Get-AudioSnapshot
    if ($null -eq $snap) {
        Write-Log 'WARN' 'WASAPI probe returned no snapshot; falling back to registry enumeration'
        Write-RegistryAudioFallback
        return
    }
    if (-not $snap.Ok) {
        $err = 'unknown error'
        if (-not [string]::IsNullOrEmpty($snap.Error)) { $err = $snap.Error }
        Write-Log 'WARN' ("WASAPI probe failed: " + $err)
        Write-RegistryAudioFallback
        return
    }
    $name = $snap.FriendlyName
    if ([string]::IsNullOrEmpty($name)) { $name = $snap.DeviceDesc }
    Write-Log 'OK' ("Endpoint: {0} | Id={1}" -f $name, $snap.EndpointId)
    $maskText = 'n/a'
    if ($snap.MixChannelMask -ne 0) {
        $maskText = Format-SpeakerMask -Mask ([uint32]$snap.MixChannelMask)
    }
    $tagHex = ("0x{0:X4}" -f $snap.MixTag)
    Write-Log 'INFO' ("MixFormat: {0} Hz, {1} ch, {2}-bit (tag={3}, channelMask={4})" -f $snap.MixRate, $snap.MixChannels, $snap.MixBits, $tagHex, $maskText)
    if ($snap.ChannelCount -gt 0) {
        $pct = [Math]::Round(([double]$snap.MasterScalar * 100.0), 1)
        Write-Log 'INFO' ("Volume: master={0}% ({1:N2} dB), channels={2}, mute={3}" -f $pct, $snap.MasterDb, $snap.ChannelCount, $snap.Muted)
        if ($snap.ChannelScalars.Length -ge 2) {
            $l = [double]$snap.ChannelScalars[0]
            $r = [double]$snap.ChannelScalars[1]
            $diff = $l - $r
            $chText = @()
            for ($i = 0; $i -lt $snap.ChannelScalars.Length; $i++) {
                $chText += ("ch{0}={1:N3}" -f $i, $snap.ChannelScalars[$i])
            }
            Write-Log 'INFO' ("Channel scalar volumes: {0} | L-R delta={1:N4}" -f ($chText -join ', '), $diff)
            if ([Math]::Abs($diff) -gt 0.02) {
                Write-Log 'WARN' ("Stereo balance asymmetry detected (L-R={0:N4}); check external app balance/mixer (helper does not modify it)" -f $diff)
            } else {
                Write-Log 'OK' ("Stereo balance symmetric (L-R={0:N4})" -f $diff)
            }
        }
    }
    if ($snap.HasPhysicalSpeakers) {
        Write-Log 'INFO' ("PhysicalSpeakers: {0}" -f (Format-SpeakerMask -Mask ([uint32]$snap.PhysicalSpeakersMask)))
        if (($snap.PhysicalSpeakersMask -band 0x3) -eq 0x3) {
            Write-Log 'OK' 'FL+FR stereo pair present in endpoint speaker mask'
        }
        if (($snap.PhysicalSpeakersMask -band 0x600) -ne 0) {
            Write-Log 'INFO' 'SL/SR surround channels reported (consistent with OPD2404 6x AW88261 surround layout)'
        }
    }
    if ($snap.HasMeter) {
        Write-Log 'INFO' ("Meter: peak={0:N5}, meteringChannels={1} (instantaneous, read-only)" -f $snap.PeakValue, $snap.MeterChannels)
    }
    if ($snap.MixChannels -eq 1) {
        Write-Log 'WARN' 'Endpoint mix format is mono; stereo channel orientation cannot be verified from this endpoint'
    }
    Write-Log 'INFO' 'Read-only: no endpoint volume, balance, mute, policy or driver ACDB setting was modified.'
}

function Write-PresetInfo {
    param([string]$Name)
    $p = $script:Presets[$Name]
    Write-Log 'INFO' ("--- EQ preset guidance: {0} (documentation only) ---" -f $p.Title)
    Write-Log 'INFO' ("Use case: " + $p.UseCase)
    foreach ($band in $p.Bands) {
        Write-Log 'INFO' ("  " + $band)
    }
    Write-Log 'INFO' 'Guidance only: strictly non-destructive; never writes CaihongAudio driver ACDB, registry, WASAPI endpoint settings or Windows EQ.'
}

try {
    Add-Type -TypeDefinition $script:CSharpSource -Language CSharp -ErrorAction Stop
    $script:AudioInteropOk = $true
} catch {
    Write-Host ("[WARN] WASAPI interop failed to compile: " + $_.Exception.Message)
}

$modeText = 'monitor'
if ($Once) { $modeText = 'once' }
Write-Log 'INFO' ("CaihongAudioOrientation started (mode={0}, interval={1}ms, duration={2}s, preset={3})" -f $modeText, $IntervalMs, $DurationSeconds, $Preset)

$sensorOk = Initialize-OrientationSensor
if ($sensorOk) {
    Write-Log 'OK' ("Orientation sensor: " + $script:OrientationApi)
} else {
    Write-Log 'WARN' ("Orientation sensor unavailable: " + $script:OrientationApi)
}

Write-AudioReport
Write-PresetInfo -Name $Preset

if ($TestTone) {
    if ($script:AudioInteropOk) {
        $toneResult = [CaihongAudioDiag.ToneTools]::PlayStereoCheck()
        Write-Log 'INFO' ("TestTone: " + $toneResult)
    } else {
        Write-Log 'WARN' 'TestTone skipped: audio interop unavailable'
    }
}

if ($Once) {
    if ($sensorOk) {
        $info = Get-CurrentOrientationInfo
        if ($info.Available) {
            Write-Log 'ORIENT' ("name={0} degrees={1} flat={2} | {3}" -f $info.Name, $info.Degrees, $info.Flat, (Get-OrientationAudioGuidance -Degrees $info.Degrees -Flat $info.Flat))
        } else {
            Write-Log 'WARN' 'Orientation read returned no data'
        }
    } else {
        Write-Log 'WARN' ("Orientation: unavailable | " + (Get-OrientationAudioGuidance -Degrees 0 -Flat $false))
    }
    exit 0
}

$lastKey = ''
$lastDeg = -1
if ($sensorOk) {
    $first = Get-CurrentOrientationInfo
    if ($first.Available) {
        $lastKey = ("{0}:{1}" -f $first.Name, $first.Degrees)
        if (-not $first.Flat) { $lastDeg = $first.Degrees }
        Write-Log 'ORIENT' ("initial name={0} degrees={1} flat={2} | {3}" -f $first.Name, $first.Degrees, $first.Flat, (Get-OrientationAudioGuidance -Degrees $first.Degrees -Flat $first.Flat))
    }
}

$sw = [System.Diagnostics.Stopwatch]::StartNew()
while ($true) {
    Start-Sleep -Milliseconds $IntervalMs
    if ($sensorOk) {
        $info = Get-CurrentOrientationInfo
        if ($info.Available) {
            $key = ("{0}:{1}" -f $info.Name, $info.Degrees)
            if ($key -ne $lastKey) {
                $prevDeg = $lastDeg
                $lastKey = $key
                if (-not $info.Flat) { $lastDeg = $info.Degrees }
                $prevText = [string]$prevDeg
                if ($prevDeg -lt 0) { $prevText = 'neutral' }
                Write-Log 'ORIENT' ("changed {0}deg -> {1}deg ({2}) | {3}" -f $prevText, $info.Degrees, $info.Name, (Get-OrientationAudioGuidance -Degrees $info.Degrees -Flat $info.Flat))
            }
        }
    }
    if ($DurationSeconds -gt 0 -and $sw.Elapsed.TotalSeconds -ge $DurationSeconds) {
        Write-Log 'INFO' ("Duration reached ({0}s); exiting cleanly" -f $DurationSeconds)
        break
    }
}
exit 0