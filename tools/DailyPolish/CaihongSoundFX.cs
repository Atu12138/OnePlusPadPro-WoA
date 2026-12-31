// ============================================================================
//  CaihongSoundFX.cs  --  Apple iOS / iPadOS / macOS acoustic sound engine
//  (sound pack: apple-v2) for OnePlus Pad Pro (OPD2404 / caihong / SM8650)
//  on Windows 11 ARM64 (WoA)
//
//  Build (C# 5.0 / .NET Framework 4.x csc.exe, zero external dependencies):
//    C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /noconfig
//      /target:winexe /optimize+ /platform:anycpu
//      /r:mscorlib.dll /r:System.dll /r:System.Core.dll
//      /r:System.Drawing.dll /r:System.Windows.Forms.dll CaihongSoundFX.cs
//
//  Modes:
//    (no args)          Run lightweight event-driven daemon (logon task)
//    --generate-sounds  Create / refresh apple-v2 48 kHz 16-bit stereo WAVs
//    --test-all         Play all 8 built-in sound effects sequentially and exit
//    --play <event>     Play one event (lock, unlock, lid_close, lid_open,
//                       pogo_attach, pogo_detach, charge_plug, charge_fast)
//    --list             Print the sound palette table and exit
//    --sounds-dir <dir> Override sounds directory (default C:\WinCaihong\sounds)
//    --help             Show usage
//
//  Events (deduplicated within 1200 ms per lock / wake family):
//    Screen Off / SessionLock   -> lock.wav
//    Screen On  / SessionUnlock -> unlock.wav
//    HallClosed 0 -> 1          -> lid_close.wav
//    HallClosed 1 -> 0          -> lid_open.wav   (shares wake slot with unlock)
//    PogoAttached 0 -> 1        -> pogo_attach.wav
//    PogoAttached 1 -> 0        -> pogo_detach.wav
//    AC plug-in                 -> charge_plug.wav
//    FastChargeMode >= 2        -> charge_fast.wav (once per plug session)
//
//  Zero-latency playback (fixes AW88261 idle wake delay / clipping):
//    * winmm waveOutOpen / waveOutPrepareHeader / waveOutWrite / waveOutReset
//      persistent stream kept warm with silent 250 ms PCM chunks ONLY while
//      the display is ON (zero audio power cost; releases on screen-off so
//      S0ix is never blocked).
//    * Cold starts prepend a 45 ms silent wake buffer so the AW88261 amps are
//      100% awake before the first sample of unlock / lid_open.
//    * Screen-off lock.wav plays instantly on the already-warm stream BEFORE
//      the warm stream is released for S0ix.
//    * PlaySoundW remains as a zero-dependency fallback.
//
//  Display / power listeners (all four registered on a real Form window):
//    * GUID_CONSOLE_DISPLAY_STATE  (6FE69556-704A-47A0-8F24-C28D936FDA47)
//    * GUID_SESSION_DISPLAY_STATUS (2B84C20E-AD23-4DDF-93DB-05FFBD7EFCA5)
//    * GUID_MONITOR_POWER_ON       (02731015-4510-4526-99E6-E5A17EBD1AEA)
//    * WTSRegisterSessionNotification (WM_WTSSESSION_CHANGE lock/unlock)
//    * PBT_POWERSETTINGCHANGE payload read at byte offset 16 (DataLength) and
//      byte offset 20 (4-byte Data) per POWERBROADCAST_SETTING ARM64 layout.
//    * Every WM_POWERBROADCAST and WM_WTSSESSION_CHANGE is logged.
//
//  Sound pack versioning:
//    C:\WinCaihong\sounds\.pack_version and sound_pack_version.txt = apple-v2
//    Old android-v1 WAVs are overwritten automatically unless custom.flag
//    exists in the sounds directory.
//
//  Config: HKCU\Software\CaihongWoA\SoundFX
//    Enabled=1  VolumePercent=75  EnableLock=1  EnableLid=1
//    EnablePogo=1  EnableCharge=1  (hot-reloaded every 120 ms tick)
// ============================================================================

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;
using WinTimer = System.Windows.Forms.Timer;

internal static class CaihongSoundFX
{
    // ------------------------------------------------------------------ paths
    private const string DefaultSoundsDir = @"C:\WinCaihong\sounds";
    private const string DefaultLogPath = @"C:\WinCaihong\CaihongSoundFX.log";
    private const string ConfigRegPath = @"Software\CaihongWoA\SoundFX";
    private const string PogoStateRegPath = @"SYSTEM\CurrentControlSet\Services\CaihongPogo\State";
    private const string QcomPowerStateRegPath = @"SYSTEM\CurrentControlSet\Services\QcomPower\State";
    private const string SingletonMutexName = @"Global\CaihongSoundFX_Singleton";

    // ----------------------------------------------------------- sound pack
    private const string PackVersion = "apple-v2";
    private const string PackVersionFileName = ".pack_version";
    private const string PackVersionAliasFileName = "sound_pack_version.txt";
    private const string CustomFlagFileName = "custom.flag";

    // --------------------------------------------------------------- constants
    private const int WatchIntervalMs = 120;
    private const double DedupeMs = 1200.0;
    private const double PlugChimeGuardMs = 40.0;
    private const int DefaultVolumePercent = 75;
    private const uint FastChargeThresholdMode = 2u;
    private const int MaxLogBytes = 524288;

    private const int WmPowerBroadcast = 0x0218;
    private const int PbtPowerSettingChange = 0x8013;
    private const int PbtApmSuspend = 0x0004;
    private const int PbtApmResumeSuspend = 0x0007;
    private const int PbtApmResumeAutomatic = 0x0012;
    private const int DeviceNotifyWindowHandle = 0;
    private const int PbsDataLengthOffset = 16;
    private const int PbsDataOffset = 20;
    private const int DisplayStateOff = 0;
    private const int DisplayStateOn = 1;
    private const int DisplayStateDimmed = 2;
    private const int WmWtsSessionChange = 0x02B1;
    private const int WtsSessionLock = 7;
    private const int WtsSessionUnlock = 8;
    private const uint NotifyForThisSession = 0u;
    private const int QunsPresentationMode = 4;
    private const int QunsQuietTime = 6;

    private const uint SndSync = 0x0000u;
    private const uint SndAsync = 0x0001u;
    private const uint SndNoDefault = 0x0002u;
    private const uint SndMemory = 0x0004u;
    private const uint DaemonPlayFlags = SndMemory | SndAsync | SndNoDefault;
    private const uint CliPlayFlags = SndMemory | SndSync | SndNoDefault;

    private static readonly Guid GuidConsoleDisplayState =
        new Guid("6FE69556-704A-47A0-8F24-C28D936FDA47");
    private static readonly Guid GuidSessionDisplayStatus =
        new Guid("2B84C20E-AD23-4DDF-93DB-05FFBD7EFCA5");
    private static readonly Guid GuidMonitorPowerOn =
        new Guid("02731015-4510-4526-99E6-E5A17EBD1AEA");

    // ================================================================ P/Invoke
    private static class Native
    {
        [DllImport("user32.dll", EntryPoint = "RegisterPowerSettingNotification", SetLastError = true)]
        public static extern IntPtr RegisterPowerSettingNotification(IntPtr hRecipient, ref Guid PowerSettingGuid, int Flags);

