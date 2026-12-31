// ============================================================================
//  CaihongBootSwitch.cs -- Single-Slot 3-in-1 UEFI Zero-GPT Boot Switcher
//                          (v2.1.0-sdam-direct-safe)
//  OnePlus Pad Pro (OPD2404 / caihong / SM8650) Windows 11 ARM64 (WoA)
//
//  One-click direct boot uses ONLY the PMK8550 SDAM2 hardware mailbox through
//  the QcomPower vendor control device (\\.\CaihongBacklight,
//  IOCTL_CAIHONG_SET_BOOT_TARGET = 0x0029A408):
//    --to-android -> 0x594B4853 "SHKY" -> direct ColorOS 16 (skips Sharky Boot Menu)
//    --to-macos   -> 0x4D4B4853 "SHKM" -> one-shot direct macOS 27 (skips menu)
//    --to-menu    -> 0x00000000        -> Sharky Boot Menu
//
//  Every mailbox write is read back and verified before the clean reboot
//  (shutdown.exe /r /t 2 /f). There is ZERO disk/partition-table I/O code in
//  this executable (100% zero GPT writes; no raw disk device is ever opened).
//
//  Build (.NET Framework 4.x csc.exe, C# 5.0):
//    C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /noconfig
//      /target:exe /optimize+ /platform:anycpu /r:mscorlib.dll /r:System.dll
//      CaihongBootSwitch.cs
// ============================================================================