        [DllImport("user32.dll", EntryPoint = "UnregisterPowerSettingNotification", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool UnregisterPowerSettingNotification(IntPtr Handle);

        [DllImport("wtsapi32.dll", EntryPoint = "WTSRegisterSessionNotification", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool WTSRegisterSessionNotification(IntPtr hWnd, uint dwFlags);

        [DllImport("wtsapi32.dll", EntryPoint = "WTSUnRegisterSessionNotification", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool WTSUnRegisterSessionNotification(IntPtr hWnd);

        [DllImport("winmm.dll", EntryPoint = "PlaySoundW", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool PlaySoundW(IntPtr pszSound, IntPtr hmod, uint fdwSound);

        [DllImport("winmm.dll", EntryPoint = "waveOutGetVolume", SetLastError = true)]
        public static extern uint waveOutGetVolume(IntPtr hwo, out uint pdwVolume);

        [DllImport("winmm.dll", EntryPoint = "waveOutOpen", SetLastError = true)]
        public static extern uint waveOutOpen(out IntPtr hwo, IntPtr uDeviceID, ref WAVEFORMATEX pwfx, IntPtr dwCallback, IntPtr dwInstance, uint fdwOpen);

        [DllImport("winmm.dll", EntryPoint = "waveOutClose", SetLastError = true)]
        public static extern uint waveOutClose(IntPtr hwo);

        [DllImport("winmm.dll", EntryPoint = "waveOutPrepareHeader", SetLastError = true)]
        public static extern uint waveOutPrepareHeader(IntPtr hwo, IntPtr pwh, uint cbwh);

        [DllImport("winmm.dll", EntryPoint = "waveOutUnprepareHeader", SetLastError = true)]
        public static extern uint waveOutUnprepareHeader(IntPtr hwo, IntPtr pwh, uint cbwh);

        [DllImport("winmm.dll", EntryPoint = "waveOutWrite", SetLastError = true)]
        public static extern uint waveOutWrite(IntPtr hwo, IntPtr pwh, uint cbwh);

        [DllImport("winmm.dll", EntryPoint = "waveOutReset", SetLastError = true)]
        public static extern uint waveOutReset(IntPtr hwo);

        [DllImport("shell32.dll", EntryPoint = "SHQueryUserNotificationState", SetLastError = false)]
        public static extern int SHQueryUserNotificationState(out int pquns);

        [DllImport("kernel32.dll", EntryPoint = "AttachConsole", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool AttachConsole(uint dwProcessId);
    }

    // waveOut native structures (x64 / ARM64 layout verified by verifier)
    [StructLayout(LayoutKind.Sequential, Pack = 1)]
    private struct WAVEFORMATEX
    {
        public ushort wFormatTag;
        public ushort nChannels;
        public uint nSamplesPerSec;
        public uint nAvgBytesPerSec;
        public ushort nBlockAlign;
        public ushort wBitsPerSample;
        public ushort cbSize;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct WAVEHDR
    {
        public IntPtr lpData;
        public uint dwBufferLength;
        public uint dwBytesRecorded;
        public IntPtr dwUser;
        public uint dwFlags;
        public uint dwLoops;
        public IntPtr lpNext;
        public IntPtr dwReserved;
    }

    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    private struct POWERBROADCAST_SETTING
    {
        public Guid PowerSetting; // 16 bytes @ offset 0
        public uint DataLength;   // 4 bytes  @ offset 16
        public byte Data;         // 1 byte   @ offset 20 (4-byte int when DataLength >= 4)
    }

    private static class WaveOutConst
    {
        public const uint WaveMapperRaw = 0xFFFFFFFFu;
        public const uint CallbackNull = 0x00000000u;
        public const uint WaveFormatPcm = 1u;
        public const uint WhdrDone = 0x00000001u;
        public const uint WhdrPrepared = 0x00000002u;
        public const uint MmSysErrNoError = 0u;
        public const uint WaveErrStillPlaying = 33u;
    }

    // ================================================================== events
    private enum SoundEvent
    {
        Lock = 0,
        Unlock = 1,
        LidClose = 2,
        LidOpen = 3,
        PogoAttach = 4,
        PogoDetach = 5,
        ChargePlug = 6,
        ChargeFast = 7
    }

    private sealed class SoundSpec
    {
        public SoundEvent Event;
        public string FileName;
        public int DurationMs;
        public double PrimaryHz;
        public double SecondaryHz;
        public double TertiaryHz;
        public double QuaternaryHz;
        public string Description;

        public SoundSpec(SoundEvent ev, string file, int ms, double f1, double f2, double f3, double f4, string desc)
        {
            Event = ev;
            FileName = file;
            DurationMs = ms;
            PrimaryHz = f1;
            SecondaryHz = f2;
            TertiaryHz = f3;
            QuaternaryHz = f4;
            Description = desc;
        }
    }

    private static readonly SoundSpec[] Specs = new SoundSpec[]
    {
        new SoundSpec(SoundEvent.Lock, "lock.wav", 80, 820.0, 1280.0, 2600.0, 3800.0,
            "Apple iOS lock.caf crisp mechanical ceramic double-click (35ms silent pre-roll + 2600Hz Q2.2 4ms transient + 820Hz wood thump, 11ms later 3800Hz transient + 1280Hz micro resonance)"),
        new SoundSpec(SoundEvent.Unlock, "unlock.wav", 130, 1174.66, 0.0, 0.0, 0.0,
            "Apple airy glass/marimba soft wake tap (D6 1174.66Hz warm crystalline glass tap, soft 3ms cosine attack, 2nd harmonic -16dB, 95ms decay)"),
        new SoundSpec(SoundEvent.LidClose, "lid_close.wav", 65, 260.0, 180.0, 1900.0, 0.0,
            "iPad Smart Folio magnetic close click (260->180Hz damped magnetic thock 14ms decay + 1900Hz felt-on-glass 5ms micro-click)"),
        new SoundSpec(SoundEvent.LidOpen, "lid_open.wav", 180, 783.99, 987.77, 0.0, 0.0,
            "iPad/Mac subtle airy wake bloom (G5 783.99Hz -> B5 987.77Hz grace interval 38ms apart, soft 6ms attack, warm Rhodes/marimba, gentle stereo spread)"),
        new SoundSpec(SoundEvent.PogoAttach, "pogo_attach.wav", 70, 2200.0, 880.0, 0.0, 0.0,
            "Apple Magic Keyboard/MagSafe tactile snap (2200Hz 4ms crisp transient + subtle 880Hz -10dB resonant glass ping 45ms decay)"),
        new SoundSpec(SoundEvent.PogoDetach, "pogo_detach.wav", 50, 1400.0, 480.0, 0.0, 0.0,
            "Apple subtle muted release click (1400Hz 3.5ms band-passed tick + faint 480Hz 10ms thud)"),
        new SoundSpec(SoundEvent.ChargePlug, "charge_plug.wav", 380, 698.46, 1046.50, 0.0, 0.0,
            "Iconic iOS connect_power Rhodes electric-piano chime (F5 698.46Hz -> C6 1046.50Hz 75ms apart, 2nd harmonic -14dB, tine shimmer -22dB, 260ms silky decay)"),
        new SoundSpec(SoundEvent.ChargeFast, "charge_fast.wav", 420, 698.46, 880.0, 1046.50, 0.0,
            "Apple MagSafe fast-charge lush harmonic chime (F5 698.46Hz -> A5 880Hz -> C6 1046.50Hz F major arpeggio, 55ms stagger, warm electric-piano bell)")
    };

    private static SoundSpec SpecOf(SoundEvent evt)
    {
        for (int i = 0; i < Specs.Length; i++)
        {
            if (Specs[i].Event == evt) return Specs[i];
        }
        return Specs[0];
    }

    private static string FileOf(SoundEvent evt)
    {
        return SpecOf(evt).FileName;
    }

    // ================================================================ logging
    private static class Log
    {
        private static readonly object sync = new object();
        private static string logPath = null;

        public static void Init(string path)
        {
            lock (sync)
            {
                logPath = path;
                try
                {
                    string dir = Path.GetDirectoryName(path);
                    if (!string.IsNullOrEmpty(dir) && !Directory.Exists(dir))
                    {
                        Directory.CreateDirectory(dir);
                    }
                }
                catch { }
            }
        }

        public static void Write(string message)
        {
            lock (sync)
            {
                if (logPath == null) return;
                try
                {
                    FileInfo fi = new FileInfo(logPath);
                    if (fi.Exists && fi.Length > MaxLogBytes)
                    {
                        try { if (File.Exists(logPath + ".old")) File.Delete(logPath + ".old"); } catch { }
                        try { File.Move(logPath, logPath + ".old"); } catch { }
                    }
                    string line = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture) + " " + message + "\r\n";
                    File.AppendAllText(logPath, line, Encoding.UTF8);
                }
                catch { }
            }
        }
    }

    // ============================================================== synthesis
    // Studio-grade 48 kHz / 16-bit / stereo PCM generator (zero external assets)
    private sealed class Mix
    {
        public const int Rate = 48000;
        public const int Channels = 2;
        public const int BitsPerSample = 16;
        public const int BlockAlign = 4;      // Channels * BitsPerSample / 8
        public const int ByteRate = 192000;   // Rate * BlockAlign
        public const int HeaderBytes = 44;
        public readonly int Frames;
        public readonly double[] L;
        public readonly double[] R;

        public Mix(int ms)
        {
            Frames = (int)((long)Rate * ms / 1000L);
            L = new double[Frames];
            R = new double[Frames];
        }

        public void Normalize(double targetPeak)
        {
            double peak = 0.0;
            for (int i = 0; i < Frames; i++)
            {
                double al = Math.Abs(L[i]);
                if (al > peak) peak = al;
                double ar = Math.Abs(R[i]);
                if (ar > peak) peak = ar;
            }
            if (peak < 1e-9) return;
            double g = targetPeak / peak;
            for (int i = 0; i < Frames; i++)
            {
                L[i] *= g;
                R[i] *= g;
            }
        }

        // Gentle DC blocker (one-pole high-pass, pole 0.995 -> ~38 Hz at 48 kHz)
        // removes residual DC from low-frequency exponential decay tails while
        // preserving the zero-amplitude first sample (click-free start).
        public void RemoveDc(double pole)
        {
            double prevX = 0.0;
            double prevY = 0.0;
            for (int i = 0; i < Frames; i++)
            {
                double x = L[i];
                double y = x - prevX + pole * prevY;
                prevX = x;
                prevY = y;
                L[i] = y;
            }
            prevX = 0.0;
            prevY = 0.0;
            for (int i = 0; i < Frames; i++)
            {
                double x = R[i];
                double y = x - prevX + pole * prevY;
                prevX = x;
                prevY = y;
                R[i] = y;
            }
        }

        public byte[] ToWavBytes()
        {
            int dataSize = Frames * BlockAlign;
            byte[] buf = new byte[HeaderBytes + dataSize];
            WriteAscii(buf, 0, "RIFF");
            WriteU32(buf, 4, (uint)(36 + dataSize));
            WriteAscii(buf, 8, "WAVE");
            WriteAscii(buf, 12, "fmt ");
            WriteU32(buf, 16, 16u);
            WriteU16(buf, 20, 1);
            WriteU16(buf, 22, Channels);
            WriteU32(buf, 24, (uint)Rate);
            WriteU32(buf, 28, (uint)ByteRate);
            WriteU16(buf, 32, BlockAlign);
            WriteU16(buf, 34, BitsPerSample);
            WriteAscii(buf, 36, "data");
            WriteU32(buf, 40, (uint)dataSize);
            int p = HeaderBytes;
            for (int i = 0; i < Frames; i++)
            {
                short l = ToPcm16(L[i]);
                short r = ToPcm16(R[i]);
                buf[p] = (byte)(l & 0xFF);
                buf[p + 1] = (byte)((l >> 8) & 0xFF);
                buf[p + 2] = (byte)(r & 0xFF);
                buf[p + 3] = (byte)((r >> 8) & 0xFF);
                p += 4;
            }
            return buf;
        }

        private static short ToPcm16(double v)
        {
            double s = v * 32767.0;
            if (s > 32767.0) s = 32767.0;
            if (s < -32767.0) s = -32767.0;
            return (short)Math.Round(s);
        }
    }

    private static void WriteAscii(byte[] buf, int offset, string text)
    {
        for (int i = 0; i < text.Length; i++)
        {
            buf[offset + i] = (byte)text[i];
        }
    }

    private static void WriteU16(byte[] buf, int offset, int value)
    {
        buf[offset] = (byte)(value & 0xFF);
        buf[offset + 1] = (byte)((value >> 8) & 0xFF);
    }

    private static void WriteU32(byte[] buf, int offset, uint value)
    {
        buf[offset] = (byte)(value & 0xFF);
        buf[offset + 1] = (byte)((value >> 8) & 0xFF);
        buf[offset + 2] = (byte)((value >> 16) & 0xFF);
        buf[offset + 3] = (byte)((value >> 24) & 0xFF);
    }

    // Classic sine + harmonics voice with exponential decay (wood / body thud).
    private static void AddTone(Mix m, int startMs, int durMs, double f0, double f1, double glideMs,
        double amp, double attackMs, double tauMs, double pan, double h2, double h3)
    {
        int start = (int)((long)Mix.Rate * startMs / 1000L);
        int len = (int)((long)Mix.Rate * durMs / 1000L);
        if (len <= 0 || start >= m.Frames) return;
        if (start + len > m.Frames) len = m.Frames - start;
        double attackSec = attackMs / 1000.0;
        double tauSec = tauMs / 1000.0;
        double glideSec = glideMs / 1000.0;
        if (f1 <= 0.0) f1 = f0;
        if (tauSec < 0.001) tauSec = 0.001;
        int tail = Mix.Rate * 3 / 1000;
        if (tail < 2) tail = 2;
        double leftGain = Math.Cos(pan * Math.PI * 0.5);
        double rightGain = Math.Sin(pan * Math.PI * 0.5);
        double phase = 0.0;
        for (int i = 0; i < len; i++)
        {
            double t = (double)i / (double)Mix.Rate;
            double u = 1.0;
            if (glideSec > 0.0001) u = (t < glideSec ? t : glideSec) / glideSec;
            double freq = f0 * Math.Pow(f1 / f0, u);
            phase += 2.0 * Math.PI * freq / (double)Mix.Rate;
            double env = Math.Exp(-t / tauSec);
            if (attackSec > 0.00001 && t < attackSec) env *= t / attackSec;
            int remain = len - i;
            if (remain < tail) env *= (double)remain / (double)tail;
            double s = Math.Sin(phase) + h2 * Math.Sin(2.0 * phase + 0.35) + h3 * Math.Sin(3.0 * phase + 0.7);
            double v = amp * env * s;
            m.L[start + i] += v * leftGain;
            m.R[start + i] += v * rightGain;
        }
    }

    // Warm acoustic bell / electric-piano / marimba note (cosine attack, silky
    // exponential decay, dB-scaled 2nd/3rd harmonics + optional tine shimmer).
    private static void AddSoftBell(Mix m, int startMs, int durMs, double freqHz, double amp,
        double attackMs, double tauMs, double pan, double h2Db, double h3Db, double tineDb)
    {
        int start = (int)((long)Mix.Rate * startMs / 1000L);
        int len = (int)((long)Mix.Rate * durMs / 1000L);
        if (len <= 0 || start >= m.Frames) return;
        if (start + len > m.Frames) len = m.Frames - start;
        double attackSec = attackMs / 1000.0;
        if (attackSec < 0.0001) attackSec = 0.0001;
        double tauSec = tauMs / 1000.0;
        if (tauSec < 0.001) tauSec = 0.001;
        double h2 = h2Db > -80.0 ? Math.Pow(10.0, h2Db / 20.0) : 0.0;
        double h3 = h3Db > -80.0 ? Math.Pow(10.0, h3Db / 20.0) : 0.0;
        double tine = tineDb > -80.0 ? Math.Pow(10.0, tineDb / 20.0) : 0.0;
        int fade = Mix.Rate * 12 / 1000;
        if (fade > len / 2) fade = len / 2;
        if (fade < 2) fade = 2;
        double leftGain = Math.Cos(pan * Math.PI * 0.5);
        double rightGain = Math.Sin(pan * Math.PI * 0.5);
        double w = 2.0 * Math.PI * freqHz / (double)Mix.Rate;
        double phase = 0.0;
        for (int i = 0; i < len; i++)
        {
            double t = (double)i / (double)Mix.Rate;
            phase += w;
            double env = Math.Exp(-t / tauSec);
            if (t < attackSec)
            {
                env *= 0.5 - 0.5 * Math.Cos(Math.PI * t / attackSec);
            }
            int remain = len - i;
            if (remain < fade)
            {
                env *= 0.5 + 0.5 * Math.Cos(Math.PI * (double)(fade - remain) / (double)fade);
            }
            double s = Math.Sin(phase) + h2 * Math.Sin(2.0 * phase + 0.25) + h3 * Math.Sin(3.0 * phase + 0.55);
            if (tine > 0.0)
            {
                s += tine * Math.Sin(4.0 * phase + 0.4) * Math.Exp(-t / (tauSec * 0.35));
            }
            double v = amp * env * s;
            m.L[start + i] += v * leftGain;
            m.R[start + i] += v * rightGain;
        }
    }

    // Band-passed noise impulse (RBJ biquad, constant 0 dB peak gain):
    // tactile ceramic / felt / magnetic click transients with zero beepiness.
    private static void AddBandNoise(Mix m, int startMs, int durMs, double amp, double tauMs,
        double centerHz, double q, double pan, uint seed)
    {
        int start = (int)((long)Mix.Rate * startMs / 1000L);
        int len = (int)((long)Mix.Rate * durMs / 1000L);
        if (len <= 0 || start >= m.Frames) return;
        if (start + len > m.Frames) len = m.Frames - start;
        double tauSec = tauMs / 1000.0;
        if (tauSec < 0.0005) tauSec = 0.0005;
        double w0 = 2.0 * Math.PI * centerHz / (double)Mix.Rate;
        double alpha = Math.Sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;
        double b0 = alpha / a0;
        double b2 = -alpha / a0;
        double a1 = (-2.0 * Math.Cos(w0)) / a0;
        double a2 = (1.0 - alpha) / a0;
        int fade = Mix.Rate * 1 / 1000;
        if (fade > len / 2) fade = len / 2;
        if (fade < 2) fade = 2;
        int attackSamples = Mix.Rate / 4000;
        if (attackSamples < 1) attackSamples = 1;
        double leftGain = Math.Cos(pan * Math.PI * 0.5);
        double rightGain = Math.Sin(pan * Math.PI * 0.5);
        uint state = seed == 0u ? 0x9E3779B9u : seed;
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
        for (int i = 0; i < len; i++)
        {
            state = unchecked(state * 1664525u + 1013904223u);
            double white = ((double)(state >> 8) / 8388608.0) - 1.0;
            double y = b0 * white + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = white;
            y2 = y1;
            y1 = y;
            double t = (double)i / (double)Mix.Rate;
            double env = Math.Exp(-t / tauSec);
            if (i < attackSamples) env *= (double)i / (double)attackSamples;
            int remain = len - i;
            if (remain < fade)
            {
                env *= 0.5 + 0.5 * Math.Cos(Math.PI * (double)(fade - remain) / (double)fade);
            }
            double v = amp * env * y * 2.2;
            m.L[start + i] += v * leftGain;
            m.R[start + i] += v * rightGain;
        }
    }

    // Low-passed air / room tail noise (subtle natural stereo air bed).
    private static void AddNoise(Mix m, int startMs, int durMs, double amp, double tauMs, double lpAlpha, double pan, uint seed)
    {
        int start = (int)((long)Mix.Rate * startMs / 1000L);
        int len = (int)((long)Mix.Rate * durMs / 1000L);
        if (len <= 0 || start >= m.Frames) return;
        if (start + len > m.Frames) len = m.Frames - start;
        double tauSec = tauMs / 1000.0;
        if (tauSec < 0.001) tauSec = 0.001;
        int tail = Mix.Rate * 2 / 1000;
        if (tail < 2) tail = 2;
        double leftGain = Math.Cos(pan * Math.PI * 0.5);
        double rightGain = Math.Sin(pan * Math.PI * 0.5);
        uint state = seed == 0u ? 0x9E3779B9u : seed;
        double lp = 0.0;
        for (int i = 0; i < len; i++)
        {
            state = unchecked(state * 1664525u + 1013904223u);
            double white = ((double)(state >> 8) / 8388608.0) - 1.0;
            lp += lpAlpha * (white - lp);
            double t = (double)i / (double)Mix.Rate;
            double env = Math.Exp(-t / tauSec);
            if (t < 0.0005) env *= t / 0.0005;
            int remain = len - i;
            if (remain < tail) env *= (double)remain / (double)tail;
            double v = amp * env * lp * 1.8;
            m.L[start + i] += v * leftGain;
            m.R[start + i] += v * rightGain;
        }
    }

    private static byte[] Synthesize(SoundEvent evt)
    {
        switch (evt)
        {
            case SoundEvent.Lock:
            {
                // 80 ms = 35 ms silent pre-roll + 45 ms active iOS lock.caf
                // crisp mechanical camera-shutter / ceramic double-click.
                Mix m = new Mix(80);
                // Impulse 1 (file t=35 ms): 4 ms band-passed transient ~2.6 kHz Q=2.2
                // + subtle warm wooden body thump 820 Hz damped in 9 ms.
                AddBandNoise(m, 35, 4, 0.85, 1.1, 2600.0, 2.2, 0.50, 0x1A2Bu);
                AddTone(m, 35, 28, 820.0, 760.0, 14.0, 0.55, 0.4, 9.0, 0.50, 0.08, 0.0);
                // Impulse 2 (file t=46 ms): sharper 3.5 ms transient ~3.8 kHz
                // + micro wooden resonance 1280 Hz damped in 7 ms.
                AddBandNoise(m, 46, 4, 0.72, 0.95, 3800.0, 2.4, 0.52, 0x2B3Cu);
                AddTone(m, 46, 22, 1280.0, 1210.0, 5.0, 0.42, 0.3, 7.0, 0.48, 0.06, 0.0);
                m.RemoveDc(0.995);
                m.Normalize(0.92);
                return m.ToWavBytes();
            }
            case SoundEvent.Unlock:
            {
                // 130 ms: ultra-gentle refined single warm crystalline glass tap,
                // D6 1174.66 Hz + delicate 2nd harmonic (-16 dB, 3rd -30 dB),
                // soft 3 ms cosine attack, 95 ms exponential decay + faint mallet.
                Mix m = new Mix(130);
                AddSoftBell(m, 0, 130, 1174.66, 0.80, 3.0, 95.0, 0.50, -16.0, -30.0, -60.0);
                AddBandNoise(m, 0, 6, 0.10, 0.9, 1600.0, 1.8, 0.50, 0x3C4Du);
                AddNoise(m, 0, 100, 0.03, 55.0, 0.10, 0.50, 0x3C5Eu);
                m.RemoveDc(0.995);
                m.Normalize(0.82);
                return m.ToWavBytes();
            }
            case SoundEvent.LidClose:
            {
                // 65 ms: warm low-mid damped magnetic thock 260 -> 180 Hz
                // (14 ms body decay) + crisp felt-on-glass 1.9 kHz 5 ms click.
                Mix m = new Mix(65);
                AddTone(m, 0, 65, 260.0, 180.0, 20.0, 0.90, 0.5, 14.0, 0.50, 0.06, 0.0);
                AddBandNoise(m, 0, 5, 0.42, 1.1, 1900.0, 2.0, 0.50, 0x4E5Fu);
                m.RemoveDc(0.995);
                m.Normalize(0.88);
                return m.ToWavBytes();
            }
            case SoundEvent.LidOpen:
            {
                // 180 ms: soft velvety warm acoustic Rhodes/marimba two-note
                // grace interval G5 783.99 Hz -> B5 987.77 Hz, 38 ms apart,
                // ultra-soft 6 ms attack, gentle stereo spread (pan 0.42 / 0.58).
                Mix m = new Mix(180);
                AddSoftBell(m, 0, 130, 783.99, 0.62, 6.0, 75.0, 0.42, -18.0, -26.0, -60.0);
                AddSoftBell(m, 38, 142, 987.77, 0.72, 6.0, 82.0, 0.58, -18.0, -26.0, -60.0);
                AddNoise(m, 0, 150, 0.025, 70.0, 0.09, 0.50, 0x5F70u);
                m.RemoveDc(0.995);
                m.Normalize(0.82);
                return m.ToWavBytes();
            }
            case SoundEvent.PogoAttach:
            {
                // 70 ms: tight crisp magnetic snap (2.2 kHz 4 ms transient) +
                // very subtle warm resonant glass ping 880 Hz (-10 dB, 45 ms decay).
                Mix m = new Mix(70);
                AddBandNoise(m, 0, 4, 0.90, 1.0, 2200.0, 2.3, 0.50, 0x6A81u);
                AddSoftBell(m, 0, 70, 880.0, 0.30, 1.5, 45.0, 0.50, -20.0, -40.0, -60.0);
                m.RemoveDc(0.995);
                m.Normalize(0.88);
                return m.ToWavBytes();
            }
            case SoundEvent.PogoDetach:
            {
                // 50 ms: quiet understated soft downward wood/plastic tick
                // (1.4 kHz 3.5 ms band-passed click + faint 480 Hz 10 ms thud).
                Mix m = new Mix(50);
                AddBandNoise(m, 0, 4, 0.40, 0.9, 1400.0, 2.0, 0.50, 0x7B92u);
                AddTone(m, 0, 42, 480.0, 440.0, 12.0, 0.24, 0.5, 10.0, 0.50, 0.04, 0.0);
                m.RemoveDc(0.995);
                m.Normalize(0.58);
                return m.ToWavBytes();
            }
            case SoundEvent.ChargePlug:
            {
                // 380 ms: iconic iOS connect_power.caf warm Rhodes electric-piano
                // ascending interval F5 698.46 Hz -> C6 1046.50 Hz 75 ms apart,
                // 2nd harmonic -14 dB, tine shimmer -22 dB, 260 ms silky decay.
                Mix m = new Mix(380);
                AddSoftBell(m, 0, 300, 698.46, 0.62, 4.0, 240.0, 0.44, -14.0, -30.0, -22.0);
                AddSoftBell(m, 75, 305, 1046.50, 0.80, 5.0, 260.0, 0.56, -14.0, -30.0, -22.0);
                m.RemoveDc(0.995);
                m.Normalize(0.84);
                return m.ToWavBytes();
            }
            case SoundEvent.ChargeFast:
            {
                // 420 ms: warm silky ascending F5 -> A5 -> C6 (F major triad,
                // 55 ms arpeggio stagger, warm electric-piano bell timbre).
                Mix m = new Mix(420);
                AddSoftBell(m, 0, 340, 698.46, 0.58, 4.0, 250.0, 0.42, -14.0, -30.0, -22.0);
                AddSoftBell(m, 55, 320, 880.0, 0.64, 4.0, 250.0, 0.50, -14.0, -30.0, -22.0);
                AddSoftBell(m, 110, 310, 1046.50, 0.78, 5.0, 260.0, 0.58, -14.0, -30.0, -22.0);
                m.RemoveDc(0.995);
                m.Normalize(0.86);
                return m.ToWavBytes();
            }
        }
        throw new ArgumentException("Unknown sound event: " + evt.ToString());
    }

    // ============================================================ WAV utilities
    private sealed class PcmFormat
    {
        public bool IsWav;
        public int FormatTag;
        public int Channels;
        public int SampleRate;
        public int BlockAlign;
        public int BitsPerSample;
        public int DataOffset = -1;
        public int DataLength;
        public int DurationMs;
    }

    private static class PcmUtil
    {
        public static bool MatchAscii(byte[] data, int offset, string text)
        {
            if (data == null || offset < 0 || offset + text.Length > data.Length) return false;
            for (int i = 0; i < text.Length; i++)
            {
                if (data[offset + i] != (byte)text[i]) return false;
            }
            return true;
        }

        public static int ReadU16(byte[] data, int offset)
        {
            return (int)data[offset] | ((int)data[offset + 1] << 8);
        }

        public static uint ReadU32(byte[] data, int offset)
        {
            return (uint)data[offset] | ((uint)data[offset + 1] << 8) |
                   ((uint)data[offset + 2] << 16) | ((uint)data[offset + 3] << 24);
        }

        public static PcmFormat Parse(byte[] wav)
        {
            PcmFormat f = new PcmFormat();
            try
            {
                if (wav == null || wav.Length < Mix.HeaderBytes) return f;
                if (!MatchAscii(wav, 0, "RIFF") || !MatchAscii(wav, 8, "WAVE")) return f;
                f.IsWav = true;
                int pos = 12;
                bool fmtOk = false;
                while (pos + 8 <= wav.Length)
                {
                    uint size = ReadU32(wav, pos + 4);
                    int payload = pos + 8;
                    if (MatchAscii(wav, pos, "fmt "))
                    {
                        if (size >= 16u && payload + 16 <= wav.Length)
                        {
                            f.FormatTag = ReadU16(wav, payload);
                            f.Channels = ReadU16(wav, payload + 2);
                            f.SampleRate = (int)ReadU32(wav, payload + 4);
                            f.BlockAlign = ReadU16(wav, payload + 12);
                            f.BitsPerSample = ReadU16(wav, payload + 14);
                            fmtOk = true;
                        }
                    }
                    else if (MatchAscii(wav, pos, "data"))
                    {
                        long avail = (long)wav.Length - (long)payload;
                        f.DataOffset = payload;
                        f.DataLength = (int)((long)size < avail ? (long)size : avail);
                        if (fmtOk && f.SampleRate > 0 && f.BlockAlign > 0 && f.DataLength > 0)
                        {
                            long frames = (long)(f.DataLength / f.BlockAlign);
                            f.DurationMs = (int)(frames * 1000L / (long)f.SampleRate);
                        }
                        return f;
                    }
                    long next = (long)payload + (long)size + (long)(size & 1u);
                    if (next <= (long)pos || next > (long)wav.Length) break;
                    pos = (int)next;
                }
            }
            catch { }
            return f;
        }

        public static int ReadDurationMs(byte[] wav, int fallbackMs)
        {
            PcmFormat f = Parse(wav);
            if (f.IsWav && f.DurationMs > 0) return f.DurationMs;
            return fallbackMs;
        }

        public static bool IsWaveOutCompatible(PcmFormat f)
        {
            if (f == null || !f.IsWav) return false;
            if (f.FormatTag != 1 || f.BitsPerSample != 16) return false;
            if (f.Channels != Mix.Channels || f.SampleRate != Mix.Rate) return false;
            return f.DataOffset >= 0 && f.DataLength > 0;
        }

        public static bool ScalePcm16InPlace(byte[] wav, double gain)
        {
            try
            {
                if (wav == null || wav.Length < Mix.HeaderBytes) return false;
                if (!MatchAscii(wav, 0, "RIFF") || !MatchAscii(wav, 8, "WAVE")) return false;
                if (gain < 0.0) gain = 0.0;
                if (gain > 1.0) gain = 1.0;
                int pos = 12;
                int dataStart = -1;
                int dataSize = 0;
                bool formatOk = false;
                while (pos + 8 <= wav.Length)
                {
                    uint size = ReadU32(wav, pos + 4);
                    int payload = pos + 8;
                    if (MatchAscii(wav, pos, "fmt "))
                    {
                        if (size >= 16u && payload + 16 <= wav.Length)
                        {
                            int format = ReadU16(wav, payload);
                            int bits = ReadU16(wav, payload + 14);
                            formatOk = (format == 1 && bits == 16);
                        }
                    }
                    else if (MatchAscii(wav, pos, "data"))
                    {
                        dataStart = payload;
                        long avail = (long)wav.Length - (long)payload;
                        dataSize = (int)((long)size < avail ? (long)size : avail);
                        break;
                    }
                    long next = (long)payload + (long)size + (long)(size & 1u);
                    if (next <= (long)pos || next > (long)wav.Length) break;
                    pos = (int)next;
                }
                if (!formatOk || dataStart < 0) return false;
                int end = dataStart + dataSize;
                if (end > wav.Length) end = wav.Length;
                for (int i = dataStart; i + 1 < end; i += 2)
                {
                    short s = (short)((int)wav[i] | ((int)wav[i + 1] << 8));
                    int v = (int)Math.Round((double)s * gain);
                    if (v > 32767) v = 32767;
                    if (v < -32767) v = -32767;
                    wav[i] = (byte)(v & 0xFF);
                    wav[i + 1] = (byte)((v >> 8) & 0xFF);
                }
                return true;
            }
            catch { return false; }
        }
    }

    // ============================================================= sound files
    private static class SoundFiles
    {
        public static int EnsureAll(string dir, bool verbose)
        {
            int written = 0;
            try
            {
                if (!Directory.Exists(dir))
                {
                    Directory.CreateDirectory(dir);
                }
            }
            catch (Exception ex)
            {
                if (verbose) Log.Write("ERR mkdir " + dir + ": " + ex.Message);
                return 0;
            }

            bool custom = File.Exists(Path.Combine(dir, CustomFlagFileName));
            string existingVersion = ReadPackVersion(dir);
            bool refresh = !custom && existingVersion != PackVersion;
            if (verbose)
            {
                Log.Write("PACK dir=" + dir +
                    " existing=" + (existingVersion.Length > 0 ? existingVersion : "none") +
                    " target=" + PackVersion +
                    " custom=" + (custom ? "1" : "0") +
                    " refresh=" + (refresh ? "1" : "0"));
            }

            for (int i = 0; i < Specs.Length; i++)
            {
                SoundSpec sp = Specs[i];
                string path = Path.Combine(dir, sp.FileName);
                bool exists = File.Exists(path);
                if (exists && !refresh) continue; // current pack or custom.flag: keep untouched
                try
                {
                    byte[] wav = Synthesize(sp.Event);
                    string tmp = path + ".tmp";
                    File.WriteAllBytes(tmp, wav);
                    File.Copy(tmp, path, true);
                    try { File.Delete(tmp); } catch { }
                    written++;
                    if (verbose)
                    {
                        Log.Write("GEN " + path + " bytes=" + wav.Length.ToString(CultureInfo.InvariantCulture) +
                            " ms=" + sp.DurationMs.ToString(CultureInfo.InvariantCulture) +
                            " overwrite=" + (exists ? "1" : "0"));
                    }
                }
                catch (Exception ex)
                {
                    if (verbose) Log.Write("ERR generate " + path + ": " + ex.Message);
                }
            }

            if (!custom)
            {
                try
                {
                    string marker = PackVersion + "\r\n";
                    File.WriteAllText(Path.Combine(dir, PackVersionFileName), marker, Encoding.ASCII);
                    File.WriteAllText(Path.Combine(dir, PackVersionAliasFileName), marker, Encoding.ASCII);
                }
                catch (Exception ex)
                {
                    if (verbose) Log.Write("ERR pack marker: " + ex.Message);
                }
            }
            return written;
        }

        public static string ReadPackVersion(string dir)
        {
            string v = ReadTrimmedAscii(Path.Combine(dir, PackVersionFileName));
            if (v.Length == 0) v = ReadTrimmedAscii(Path.Combine(dir, PackVersionAliasFileName));
            return v;
        }

        private static string ReadTrimmedAscii(string path)
        {
            try
            {
                if (!File.Exists(path)) return "";
                return File.ReadAllText(path, Encoding.ASCII).Trim();
            }
            catch { return ""; }
        }
    }

    // ============================================================== sound bank
    private sealed class Slot : IDisposable
    {
        public SoundSpec Spec;
        public string FilePath;
        public byte[] Raw;
        public byte[] Playback;
        public GCHandle Pin;
        public IntPtr Ptr;
        public bool Pinned;
        public bool Ok;
        public int DurationMs;
        public PcmFormat Format;
        public bool Compatible;
        public int DataOffset;
        public int DataLength;

        public void ApplyGain(double gain)
        {
            if (Raw == null) return;
            if (Pin.IsAllocated) Pin.Free();
            Pinned = false;
            Ptr = IntPtr.Zero;
            byte[] copy = (byte[])Raw.Clone();
            if (gain < 0.999) PcmUtil.ScalePcm16InPlace(copy, gain);
            Playback = copy;
            Pin = GCHandle.Alloc(Playback, GCHandleType.Pinned);
            Ptr = Pin.AddrOfPinnedObject();
            Pinned = true;
            Ok = Ptr != IntPtr.Zero;
        }

        public void PrepareCompatibility()
        {
            Format = PcmUtil.Parse(Raw);
            DataOffset = Format.DataOffset;
            DataLength = Format.DataLength;
            Compatible = PcmUtil.IsWaveOutCompatible(Format);
        }

        public void Dispose()
        {
            if (Pin.IsAllocated) Pin.Free();
            Pinned = false;
            Ptr = IntPtr.Zero;
            Playback = null;
        }
    }

    private sealed class SoundBank : IDisposable
    {
        private readonly string soundsDir;
        private readonly Dictionary<SoundEvent, Slot> slots = new Dictionary<SoundEvent, Slot>();

        public SoundBank(string soundsDir)
        {
            this.soundsDir = soundsDir;
        }

        public int LoadAll(double gain)
        {
            DisposeSlots();
            int okCount = 0;
            for (int i = 0; i < Specs.Length; i++)
            {
                SoundSpec sp = Specs[i];
                Slot slot = new Slot();
                slot.Spec = sp;
                slot.FilePath = Path.Combine(soundsDir, sp.FileName);
                slot.DurationMs = sp.DurationMs;
                try
                {
                    if (File.Exists(slot.FilePath))
                    {
                        slot.Raw = File.ReadAllBytes(slot.FilePath);
                        slot.DurationMs = PcmUtil.ReadDurationMs(slot.Raw, sp.DurationMs);
                        slot.PrepareCompatibility();
                        slot.ApplyGain(gain);
                        if (slot.Ok) okCount++;
                        Log.Write("LOAD " + sp.FileName + " bytes=" + slot.Raw.Length.ToString(CultureInfo.InvariantCulture) +
                            " dur=" + slot.DurationMs.ToString(CultureInfo.InvariantCulture) + "ms ok=" + (slot.Ok ? "1" : "0") +
                            " waveOut=" + ((slot.Ok && slot.Compatible) ? "1" : "0"));
                    }
                    else
                    {
                        slot.Ok = false;
                        Log.Write("MISSING " + slot.FilePath);
                    }
                }
                catch (Exception ex)
                {
                    slot.Ok = false;
                    Log.Write("ERR load " + sp.FileName + ": " + ex.Message);
                }
                slots[sp.Event] = slot;
            }
            return okCount;
        }

        public void ApplyVolume(double gain)
        {
            foreach (KeyValuePair<SoundEvent, Slot> kv in slots)
            {
                try
                {
                    kv.Value.ApplyGain(gain);
                }
                catch (Exception ex)
                {
                    Log.Write("ERR volume " + kv.Value.Spec.FileName + ": " + ex.Message);
                }
            }
        }

        public Slot Get(SoundEvent evt)
        {
            Slot s;
            if (slots.TryGetValue(evt, out s)) return s;
            return null;
        }

        public int DurationOf(SoundEvent evt)
        {
            Slot s = Get(evt);
            if (s != null && s.DurationMs > 0) return s.DurationMs;
            return SpecOf(evt).DurationMs;
        }

        private void DisposeSlots()
        {
            foreach (KeyValuePair<SoundEvent, Slot> kv in slots)
            {
                try { kv.Value.Dispose(); } catch { }
            }
            slots.Clear();
        }

        public void Dispose()
        {
            DisposeSlots();
        }
    }

    // ================================================= low-latency waveOut player
    // Persistent warm stream while the display is ON (silent 250 ms PCM chunks
    // queued back-to-back) -> instant < 5 ms playback of every click and zero
    // AW88261 codec wake-up delay / clipping. Releases the stream on screen-off
    // (after lock.wav has finished) so S0ix Modern Standby is never blocked.
    private sealed class LowLatencyWavePlayer : IDisposable
    {
        private const int PreRollMs = 45;
        private const int KeepAliveChunkMs = 250;
        private const int KeepAliveChunks = 2;
        private const int SoundSlotCount = 2;
        private const double ColdWindowMs = 250.0;

        private static readonly int WaveHdrSize = Marshal.SizeOf(typeof(WAVEHDR));
        private static readonly int WaveHdrFlagsOffset = (int)Marshal.OffsetOf(typeof(WAVEHDR), "dwFlags").ToInt64();
        private static readonly IntPtr WaveMapper = (IntPtr.Size == 8)
            ? new IntPtr((long)WaveOutConst.WaveMapperRaw)
            : new IntPtr(unchecked((int)WaveOutConst.WaveMapperRaw));

        private sealed class WaveChunk : IDisposable
        {
            public IntPtr Data;
            public int Capacity;
            public IntPtr Header;
            public bool Prepared;
            public int Length;
            public readonly bool IsSilence;

            public WaveChunk(int capacity, bool silence)
            {
                IsSilence = silence;
                Capacity = capacity;
                Data = Marshal.AllocHGlobal(capacity);
                Header = Marshal.AllocHGlobal(WaveHdrSize);
                ResetHeader(0);
            }

            public bool IsDone
            {
                get
                {
                    int flags = Marshal.ReadInt32(Header, WaveHdrFlagsOffset);
                    return (flags & (int)WaveOutConst.WhdrDone) != 0;
                }
            }

            public void ResetHeader(int length)
            {
                Length = length;
                WAVEHDR h = new WAVEHDR();
                h.lpData = Data;
                h.dwBufferLength = (uint)length;
                h.dwBytesRecorded = 0u;
                h.dwUser = IntPtr.Zero;
                h.dwFlags = 0u;
                h.dwLoops = 0u;
                h.lpNext = IntPtr.Zero;
                h.dwReserved = IntPtr.Zero;
                Marshal.StructureToPtr(h, Header, false);
            }

            public void Dispose()
            {
                if (Data != IntPtr.Zero) { Marshal.FreeHGlobal(Data); Data = IntPtr.Zero; }
                if (Header != IntPtr.Zero) { Marshal.FreeHGlobal(Header); Header = IntPtr.Zero; }
            }
        }

        private readonly object sync = new object();
        private readonly WaveChunk[] soundChunks = new WaveChunk[SoundSlotCount];
        private readonly WaveChunk[] silenceChunks = new WaveChunk[KeepAliveChunks];
        private readonly Stopwatch clock = Stopwatch.StartNew();
        private readonly byte[] preRollZeros;
        private IntPtr hwo = IntPtr.Zero;
        private int soundCursor = 0;
        private bool warmTarget = false;
        private double streamStartMs = -1000000.0;
        private double lastOpenFailMs = -1000000.0;

        public LowLatencyWavePlayer()
        {
            preRollZeros = new byte[PreRollMs * Mix.ByteRate / 1000];
            for (int i = 0; i < soundChunks.Length; i++)
            {
                soundChunks[i] = new WaveChunk(Mix.ByteRate, false);
            }
            int silenceBytes = KeepAliveChunkMs * Mix.ByteRate / 1000;
            byte[] zeros = new byte[silenceBytes];
            for (int i = 0; i < silenceChunks.Length; i++)
            {
                silenceChunks[i] = new WaveChunk(silenceBytes, true);
                Marshal.Copy(zeros, 0, silenceChunks[i].Data, silenceBytes);
            }
        }

        public bool IsScreenOn
        {
            get { return warmTarget; }
        }

        private double NowMs()
        {
            return (double)clock.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
        }

        public void SetScreenOn(bool on)
        {
            lock (sync)
            {
                if (warmTarget == on) return;
                warmTarget = on;
                Log.Write("WARM target=" + (on ? "ON" : "OFF"));
                if (on)
                {
                    if (hwo == IntPtr.Zero)
                    {
                        if (OpenLocked()) QueueSilenceLocked();
                    }
                    else
                    {
                        QueueSilenceLocked();
                    }
                }
                else
                {
                    if (hwo != IntPtr.Zero && !AnySoundActiveLocked())
                    {
                        CloseLocked("screen-off idle");
                    }
                }
            }
        }

        public void Tick()
        {
            lock (sync)
            {
                if (hwo == IntPtr.Zero)
                {
                    if (warmTarget)
                    {
                        if (OpenLocked()) QueueSilenceLocked();
                    }
                    return;
                }
                if (!warmTarget)
                {
                    if (!AnySoundActiveLocked())
                    {
                        CloseLocked("screen-off release");
                    }
                    return;
                }
                QueueSilenceLocked();
            }
        }

        // Plays the PCM payload bytes [dataOffset, dataOffset + dataLength) from
        // the WAV byte array. Returns false if waveOut failed (caller may fall
        // back to PlaySoundW). Latency covers reset + unpause + copy + write.
        public bool Play(byte[] wav, int dataOffset, int dataLength, out double latencyMs)
        {
            lock (sync)
            {
                latencyMs = 0.0;
                if (wav == null || dataOffset < 0 || dataLength <= 0 || dataOffset + dataLength > wav.Length)
                {
                    return false;
                }
                Stopwatch sw = Stopwatch.StartNew();
                bool wasOpen = (hwo != IntPtr.Zero);
                if (!wasOpen)
                {
                    if (!OpenLocked())
                    {
                        sw.Stop();
                        return false;
                    }
                }
                double now = NowMs();
                bool cold = (!wasOpen) || ((now - streamStartMs) < ColdWindowMs);
                uint rres = Native.waveOutReset(hwo);
                if (rres != WaveOutConst.MmSysErrNoError)
                {
                    Log.Write("WARN waveOutReset res=" + rres.ToString(CultureInfo.InvariantCulture));
                }
                UnprepareAllLocked();

                WaveChunk chunk = soundChunks[soundCursor];
                soundCursor = (soundCursor + 1) % soundChunks.Length;
                int preRollBytes = cold ? (PreRollMs * Mix.ByteRate / 1000) : 0;
                int total = preRollBytes + dataLength;
                if (chunk.Capacity < total)
                {
                    Marshal.FreeHGlobal(chunk.Data);
                    int newCap = total + 4096;
                    chunk.Data = Marshal.AllocHGlobal(newCap);
                    chunk.Capacity = newCap;
                }
                if (preRollBytes > 0)
                {
                    Marshal.Copy(preRollZeros, 0, chunk.Data, preRollBytes);
                }
                Marshal.Copy(wav, dataOffset, new IntPtr(chunk.Data.ToInt64() + preRollBytes), dataLength);
                chunk.Length = total;
                bool ok = PrepareAndWriteLocked(chunk);
                if (ok && warmTarget)
                {
                    QueueSilenceLocked();
                }
                sw.Stop();
                latencyMs = (double)sw.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
                Log.Write("WAVEOUT play bytes=" + dataLength.ToString(CultureInfo.InvariantCulture) +
                    " preRoll=" + (preRollBytes > 0 ? "1" : "0") +
                    " cold=" + (cold ? "1" : "0") +
                    " warm=" + (warmTarget ? "1" : "0") +
                    " ok=" + (ok ? "1" : "0") +
                    " latency=" + latencyMs.ToString("0.00", CultureInfo.InvariantCulture) + "ms");
                return ok;
            }
        }

        private bool OpenLocked()
        {
            if (hwo != IntPtr.Zero) return true;
            WAVEFORMATEX fmt = new WAVEFORMATEX();
            fmt.wFormatTag = (ushort)WaveOutConst.WaveFormatPcm;
            fmt.nChannels = (ushort)Mix.Channels;
            fmt.nSamplesPerSec = (uint)Mix.Rate;
            fmt.nAvgBytesPerSec = (uint)Mix.ByteRate;
            fmt.nBlockAlign = (ushort)Mix.BlockAlign;
            fmt.wBitsPerSample = (ushort)Mix.BitsPerSample;
            fmt.cbSize = 0;
            IntPtr h = IntPtr.Zero;
            uint res = Native.waveOutOpen(out h, WaveMapper, ref fmt, IntPtr.Zero, IntPtr.Zero, WaveOutConst.CallbackNull);
            if (res != WaveOutConst.MmSysErrNoError || h == IntPtr.Zero)
            {
                double now = NowMs();
                if (now - lastOpenFailMs > 5000.0)
                {
                    lastOpenFailMs = now;
                    Log.Write("ERR waveOutOpen res=" + res.ToString(CultureInfo.InvariantCulture));
                }
                return false;
            }
            hwo = h;
            streamStartMs = NowMs();
            for (int i = 0; i < soundChunks.Length; i++) soundChunks[i].Prepared = false;
            for (int i = 0; i < silenceChunks.Length; i++) silenceChunks[i].Prepared = false;
            Log.Write("WAVEOUT open ok warm=" + (warmTarget ? "1" : "0"));
            return true;
        }

        private bool PrepareAndWriteLocked(WaveChunk chunk)
        {
            chunk.ResetHeader(chunk.Length);
            uint res = Native.waveOutPrepareHeader(hwo, chunk.Header, (uint)WaveHdrSize);
            if (res != WaveOutConst.MmSysErrNoError)
            {
                Log.Write("ERR waveOutPrepareHeader res=" + res.ToString(CultureInfo.InvariantCulture));
                chunk.Prepared = false;
                return false;
            }
            chunk.Prepared = true;
            res = Native.waveOutWrite(hwo, chunk.Header, (uint)WaveHdrSize);
            if (res != WaveOutConst.MmSysErrNoError)
            {
                Native.waveOutUnprepareHeader(hwo, chunk.Header, (uint)WaveHdrSize);
                chunk.Prepared = false;
                Log.Write("ERR waveOutWrite res=" + res.ToString(CultureInfo.InvariantCulture));
                return false;
            }
            return true;
        }

        private void UnprepareChunkLocked(WaveChunk chunk)
        {
            if (!chunk.Prepared) return;
            if (hwo != IntPtr.Zero)
            {
                uint res = 0u;
                for (int attempt = 0; attempt < 20; attempt++)
                {
                    res = Native.waveOutUnprepareHeader(hwo, chunk.Header, (uint)WaveHdrSize);
                    if (res != WaveOutConst.WaveErrStillPlaying) break;
                    Thread.Sleep(1);
                }
                if (res != WaveOutConst.MmSysErrNoError)
                {
                    Log.Write("WARN waveOutUnprepareHeader res=" + res.ToString(CultureInfo.InvariantCulture));
                }
            }
            chunk.Prepared = false;
        }

        private void UnprepareAllLocked()
        {
            for (int i = 0; i < soundChunks.Length; i++) UnprepareChunkLocked(soundChunks[i]);
            for (int i = 0; i < silenceChunks.Length; i++) UnprepareChunkLocked(silenceChunks[i]);
        }

        private void QueueSilenceLocked()
        {
            if (hwo == IntPtr.Zero) return;
            for (int i = 0; i < silenceChunks.Length; i++)
            {
                WaveChunk c = silenceChunks[i];
                if (c.Prepared)
                {
                    if (!c.IsDone) continue; // still queued or playing
                    UnprepareChunkLocked(c);
                }
                c.Length = c.Capacity;
                PrepareAndWriteLocked(c);
            }
        }

        private bool AnySoundActiveLocked()
        {
            for (int i = 0; i < soundChunks.Length; i++)
            {
                WaveChunk c = soundChunks[i];
                if (c.Prepared && !c.IsDone) return true;
            }
            return false;
        }

        private void CloseLocked(string reason)
        {
            if (hwo == IntPtr.Zero) return;
            Native.waveOutReset(hwo);
            UnprepareAllLocked();
            uint res = 0u;
            for (int attempt = 0; attempt < 20; attempt++)
            {
                res = Native.waveOutClose(hwo);
                if (res != WaveOutConst.WaveErrStillPlaying) break;
                Thread.Sleep(1);
            }
            if (res != WaveOutConst.MmSysErrNoError)
            {
                Log.Write("WARN waveOutClose res=" + res.ToString(CultureInfo.InvariantCulture));
            }
            hwo = IntPtr.Zero;
            Log.Write("WAVEOUT close (" + reason + ")");
        }

        public void Dispose()
        {
            lock (sync)
            {
                CloseLocked("dispose");
                for (int i = 0; i < soundChunks.Length; i++)
                {
                    try { soundChunks[i].Dispose(); } catch { }
                }
                for (int i = 0; i < silenceChunks.Length; i++)
                {
                    try { silenceChunks[i].Dispose(); } catch { }
                }
            }
        }
    }

    // ============================================================ configuration
    private sealed class Config
    {
        public bool Enabled;
        public int VolumePercent;
        public bool EnableLock;
        public bool EnableLid;
        public bool EnablePogo;
        public bool EnableCharge;

        public string Signature()
        {
            return (Enabled ? "1" : "0") + "|" + VolumePercent.ToString(CultureInfo.InvariantCulture) + "|" +
                (EnableLock ? "1" : "0") + "|" + (EnableLid ? "1" : "0") + "|" +
                (EnablePogo ? "1" : "0") + "|" + (EnableCharge ? "1" : "0");
        }
    }

    private static class ConfigStore
    {
        public static void EnsureDefaults()
        {
            try
            {
                using (RegistryKey key = Registry.CurrentUser.CreateSubKey(ConfigRegPath))
                {
                    if (key == null) return;
                    EnsureDword(key, "Enabled", 1);
                    EnsureDword(key, "VolumePercent", DefaultVolumePercent);
                    EnsureDword(key, "EnableLock", 1);
                    EnsureDword(key, "EnableLid", 1);
                    EnsureDword(key, "EnablePogo", 1);
                    EnsureDword(key, "EnableCharge", 1);
                }
            }
            catch (Exception ex)
            {
                Log.Write("ERR config defaults: " + ex.Message);
            }
        }

        private static void EnsureDword(RegistryKey key, string name, int defaultValue)
        {
            object existing = key.GetValue(name);
            if (existing == null)
            {
                key.SetValue(name, defaultValue, RegistryValueKind.DWord);
            }
        }

        public static Config Load()
        {
            Config c = new Config();
            c.Enabled = true;
            c.VolumePercent = DefaultVolumePercent;
            c.EnableLock = true;
            c.EnableLid = true;
            c.EnablePogo = true;
            c.EnableCharge = true;
            try
            {
                using (RegistryKey key = Registry.CurrentUser.OpenSubKey(ConfigRegPath, false))
                {
                    if (key == null) return c;
                    c.Enabled = ReadInt(key, "Enabled", 1) != 0;
                    c.VolumePercent = ClampInt(ReadInt(key, "VolumePercent", DefaultVolumePercent), 1, 100);
                    c.EnableLock = ReadInt(key, "EnableLock", 1) != 0;
                    c.EnableLid = ReadInt(key, "EnableLid", 1) != 0;
                    c.EnablePogo = ReadInt(key, "EnablePogo", 1) != 0;
                    c.EnableCharge = ReadInt(key, "EnableCharge", 1) != 0;
                }
            }
            catch (Exception ex)
            {
                Log.Write("ERR config load: " + ex.Message);
            }
            return c;
        }

        private static int ReadInt(RegistryKey key, string name, int defaultValue)
        {
            try
            {
                object v = key.GetValue(name);
                if (v == null) return defaultValue;
                return Convert.ToInt32(v, CultureInfo.InvariantCulture);
            }
            catch { return defaultValue; }
        }

        private static int ClampInt(int v, int lo, int hi)
        {
            if (v < lo) return lo;
            if (v > hi) return hi;
            return v;
        }
    }

    // ======================================================= HKLM state readers
    private static void ReadPogoState(out int hallClosed, out int pogoAttached)
    {
        hallClosed = -1;
        pogoAttached = -1;
        try
        {
            using (RegistryKey key = Registry.LocalMachine.OpenSubKey(PogoStateRegPath, false))
            {
                if (key == null) return;
                object vh = key.GetValue("HallClosed");
                if (vh != null)
                {
                    try { hallClosed = Convert.ToInt32(vh, CultureInfo.InvariantCulture); } catch { hallClosed = -1; }
                }
                object vp = key.GetValue("PogoAttached");
                if (vp != null)
                {
                    try { pogoAttached = Convert.ToInt32(vp, CultureInfo.InvariantCulture); } catch { pogoAttached = -1; }
                }
            }
        }
        catch { }
    }

    private static int ReadHallClosedLive()
    {
        try
        {
            using (RegistryKey key = Registry.LocalMachine.OpenSubKey(PogoStateRegPath, false))
            {
                if (key == null) return -1;
                object v = key.GetValue("HallClosed");
                if (v == null) return -1;
                return Convert.ToInt32(v, CultureInfo.InvariantCulture);
            }
        }
        catch { return -1; }
    }

    private static uint ReadFastChargeMode()
    {
        try
        {
            using (RegistryKey key = Registry.LocalMachine.OpenSubKey(QcomPowerStateRegPath, false))
            {
                if (key == null) return 0u;
                object v = key.GetValue("FastChargeMode");
                if (v == null) return 0u;
                int iv = Convert.ToInt32(v, CultureInfo.InvariantCulture);
                if (iv < 0) return 0u;
                return (uint)iv;
            }
        }
        catch { return 0u; }
    }

    private static bool IsAcOnline()
    {
        try
        {
            return SystemInformation.PowerStatus.PowerLineStatus == PowerLineStatus.Online;
        }
        catch { return false; }
    }

    // ================================================================== engine
    private sealed class Engine
    {
        private readonly object sync = new object();
        private readonly SoundBank bank;
        private readonly LowLatencyWavePlayer player;
        private readonly Stopwatch clock = Stopwatch.StartNew();
        private Config config = new Config();
        private string configSignature = "";
        private int loadedVolume = -1;
        private bool baselineDone = false;
        private int lastHall = -1;
        private int lastPogo = -1;
        private bool lastAcOnline = false;
        private uint lastFastChargeMode = 0u;
        private bool plugSessionActive = false;
        private bool fastChargeAnnounced = false;
        private bool fastChargePending = false;
        private double plugChimeUntilMs = -1000000.0;
        private double lastLockMs = -1000000.0;
        private double lastWakeMs = -1000000.0;
        private int lastDisplayState = -1;

        public Engine(SoundBank bank, LowLatencyWavePlayer player)
        {
            this.bank = bank;
            this.player = player;
        }

        private double NowMs()
        {
            return (double)clock.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
        }

        public void InitializeBaseline()
        {
            lock (sync)
            {
                RefreshConfigLocked();
                int hall;
                int pogo;
                ReadPogoState(out hall, out pogo);
                lastHall = hall;
                lastPogo = pogo;
                lastAcOnline = IsAcOnline();
                lastFastChargeMode = ReadFastChargeMode();
                baselineDone = true;
                Log.Write("BASELINE hall=" + lastHall.ToString(CultureInfo.InvariantCulture) +
                    " pogo=" + lastPogo.ToString(CultureInfo.InvariantCulture) +
                    " ac=" + (lastAcOnline ? "1" : "0") +
                    " fcm=" + lastFastChargeMode.ToString(CultureInfo.InvariantCulture));
            }
        }

        public void Tick()
        {
            lock (sync)
            {
                if (player != null) player.Tick();
                double now = NowMs();
                RefreshConfigLocked();
                int hall;
                int pogo;
                ReadPogoState(out hall, out pogo);
                uint fcm = ReadFastChargeMode();
                bool acOnline = IsAcOnline();

                if (!baselineDone)
                {
                    lastHall = hall;
                    lastPogo = pogo;
                    lastAcOnline = acOnline;
                    lastFastChargeMode = fcm;
                    baselineDone = true;
                    Log.Write("BASELINE hall=" + lastHall.ToString(CultureInfo.InvariantCulture) +
                        " pogo=" + lastPogo.ToString(CultureInfo.InvariantCulture) +
                        " ac=" + (lastAcOnline ? "1" : "0") +
                        " fcm=" + lastFastChargeMode.ToString(CultureInfo.InvariantCulture));
                    return;
                }

                // ---- folio lid (HallClosed) edges: 0 -> 1 close, 1 -> 0 open
                if (lastHall >= 0 && hall >= 0 && hall != lastHall)
                {
                    if (lastHall == 0 && hall == 1)
                    {
                        HandleLockFamily("HallClose", SoundEvent.LidClose);
                    }
                    else if (lastHall == 1 && hall == 0)
                    {
                        HandleWakeFamily("HallOpen", SoundEvent.LidOpen);
                    }
                    lastHall = hall;
                }
                else if (hall >= 0)
                {
                    lastHall = hall;
                }

                // ---- magnetic keyboard PogoAttached edges
                if (lastPogo >= 0 && pogo >= 0 && pogo != lastPogo)
                {
                    if (lastPogo == 0 && pogo == 1)
                    {
                        DispatchEvent(SoundEvent.PogoAttach, "PogoAttach");
                    }
                    else if (lastPogo == 1 && pogo == 0)
                    {
                        DispatchEvent(SoundEvent.PogoDetach, "PogoDetach");
                    }
                    lastPogo = pogo;
                }
                else if (pogo >= 0)
                {
                    lastPogo = pogo;
                }

                // ---- AC plug / fast-charge edges
                if (!lastAcOnline && acOnline)
                {
                    plugSessionActive = true;
                    fastChargeAnnounced = false;
                    fastChargePending = false;
                    bool played = DispatchEvent(SoundEvent.ChargePlug, "PowerLineOnline");
                    double guard = played ? ((double)bank.DurationOf(SoundEvent.ChargePlug) + PlugChimeGuardMs) : 0.0;
                    plugChimeUntilMs = now + guard;
                    if (fcm >= FastChargeThresholdMode) fastChargePending = true;
                }
                else if (lastAcOnline && !acOnline)
                {
                    plugSessionActive = false;
                    fastChargeAnnounced = false;
                    fastChargePending = false;
                    Log.Write("CHARGE unplugged session reset");
                }
                else if (acOnline && plugSessionActive)
                {
                    if (fcm >= FastChargeThresholdMode)
                    {
                        if (!fastChargeAnnounced && !fastChargePending)
                        {
                            fastChargePending = true;
                            Log.Write("CHARGE fast-charge mode detected fcm=" + fcm.ToString(CultureInfo.InvariantCulture));
                        }
                    }
                    else
                    {
                        fastChargePending = false;
                    }
                    if (fastChargePending && now >= plugChimeUntilMs)
                    {
                        fastChargePending = false;
                        fastChargeAnnounced = true;
                        DispatchEvent(SoundEvent.ChargeFast, "FastChargeMode=" + fcm.ToString(CultureInfo.InvariantCulture));
                    }
                }

                lastAcOnline = acOnline;
                lastFastChargeMode = fcm;
            }
        }

        // Display state broadcast (0 = off, 1 = on, 2 = dimmed). The first
        // callback after registration (prev == -1) is recorded as baseline and
        // never plays a sound; subsequent 1 -> 0 / 0 -> 1 edges play.
        public void OnDisplayState(int state, string source)
        {
            lock (sync)
            {
                int prev = lastDisplayState;
                if (prev == state) return;
                lastDisplayState = state;
                if (state == DisplayStateOff)
                {
                    bool wasOn = (prev != -1 && prev != DisplayStateOff);
                    if (wasOn)
                    {
                        // Play lock.wav on the still-warm stream BEFORE releasing it.
                        OnLockSignalLocked(source);
                    }
                    else
                    {
                        Log.Write("BASELINE display=0 <- " + source + " (no sound)");
                    }
                    if (player != null) player.SetScreenOn(false);
                }
                else
                {
                    if (player != null) player.SetScreenOn(true);
                    if (prev == DisplayStateOff)
                    {
                        OnWakeSignalLocked(source);
                    }
                    else if (prev == -1)
                    {
                        Log.Write("BASELINE display=" + state.ToString(CultureInfo.InvariantCulture) + " <- " + source + " (no sound)");
                    }
                }
            }
        }

        public void OnSuspendSignal(string source)
        {
            lock (sync)
            {
                int prev = lastDisplayState;
                Log.Write("SUSPEND <- " + source + " prevDisplay=" + prev.ToString(CultureInfo.InvariantCulture));
                if (prev != DisplayStateOff)
                {
                    lastDisplayState = DisplayStateOff;
                    if (prev != -1) OnLockSignalLocked(source);
                    if (player != null) player.SetScreenOn(false);
                }
            }
        }

        public void OnLockSignal(string source)
        {
            lock (sync) { OnLockSignalLocked(source); }
        }

        public void OnWakeSignal(string source)
        {
            lock (sync) { OnWakeSignalLocked(source); }
        }

        private void OnLockSignalLocked(string source)
        {
            // Live HallClosed check lets a lid close pre-empt the generic lock click
            int liveHall = ReadHallClosedLive();
            if (baselineDone && lastHall == 0 && liveHall == 1)
            {
                lastHall = 1;
                HandleLockFamily(source + "|HallEdge", SoundEvent.LidClose);
            }
            else
            {
                HandleLockFamily(source, SoundEvent.Lock);
            }
        }

        private void OnWakeSignalLocked(string source)
        {
            // Live HallClosed check lets a lid open play lid_open.wav cleanly instead of unlock.wav
            int liveHall = ReadHallClosedLive();
            if (baselineDone && lastHall == 1 && liveHall == 0)
            {
                lastHall = 0;
                HandleWakeFamily(source + "|HallEdge", SoundEvent.LidOpen);
            }
            else
            {
                HandleWakeFamily(source, SoundEvent.Unlock);
            }
        }

        private void HandleLockFamily(string source, SoundEvent evt)
        {
            double now = NowMs();
            if (!IsEventEnabled(evt))
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (event disabled)");
                return;
            }
            double elapsed = now - lastLockMs;
            if (elapsed < DedupeMs)
            {
                Log.Write("DEDUPE " + FileOf(evt) + " <- " + source + " (lock-family " +
                    ((int)elapsed).ToString(CultureInfo.InvariantCulture) + "ms < 1200ms)");
                return;
            }
            lastLockMs = now;
            DispatchEvent(evt, source);
        }

        private void HandleWakeFamily(string source, SoundEvent evt)
        {
            double now = NowMs();
            if (!IsEventEnabled(evt))
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (event disabled)");
                return;
            }
            double elapsed = now - lastWakeMs;
            if (elapsed < DedupeMs)
            {
                Log.Write("DEDUPE " + FileOf(evt) + " <- " + source + " (wake-family " +
                    ((int)elapsed).ToString(CultureInfo.InvariantCulture) + "ms < 1200ms)");
                return;
            }
            lastWakeMs = now;
            DispatchEvent(evt, source);
        }

        private bool DispatchEvent(SoundEvent evt, string source)
        {
            if (!config.Enabled)
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (Enabled=0)");
                return false;
            }
            if (!IsEventEnabled(evt))
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (event disabled)");
                return false;
            }
            if (IsQuietTime())
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (QuietHours/PresentationMode)");
                return false;
            }
            if (IsMasterMuted())
            {
                Log.Write("SKIP " + FileOf(evt) + " <- " + source + " (master mute)");
                return false;
            }
            Slot slot = bank.Get(evt);
            if (slot == null || !slot.Ok)
            {
                Log.Write("ERR " + FileOf(evt) + " <- " + source + " (sound not loaded)");
                return false;
            }

            Stopwatch sw = Stopwatch.StartNew();
            bool ok = false;
            bool usedWaveOut = false;
            double latency = 0.0;
            if (slot.Compatible && player != null)
            {
                ok = player.Play(slot.Playback, slot.DataOffset, slot.DataLength, out latency);
                usedWaveOut = ok;
            }
            if (!ok && slot.Pinned)
            {
                sw.Reset();
                sw.Start();
                ok = Native.PlaySoundW(slot.Ptr, IntPtr.Zero, DaemonPlayFlags);
                sw.Stop();
                latency = (double)sw.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
            }
            Log.Write("PLAY " + slot.Spec.FileName + " <- " + source + " ok=" + (ok ? "1" : "0") +
                " engine=" + (usedWaveOut ? "waveOut" : "PlaySoundW") +
                " latency=" + latency.ToString("0.00", CultureInfo.InvariantCulture) + "ms vol=" +
                config.VolumePercent.ToString(CultureInfo.InvariantCulture) + "%");
            return ok;
        }

        private bool IsEventEnabled(SoundEvent evt)
        {
            switch (evt)
            {
                case SoundEvent.Lock:
                case SoundEvent.Unlock:
                    return config.EnableLock;
                case SoundEvent.LidClose:
                case SoundEvent.LidOpen:
                    return config.EnableLid;
                case SoundEvent.PogoAttach:
                case SoundEvent.PogoDetach:
                    return config.EnablePogo;
                case SoundEvent.ChargePlug:
                case SoundEvent.ChargeFast:
                    return config.EnableCharge;
            }
            return false;
        }

        private void RefreshConfigLocked()
        {
            Config c = ConfigStore.Load();
            config = c;
            string sig = c.Signature();
            if (sig != configSignature)
            {
                configSignature = sig;
                Log.Write("CONFIG Enabled=" + (c.Enabled ? "1" : "0") +
                    " VolumePercent=" + c.VolumePercent.ToString(CultureInfo.InvariantCulture) +
                    " EnableLock=" + (c.EnableLock ? "1" : "0") +
                    " EnableLid=" + (c.EnableLid ? "1" : "0") +
                    " EnablePogo=" + (c.EnablePogo ? "1" : "0") +
                    " EnableCharge=" + (c.EnableCharge ? "1" : "0"));
            }
            if (c.VolumePercent != loadedVolume)
            {
                loadedVolume = c.VolumePercent;
                bank.ApplyVolume(c.VolumePercent / 100.0);
                Log.Write("VOLUME rescale -> " + c.VolumePercent.ToString(CultureInfo.InvariantCulture) + "%");
            }
        }

        private static bool IsQuietTime()
        {
            try
            {
                int state;
                int hr = Native.SHQueryUserNotificationState(out state);
                if (hr == 0)
                {
                    if (state == QunsQuietTime || state == QunsPresentationMode) return true;
                }
            }
            catch { }
            return false;
        }

        private static bool IsMasterMuted()
        {
            try
            {
                uint volume;
                uint hr = Native.waveOutGetVolume(IntPtr.Zero, out volume);
                if (hr == 0u && volume == 0u) return true;
            }
            catch { }
            return false;
        }
    }

    // ========================================================== listener window
    // Real hidden Form (owns a true HWND created through the WinForms message
    // pump) registering ALL FOUR display / power / session notifications.
    private sealed class ListenerForm : Form
    {
        private readonly Engine engine;
        private readonly List<Guid> seenGuids = new List<Guid>();
        private IntPtr notifyConsole = IntPtr.Zero;
        private IntPtr notifySessionDisplay = IntPtr.Zero;
        private IntPtr notifyMonitor = IntPtr.Zero;
        private bool wtsRegistered = false;
        private bool disposed = false;

        public ListenerForm(Engine engine)
        {
            this.engine = engine;
            this.Text = "CaihongSoundFX.Listener";
            this.ShowInTaskbar = false;
            this.FormBorderStyle = FormBorderStyle.None;
            this.StartPosition = FormStartPosition.Manual;
            this.Location = new Point(-32000, -32000);
            this.Size = new Size(1, 1);
            this.ShowIcon = false;
            IntPtr h = this.Handle; // force real HWND creation without showing

            this.notifyConsole = RegisterOne(GuidConsoleDisplayState, "CONSOLE_DISPLAY_STATE");
            this.notifySessionDisplay = RegisterOne(GuidSessionDisplayStatus, "SESSION_DISPLAY_STATUS");
            this.notifyMonitor = RegisterOne(GuidMonitorPowerOn, "MONITOR_POWER_ON");

            this.wtsRegistered = Native.WTSRegisterSessionNotification(h, NotifyForThisSession);
            if (!this.wtsRegistered)
            {
                Log.Write("WARN WTSRegisterSessionNotification failed err=" +
                    Marshal.GetLastWin32Error().ToString(CultureInfo.InvariantCulture));
            }
            else
            {
                Log.Write("WTS RegisterSessionNotification OK");
            }
        }

        private IntPtr RegisterOne(Guid g, string name)
        {
            Guid copy = g;
            IntPtr h = Native.RegisterPowerSettingNotification(this.Handle, ref copy, DeviceNotifyWindowHandle);
            if (h == IntPtr.Zero)
            {
                Log.Write("WARN RegisterPowerSettingNotification " + name + " failed err=" +
                    Marshal.GetLastWin32Error().ToString(CultureInfo.InvariantCulture));
            }
            else
            {
                Log.Write("POWER RegisterPowerSettingNotification OK " + name + " guid=" + g.ToString("D"));
            }
            return h;
        }

        private static string GuidNameOf(Guid g)
        {
            if (g == GuidConsoleDisplayState) return "CONSOLE_DISPLAY_STATE";
            if (g == GuidSessionDisplayStatus) return "SESSION_DISPLAY_STATUS";
            if (g == GuidMonitorPowerOn) return "MONITOR_POWER_ON";
            return null;
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WmPowerBroadcast)
            {
                HandlePowerBroadcast(m);
                m.Result = new IntPtr(1);
                return;
            }
            if (m.Msg == WmWtsSessionChange)
            {
                HandleSessionChange(m);
                base.WndProc(ref m);
                return;
            }
            base.WndProc(ref m);
        }

        private void HandlePowerBroadcast(Message m)
        {
            try
            {
                int wParam = m.WParam.ToInt32();
                if (wParam == PbtPowerSettingChange)
                {
                    IntPtr lp = m.LParam;
                    if (lp == IntPtr.Zero)
                    {
                        Log.Write("POWERBC wParam=0x8013 lParam=0");
                        return;
                    }
                    Guid setting = (Guid)Marshal.PtrToStructure(lp, typeof(Guid));
                    int dataLength = Marshal.ReadInt32(lp, PbsDataLengthOffset);
                    int data = -1;
                    if (dataLength >= 4) data = Marshal.ReadInt32(lp, PbsDataOffset);
                    string name = GuidNameOf(setting);
                    Log.Write("POWERBC wParam=0x8013 guid=" + setting.ToString("D") + " (" + (name != null ? name : "UNKNOWN") +
                        ") len=" + dataLength.ToString(CultureInfo.InvariantCulture) +
                        " data=" + data.ToString(CultureInfo.InvariantCulture));
                    bool first = true;
                    for (int i = 0; i < seenGuids.Count; i++)
                    {
                        if (seenGuids[i] == setting) { first = false; break; }
                    }
                    if (first)
                    {
                        seenGuids.Add(setting);
                        Log.Write("BASELINE power guid=" + (name != null ? name : setting.ToString("D")) +
                            " data=" + data.ToString(CultureInfo.InvariantCulture) +
                            " (initial registration callback ignored)");
                    }
                    if (dataLength >= 4 && name != null && engine != null)
                    {
                        engine.OnDisplayState(data, name + (first ? "|BASELINE" : ""));
                    }
                }
                else if (wParam == PbtApmSuspend)
                {
                    Log.Write("POWERBC wParam=0x0004 PBT_APMSUSPEND");
                    if (engine != null) engine.OnSuspendSignal("PBT_APMSUSPEND");
                }
                else if (wParam == PbtApmResumeSuspend)
                {
                    Log.Write("POWERBC wParam=0x0007 PBT_APMRESUMESUSPEND");
                }
                else if (wParam == PbtApmResumeAutomatic)
                {
                    Log.Write("POWERBC wParam=0x0012 PBT_APMRESUMEAUTOMATIC");
                }
                else
                {
                    Log.Write("POWERBC wParam=0x" + wParam.ToString("X4", CultureInfo.InvariantCulture) +
                        " lParam=" + m.LParam.ToInt64().ToString(CultureInfo.InvariantCulture));
                }
            }
            catch (Exception ex)
            {
                Log.Write("ERR power broadcast: " + ex.Message);
            }
        }

        private void HandleSessionChange(Message m)
        {
            try
            {
                int reason = m.WParam.ToInt32();
                long session = m.LParam.ToInt64();
                Log.Write("WTS_SESSION_CHANGE reason=" + reason.ToString(CultureInfo.InvariantCulture) +
                    " session=" + session.ToString(CultureInfo.InvariantCulture));
                if (engine != null)
                {
                    if (reason == WtsSessionLock)
                    {
                        engine.OnLockSignal("WTS_SessionLock");
                    }
                    else if (reason == WtsSessionUnlock)
                    {
                        engine.OnWakeSignal("WTS_SessionUnlock");
                    }
                }
            }
            catch (Exception ex)
            {
                Log.Write("ERR session change: " + ex.Message);
            }
        }

        protected override void Dispose(bool disposing)
        {
            if (!disposed)
            {
                disposed = true;
                try { if (notifyConsole != IntPtr.Zero) Native.UnregisterPowerSettingNotification(notifyConsole); } catch { }
                try { if (notifySessionDisplay != IntPtr.Zero) Native.UnregisterPowerSettingNotification(notifySessionDisplay); } catch { }
                try { if (notifyMonitor != IntPtr.Zero) Native.UnregisterPowerSettingNotification(notifyMonitor); } catch { }
                try { if (wtsRegistered) Native.WTSUnRegisterSessionNotification(this.Handle); } catch { }
            }
            base.Dispose(disposing);
        }
    }

    // ============================================================== CLI options
    private enum RunMode
    {
        Daemon = 0,
        Generate = 1,
        TestAll = 2,
        PlayOne = 3,
        List = 4,
        Help = 5
    }

    private sealed class CliOptions
    {
        public RunMode Mode = RunMode.Daemon;
        public string SoundsDir = DefaultSoundsDir;
        public SoundEvent SingleEvent = SoundEvent.Lock;
        public bool Invalid = false;
        public string Error = "";
    }

    private static CliOptions ParseArgs(string[] args)
    {
        CliOptions o = new CliOptions();
        if (args == null) return o;
        for (int i = 0; i < args.Length; i++)
        {
            string a = args[i];
            if (a == "--generate-sounds")
            {
                o.Mode = RunMode.Generate;
            }
            else if (a == "--test-all")
            {
                o.Mode = RunMode.TestAll;
            }
            else if (a == "--list")
            {
                o.Mode = RunMode.List;
            }
            else if (a == "--help" || a == "-h" || a == "/?" || a == "-?")
            {
                o.Mode = RunMode.Help;
            }
            else if (a == "--sounds-dir")
            {
                if (i + 1 >= args.Length)
                {
                    o.Invalid = true;
                    o.Error = "--sounds-dir requires a directory path";
                    break;
                }
                o.SoundsDir = args[++i];
            }
            else if (a.StartsWith("--sounds-dir=", StringComparison.Ordinal))
            {
                o.SoundsDir = a.Substring("--sounds-dir=".Length);
                if (o.SoundsDir.Length == 0)
                {
                    o.Invalid = true;
                    o.Error = "--sounds-dir= requires a directory path";
                    break;
                }
            }
            else if (a == "--play")
            {
                if (i + 1 >= args.Length)
                {
                    o.Invalid = true;
                    o.Error = "--play requires an event name";
                    break;
                }
                SoundEvent evt;
                if (!TryParseEvent(args[++i], out evt))
                {
                    o.Invalid = true;
                    o.Error = "Unknown event: " + args[i];
                    break;
                }
                o.Mode = RunMode.PlayOne;
                o.SingleEvent = evt;
            }
            else if (a.StartsWith("--play=", StringComparison.Ordinal))
            {
                string name = a.Substring("--play=".Length);
                SoundEvent evt;
                if (!TryParseEvent(name, out evt))
                {
                    o.Invalid = true;
                    o.Error = "Unknown event: " + name;
                    break;
                }
                o.Mode = RunMode.PlayOne;
                o.SingleEvent = evt;
            }
            else
            {
                o.Invalid = true;
                o.Error = "Unknown argument: " + a;
                break;
            }
        }
        return o;
    }

    private static bool TryParseEvent(string name, out SoundEvent evt)
    {
        evt = SoundEvent.Lock;
        if (string.IsNullOrEmpty(name)) return false;
        string key = name.Trim().ToLowerInvariant();
        if (key.EndsWith(".wav", StringComparison.Ordinal)) key = key.Substring(0, key.Length - 4);
        key = key.Replace('-', '_');
        switch (key)
        {
            case "lock": evt = SoundEvent.Lock; return true;
            case "unlock": evt = SoundEvent.Unlock; return true;
            case "lid_close":
            case "lidclose": evt = SoundEvent.LidClose; return true;
            case "lid_open":
            case "lidopen": evt = SoundEvent.LidOpen; return true;
            case "pogo_attach":
            case "pogoattach": evt = SoundEvent.PogoAttach; return true;
            case "pogo_detach":
            case "pogodetach": evt = SoundEvent.PogoDetach; return true;
            case "charge_plug":
            case "chargeplug": evt = SoundEvent.ChargePlug; return true;
            case "charge_fast":
            case "chargefast": evt = SoundEvent.ChargeFast; return true;
        }
        return false;
    }

    private static void PrintUsage()
    {
        Console.WriteLine("CaihongSoundFX - Apple iOS/iPadOS/macOS acoustic sound effects (pack " + PackVersion + ") for OnePlus Pad Pro (WoA)");
        Console.WriteLine();
        Console.WriteLine("Usage:");
        Console.WriteLine("  CaihongSoundFX.exe                 Run event-driven daemon (single instance)");
        Console.WriteLine("  CaihongSoundFX.exe --generate-sounds");
        Console.WriteLine("                                     Create / refresh apple-v2 48 kHz 16-bit stereo WAVs");
        Console.WriteLine("  CaihongSoundFX.exe --test-all      Play all 8 sound effects sequentially");
        Console.WriteLine("  CaihongSoundFX.exe --play <event>  Play one event and exit");
        Console.WriteLine("  CaihongSoundFX.exe --list          Print the sound palette table");
        Console.WriteLine("  CaihongSoundFX.exe --sounds-dir <dir>");
        Console.WriteLine("                                     Override sounds directory (default " + DefaultSoundsDir + ")");
        Console.WriteLine("  CaihongSoundFX.exe --help          Show this help");
        Console.WriteLine();
        Console.WriteLine("Events: lock, unlock, lid_close, lid_open, pogo_attach, pogo_detach, charge_plug, charge_fast");
        Console.WriteLine("Config: HKCU\\" + ConfigRegPath + " (Enabled, VolumePercent, EnableLock, EnableLid, EnablePogo, EnableCharge)");
    }

    // ===================================================================== CLI
    private static int RunCli(CliOptions opt)
    {
        if (opt.Mode == RunMode.Help)
        {
            PrintUsage();
            return 0;
        }
        if (opt.Mode == RunMode.List)
        {
            Console.WriteLine("Palette (Apple pack " + PackVersion + ", 48 kHz / 16-bit / stereo PCM, dir=" + opt.SoundsDir + "):");
            for (int i = 0; i < Specs.Length; i++)
            {
                SoundSpec sp = Specs[i];
                Console.WriteLine("  " + sp.Event.ToString().PadRight(10) + " " + sp.FileName.PadRight(16) + " " +
                    sp.DurationMs.ToString(CultureInfo.InvariantCulture).PadLeft(3) + "ms  " + sp.Description);
            }
            return 0;
        }
        if (opt.Mode == RunMode.Generate)
        {
            int written = SoundFiles.EnsureAll(opt.SoundsDir, false);
            string packVer = SoundFiles.ReadPackVersion(opt.SoundsDir);
            Console.WriteLine("Sounds dir: " + opt.SoundsDir + " pack=" + (packVer.Length > 0 ? packVer : "none") +
                " target=" + PackVersion + " (wrote " + written.ToString(CultureInfo.InvariantCulture) +
                " file(s); existing files kept when pack is current or custom.flag present)");
            for (int i = 0; i < Specs.Length; i++)
            {
                Console.WriteLine("  " + Path.Combine(opt.SoundsDir, Specs[i].FileName));
            }
            return 0;
        }

        // PlayOne / TestAll: preview modes (explicit user request, ignores Quiet Hours)
        SoundFiles.EnsureAll(opt.SoundsDir, false);
        Config cfg = ConfigStore.Load();
        using (SoundBank bank = new SoundBank(opt.SoundsDir))
        using (LowLatencyWavePlayer player = new LowLatencyWavePlayer())
        {
            int loaded = bank.LoadAll(cfg.VolumePercent / 100.0);
            Console.WriteLine("Loaded " + loaded.ToString(CultureInfo.InvariantCulture) + "/8 sound(s) from " + opt.SoundsDir +
                " at VolumePercent=" + cfg.VolumePercent.ToString(CultureInfo.InvariantCulture) + "% (pack " + PackVersion + ")");
            if (loaded <= 0)
            {
                Console.Error.WriteLine("No sounds available.");
                return 1;
            }
            player.SetScreenOn(true);
            Thread.Sleep(60);
            if (opt.Mode == RunMode.PlayOne)
            {
                Slot slot = bank.Get(opt.SingleEvent);
                if (slot == null || !slot.Ok)
                {
                    Console.Error.WriteLine("Sound not available: " + FileOf(opt.SingleEvent));
                    return 1;
                }
                double dispatchMs = 0.0;
                Stopwatch sw = Stopwatch.StartNew();
                bool ok = false;
                bool usedWaveOut = false;
                if (slot.Compatible)
                {
                    ok = player.Play(slot.Playback, slot.DataOffset, slot.DataLength, out dispatchMs);
                    usedWaveOut = ok;
                }
                if (!ok && slot.Pinned)
                {
                    sw.Reset();
                    sw.Start();
                    ok = Native.PlaySoundW(slot.Ptr, IntPtr.Zero, CliPlayFlags);
                    sw.Stop();
                    dispatchMs = (double)sw.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
                }
                sw.Stop();
                if (ok) Thread.Sleep(slot.DurationMs + 60);
                Console.WriteLine("PLAY " + slot.Spec.FileName + " (" + slot.DurationMs.ToString(CultureInfo.InvariantCulture) +
                    "ms) ok=" + (ok ? "1" : "0") + " engine=" + (usedWaveOut ? "waveOut" : "PlaySoundW") +
                    " dispatch=" + dispatchMs.ToString("0.00", CultureInfo.InvariantCulture) + "ms");
                return ok ? 0 : 1;
            }

            bool allOk = true;
            for (int i = 0; i < Specs.Length; i++)
            {
                SoundEvent evt = Specs[i].Event;
                Slot slot = bank.Get(evt);
                if (slot == null || !slot.Ok)
                {
                    Console.WriteLine("SKIP " + Specs[i].FileName + " (not loaded)");
                    allOk = false;
                    continue;
                }
                double dispatchMs = 0.0;
                bool ok = false;
                bool usedWaveOut = false;
                if (slot.Compatible)
                {
                    ok = player.Play(slot.Playback, slot.DataOffset, slot.DataLength, out dispatchMs);
                    usedWaveOut = ok;
                }
                if (!ok && slot.Pinned)
                {
                    Stopwatch sw2 = Stopwatch.StartNew();
                    ok = Native.PlaySoundW(slot.Ptr, IntPtr.Zero, CliPlayFlags);
                    sw2.Stop();
                    dispatchMs = (double)sw2.ElapsedTicks * 1000.0 / (double)Stopwatch.Frequency;
                }
                Console.WriteLine("[" + (i + 1).ToString(CultureInfo.InvariantCulture) + "/8] " +
                    slot.Spec.FileName.PadRight(16) + " " +
                    slot.DurationMs.ToString(CultureInfo.InvariantCulture).PadLeft(3) + "ms ok=" +
                    (ok ? "1" : "0") + " engine=" + (usedWaveOut ? "waveOut" : "PlaySoundW") +
                    " dispatch=" + dispatchMs.ToString("0.00", CultureInfo.InvariantCulture) + "ms");
                if (!ok) allOk = false;
                Thread.Sleep(slot.DurationMs + 80);
            }
            Console.WriteLine(allOk ? "All 8 sound effects played." : "Some sound effects failed to play.");
            return allOk ? 0 : 1;
        }
    }

    // ================================================================== daemon
    private static volatile Engine engine = null;

    [STAThread]
    private static int Main(string[] args)
    {
        CliOptions opt = ParseArgs(args);
        if (opt.Mode != RunMode.Daemon || opt.Invalid)
        {
            AttachParentConsole();
        }
        if (opt.Invalid)
        {
            Console.Error.WriteLine("CaihongSoundFX: " + opt.Error);
            PrintUsage();
            return 2;
        }
        if (opt.Mode != RunMode.Daemon)
        {
            try
            {
                return RunCli(opt);
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine("CaihongSoundFX error: " + ex.Message);
                return 1;
            }
        }
        return RunDaemon(opt);
    }

    private static void AttachParentConsole()
    {
        try { Native.AttachConsole(0xFFFFFFFFu); } catch { }
    }

    private static int RunDaemon(CliOptions opt)
    {
        Log.Init(DefaultLogPath);
        Mutex mutex = null;
        bool ownsMutex = false;
        try
        {
            bool createdNew = false;
            try
            {
                mutex = new Mutex(true, SingletonMutexName, out createdNew);
            }
            catch (UnauthorizedAccessException)
            {
                Log.Write("WARN global mutex access denied, falling back to Local namespace");
                mutex = new Mutex(true, @"Local\CaihongSoundFX_Singleton", out createdNew);
            }
            if (!createdNew)
            {
                Log.Write("ALREADY RUNNING - duplicate instance exiting");
                return 0;
            }
            ownsMutex = true;

            ConfigStore.EnsureDefaults();
            int written = SoundFiles.EnsureAll(opt.SoundsDir, true);
            string packVer = SoundFiles.ReadPackVersion(opt.SoundsDir);
            Config cfg = ConfigStore.Load();
            Log.Write("START soundsDir=" + opt.SoundsDir + " pack=" + (packVer.Length > 0 ? packVer : "none") +
                " target=" + PackVersion + " written=" + written.ToString(CultureInfo.InvariantCulture) +
                " volumePercent=" + cfg.VolumePercent.ToString(CultureInfo.InvariantCulture) +
                " enabled=" + (cfg.Enabled ? "1" : "0"));

            using (SoundBank bank = new SoundBank(opt.SoundsDir))
            using (LowLatencyWavePlayer player = new LowLatencyWavePlayer())
            {
                int loaded = bank.LoadAll(cfg.VolumePercent / 100.0);
                Engine eng = new Engine(bank, player);
                engine = eng;
                eng.InitializeBaseline();
                Log.Write("READY loaded=" + loaded.ToString(CultureInfo.InvariantCulture) + "/8 watchMs=" +
                    WatchIntervalMs.ToString(CultureInfo.InvariantCulture) + " dedupeMs=1200 preRollMs=45 keepAliveChunkMs=250");
                using (ListenerForm form = new ListenerForm(eng))
                {
                    SystemEvents.SessionSwitch += new SessionSwitchEventHandler(OnSessionSwitch);
                    WinTimer timer = new WinTimer();
                    timer.Interval = WatchIntervalMs;
                    timer.Tick += new EventHandler(OnTimerTick);
                    timer.Start();
                    Log.Write("LOOP message pump running");
                    try
                    {
                        Application.Run(new ApplicationContext());
                    }
                    finally
                    {
                        timer.Stop();
                        timer.Dispose();
                        SystemEvents.SessionSwitch -= new SessionSwitchEventHandler(OnSessionSwitch);
                        engine = null;
                        Log.Write("STOP message pump exited");
                    }
                }
            }
        }
        catch (Exception ex)
        {
            Log.Write("FATAL " + ex.GetType().Name + ": " + ex.Message);
            return 1;
        }
        finally
        {
            if (ownsMutex && mutex != null)
            {
                try { mutex.ReleaseMutex(); } catch { }
            }
            if (mutex != null)
            {
                try { mutex.Dispose(); } catch { }
            }
        }
        return 0;
    }

    private static void OnTimerTick(object sender, EventArgs e)
    {
        Engine eng = engine;
        if (eng == null) return;
        try { eng.Tick(); }
        catch (Exception ex) { Log.Write("ERR tick: " + ex.Message); }
    }

    private static void OnSessionSwitch(object sender, SessionSwitchEventArgs e)
    {
        Engine eng = engine;
        if (eng == null) return;
        try
        {
            if (e.Reason == SessionSwitchReason.SessionLock)
            {
                eng.OnLockSignal("SessionLock");
            }
            else if (e.Reason == SessionSwitchReason.SessionUnlock)
            {
                eng.OnWakeSignal("SessionUnlock");
            }
        }
        catch (Exception ex)
        {
            Log.Write("ERR session switch: " + ex.Message);
        }
    }
}