using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace CaihongBootSwitchTool
{
    internal static class Program
    {
        private const string Version = "2.1.0-sdam-direct-safe";

        /* QcomPower control device: \DosDevices\CaihongBacklight -> \\.\CaihongBacklight */
        private const string ControlDevicePath = @"\\.\CaihongBacklight";
        private const uint IOCTL_CAIHONG_SET_BOOT_TARGET = 0x0029A408u;

        /* Strictly whitelisted SDAM2 (PPID 0x085, 0x70..0x73) boot-target magics. */
        private const uint TargetMenu = 0x00000000u;
        private const uint TargetAndroid = 0x594B4853u; // "SHKY" -> ColorOS 16
        private const uint TargetMacOS = 0x4D4B4853u;   // "SHKM" -> macOS 27 one-shot

        private const uint GENERIC_READ = 0x80000000u;
        private const uint GENERIC_WRITE = 0x40000000u;
        private const uint FILE_SHARE_READ = 0x00000001u;
        private const uint FILE_SHARE_WRITE = 0x00000002u;
        private const uint OPEN_EXISTING = 3u;
        private static readonly IntPtr INVALID_HANDLE_VALUE = new IntPtr(-1);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CreateFileW(
            string lpFileName,
            uint dwDesiredAccess,
            uint dwShareMode,
            IntPtr lpSecurityAttributes,
            uint dwCreationDisposition,
            uint dwFlagsAndAttributes,
            IntPtr hTemplateFile);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DeviceIoControl(
            IntPtr hDevice,
            uint dwIoControlCode,
            byte[] lpInBuffer,
            uint nInBufferSize,
            byte[] lpOutBuffer,
            uint nOutBufferSize,
            out uint lpBytesReturned,
            IntPtr lpOverlapped);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CloseHandle(IntPtr hObject);

        private static int Main(string[] args)
        {
            bool dryRun = false;
            bool noReboot = false;
            bool strict = false;
            string mode = "--to-menu";

            if (args != null)
            {
                for (int i = 0; i < args.Length; i++)
                {
                    string a = (args[i] ?? "").Trim().ToLowerInvariant();
                    if (a == "--dry-run") dryRun = true;
                    else if (a == "--no-reboot") noReboot = true;
                    else if (a == "--strict") strict = true;
                    else if (a == "--inspect" || a == "--to-android" || a == "--to-macos" || a == "--to-menu" || a == "--version" || a == "-h" || a == "--help")
                    {
                        mode = a;
                    }
                }
            }

            if (mode == "--version" || mode == "-h" || mode == "--help")
            {
                PrintUsage();
                return 0;
            }

            if (mode == "--inspect")
            {
                return RunInspect();
            }

            uint magic;
            string targetName;
            string magicName;
            if (mode == "--to-android")
            {
                magic = TargetAndroid;
                targetName = "ColorOS 16 direct boot (skips Sharky Boot Menu)";
                magicName = "SHKY";
            }
            else if (mode == "--to-macos")
            {
                magic = TargetMacOS;
                targetName = "macOS 27 one-shot direct boot (skips Sharky Boot Menu)";
                magicName = "SHKM";
            }
            else
            {
                mode = "--to-menu";
                magic = TargetMenu;
                targetName = "Sharky Boot Menu";
                magicName = "(clear)";
            }

            Console.WriteLine("[CaihongBootSwitch " + Version + "] mode=" + mode +
                              " target=" + targetName +
                              " sdam2=0x" + magic.ToString("X8") + " " + magicName);

            if (dryRun)
            {
                Console.WriteLine("[CaihongBootSwitch] --dry-run: skipping SDAM2 mailbox write and reboot.");
                return 0;
            }

            string detail;
            bool mailboxOk = TryWriteBootTarget(magic, out detail);
            if (mailboxOk)
            {
                Console.WriteLine("[CaihongBootSwitch] SDAM2 mailbox write verified: wrote 0x" +
                                  magic.ToString("X8") + ", readback 0x" + magic.ToString("X8") + ".");
            }
            else
            {
                Console.Error.WriteLine("[CaihongBootSwitch] WARN: SDAM2 hardware mailbox write failed: " + detail);
                if (strict)
                {
                    Console.Error.WriteLine("[CaihongBootSwitch] --strict: aborting without reboot.");
                    return 2;
                }
                if (magic == TargetMenu)
                {
                    Console.WriteLine("[CaihongBootSwitch] Fallback: clean reboot to Sharky Boot Menu.");
                }
                else
                {
                    Console.WriteLine("[CaihongBootSwitch] Fallback: QcomPower control device/IOCTL unavailable -> " +
                                      "clean reboot to Sharky Boot Menu (pass --strict to fail instead).");
                }
            }

            if (noReboot)
            {
                Console.WriteLine("[CaihongBootSwitch] --no-reboot: skipping shutdown.exe.");
                return 0;
            }

            return TriggerCleanReboot();
        }

        private static void PrintUsage()
        {
            Console.WriteLine("CaihongBootSwitch " + Version + " (single-slot 3-in-1 UEFI; zero disk/GPT writes)");
            Console.WriteLine("Usage: CaihongBootSwitch [--to-android | --to-macos | --to-menu | --inspect]");
            Console.WriteLine("                           [--dry-run] [--no-reboot] [--strict]");
            Console.WriteLine("  --to-android  write SDAM2 0x594B4853 \"SHKY\" -> direct ColorOS 16, then reboot");
            Console.WriteLine("  --to-macos    write SDAM2 0x4D4B4853 \"SHKM\" -> one-shot direct macOS 27, then reboot");
            Console.WriteLine("  --to-menu     write SDAM2 0x00000000        -> Sharky Boot Menu, then reboot");
            Console.WriteLine("  --inspect     print control device + SDAM2 mode status (read-only safe)");
            Console.WriteLine("  --dry-run     print the plan without touching the mailbox or rebooting");
            Console.WriteLine("  --no-reboot   perform the SDAM2 mailbox write/readback verify but do not reboot");
            Console.WriteLine("  --strict      exit 2 without reboot if the QcomPower SDAM2 IOCTL fails");
        }

        private static int RunInspect()
        {
            Console.WriteLine("CaihongBootSwitch " + Version);
            Console.WriteLine("Mode: single-slot 3-in-1 UEFI (Sharky Boot Menu on boot_a) + PMK8550 SDAM2 hardware mailbox.");
            Console.WriteLine("Disk/GPT writes: PERMANENTLY DISABLED (100% read-only safe; no disk I/O code in this tool).");
            Console.WriteLine("SDAM2 mailbox map (PMK8550 PPID 0x085, bytes 0x70..0x73):");
            Console.WriteLine("  0x00000000        -> Sharky Boot Menu (clear)");
            Console.WriteLine("  0x594B4853 SHKY   -> direct ColorOS 16 boot (skips menu; consumed+cleared by BootShim)");
            Console.WriteLine("  0x4D4B4853 SHKM   -> one-shot direct macOS 27 boot (skips menu; consumed+cleared by UEFI)");

            IntPtr h = INVALID_HANDLE_VALUE;
            try
            {
                h = CreateFileW(ControlDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero,
                                OPEN_EXISTING, 0u, IntPtr.Zero);
                if (h == INVALID_HANDLE_VALUE || h == IntPtr.Zero)
                {
                    int err = Marshal.GetLastWin32Error();
                    Console.WriteLine("QcomPower control device " + ControlDevicePath + ": UNAVAILABLE (" +
                                      DescribeWin32Error(err) + ")");
                    Console.WriteLine("  Switching will log a warning and fall back to a clean reboot into Sharky Boot Menu.");
                    return 0;
                }
            }
            catch (Exception ex)
            {
                Console.WriteLine("QcomPower control device " + ControlDevicePath + ": ERROR (" + ex.Message + ")");
                Console.WriteLine("  Switching will log a warning and fall back to a clean reboot into Sharky Boot Menu.");
                return 0;
            }
            finally
            {
                if (h != INVALID_HANDLE_VALUE && h != IntPtr.Zero)
                {
                    CloseHandle(h);
                }
            }

            Console.WriteLine("QcomPower control device " + ControlDevicePath + ": AVAILABLE");
            Console.WriteLine("  ioctl=0x" + IOCTL_CAIHONG_SET_BOOT_TARGET.ToString("X8") +
                              " (METHOD_BUFFERED, FILE_WRITE_ACCESS, QcomPower >= 2.6.4.0)");
            Console.WriteLine("  IOCTL is write+readback-verified only (no destructive probe); any pending one-shot magic is");
            Console.WriteLine("  consumed and cleared by UEFI on the next boot before OS handoff.");
            return 0;
        }

        private static bool TryWriteBootTarget(uint magic, out string detail)
        {
            detail = "";
            IntPtr h = INVALID_HANDLE_VALUE;
            try
            {
                h = CreateFileW(ControlDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, IntPtr.Zero,
                                OPEN_EXISTING, 0u, IntPtr.Zero);
                if (h == INVALID_HANDLE_VALUE || h == IntPtr.Zero)
                {
                    int err = Marshal.GetLastWin32Error();
                    detail = "CreateFileW(" + ControlDevicePath + ") failed: " + DescribeWin32Error(err);
                    return false;
                }

                byte[] inBuf = BitConverter.GetBytes(magic);
                byte[] outBuf = new byte[4];
                uint returned = 0u;
                bool ok = DeviceIoControl(h, IOCTL_CAIHONG_SET_BOOT_TARGET,
                                          inBuf, (uint)inBuf.Length,
                                          outBuf, (uint)outBuf.Length,
                                          out returned, IntPtr.Zero);
                if (!ok)
                {
                    int err = Marshal.GetLastWin32Error();
                    detail = "DeviceIoControl(0x" + IOCTL_CAIHONG_SET_BOOT_TARGET.ToString("X8") +
                             ") failed: " + DescribeWin32Error(err);
                    return false;
                }
                if (returned < 4u)
                {
                    detail = "DeviceIoControl returned " + returned.ToString() + " bytes (expected 4)";
                    return false;
                }

                uint readback = BitConverter.ToUInt32(outBuf, 0);
                if (readback != magic)
                {
                    detail = "SDAM2 readback mismatch: wrote 0x" + magic.ToString("X8") +
                             ", read back 0x" + readback.ToString("X8");
                    return false;
                }
                return true;
            }
            catch (Exception ex)
            {
                detail = "SDAM2 mailbox exception: " + ex.Message;
                return false;
            }
            finally
            {
                if (h != INVALID_HANDLE_VALUE && h != IntPtr.Zero)
                {
                    CloseHandle(h);
                }
            }
        }

        private static int TriggerCleanReboot()
        {
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo("shutdown.exe", "/r /t 2 /f");
                psi.CreateNoWindow = true;
                psi.UseShellExecute = false;
                psi.WindowStyle = ProcessWindowStyle.Hidden;
                Process.Start(psi);
                Console.WriteLine("[CaihongBootSwitch] Clean reboot triggered (shutdown.exe /r /t 2 /f).");
                return 0;
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine("[CaihongBootSwitch] Reboot failed: " + ex.Message);
                return 1;
            }
        }

        private static string DescribeWin32Error(int err)
        {
            string name;
            switch (err)
            {
                case 1: name = "ERROR_INVALID_FUNCTION"; break;
                case 2: name = "ERROR_FILE_NOT_FOUND"; break;
                case 3: name = "ERROR_PATH_NOT_FOUND"; break;
                case 5: name = "ERROR_ACCESS_DENIED"; break;
                case 50: name = "ERROR_NOT_SUPPORTED"; break;
                case 87: name = "ERROR_INVALID_PARAMETER"; break;
                default: name = "Win32 error"; break;
            }
            return name + " " + err.ToString();
        }
    }
}
