// CaihongCornerGuard.cs
// Userspace Rounded-Corner Safe-Area Manager for OnePlus Pad Pro (OPD2404, 3000x2120 @ 200% DPI)
// Version 1.2.0 - instant apply from ROG Ally Command Center SE / CLI + zero-flicker maximize nudge.
// Target: Windows 11 ARM64, .NET Framework 4.0 / C# 5.0 (csc.exe /noconfig compatible).
// Zero kernel risk, zero Explorer injection, fully reversible.
//
// Modes (accepted as numeric 0/1/2 AND as strings everywhere: CLI --mode and HKCU Mode value):
//   workarea-only (1) - DEFAULT SAFE MODE: horizontal InsetPx (auto-scaled 32 px @ 3000x2120) +
//                       TopInsetPx (0 px), SPI_SETWORKAREA + zero-flicker SetWindowPos nudge of
//                       visible maximized windows + centered taskbar (TaskbarAl=1 registry pref only).
//   smart         (2) - workarea-only behavior with auto-scaled 36 px horizontal inset, 12 px
//                       default top inset when TopInsetPx == 0, fullscreen auto-bypass (restores the
//                       full 3000x2120 work area for D3D/borderless fullscreen apps) + optional
//                       opt-in taskbar resize.
//   off           (0) - Clean restore of WorkArea (0,0,fullW,fullH-taskbarH), tracked Explorer prefs,
//                       and taskbar windows only if previously resized by explicit opt-in.
//
// Control Center / CLI default action (v1.2.0):
//   `CaihongCornerGuard.exe --mode 2 --inset 28` (as sent by ArmouryCornerGuard.TryInvokeCli):
//     * mode 0 (off)          -> saves Mode=0, stops daemon, restores WorkArea/prefs immediately.
//     * mode 1 / 2 (active)   -> saves config, applies --once immediately (SPI_SETWORKAREA +
//                                zero-flicker maximized-window SetWindowPos nudge), then notifies
//                                a running daemon via named event Local\CaihongCornerGuard_Reload
//                                or spawns a detached --daemon child when none is running.
//
// Zero-flicker design:
//   - AppBars are NOT used at all: multiple hidden AppBar windows fought
//     Explorer/Shell_TrayWnd and caused DWM flashing/layout storms.
//   - Shell_TrayWnd is NEVER moved by default; SetWindowPos on taskbars is gated behind the
//     explicit opt-in --resize-taskbar (OFF by default).
//   - NudgeMaximizedWindows resizes maximized windows directly with SetWindowPos to the safe
//     rect expanded by the invisible border (wa.Left - borderPad, wa.Top - borderPad,
//     wa.Width + 2*borderPad, wa.Height + 2*borderPad, SWP_NOZORDER | SWP_NOACTIVATE |
//     SWP_FRAMECHANGED). ShowWindow(SW_MAXIMIZE) on an already-maximized window is often a
//     no-op on Windows 11 and is kept only as a last-resort fallback.
//   - Watchdog verifies SPI_GETWORKAREA and re-applies SPI_SETWORKAREA only on real mismatch,
//     debounced by >= 2000 ms cooldown with exponential backoff up to 30 s, and NEVER nudges
//     or re-maximizes windows in the timer loop.
//   - --restore builds a valid RECT (0, 0, fullW, fullH - taskbarH) and logs exact Win32 error.
//   - Every apply / restore / reload / daemon event is appended with a timestamp to
//     C:\WinCaihong\CaihongCornerGuard.log.
//
// CLI:
//   --mode <0|1|2|smart|workarea-only|off>  Select operating mode (0=off, 1=workarea-only, 2=smart).
//   --inset <px|auto>                  Physical-pixel horizontal inset (auto: 32 px workarea-only,
//                                      36 px smart @ 3000x2120).
//   --top-inset <px>                   Optional top inset (default 0 px; smart uses 12 px if 0).
//   --monitor <internal|primary|all>   Target monitor scope (default internal).
//   --center-taskbar                   Write TaskbarAl=1 (default in workarea-only and smart).
//   --no-center-taskbar                Do not modify TaskbarAl.
//   --hide-widgets                     Opt-in: write TaskbarDa=0 (hide Widgets button).
//   --show-widgets                     Restore/show Widgets button (default).
//   --resize-taskbar                   Opt-in: SetWindowPos Shell_TrayWnd inset (OFF by default, can fight XAML taskbar).
//   --no-resize-taskbar                Keep taskbar window untouched (default).
//   --auto-bypass                      Pause insets for fullscreen apps (default in smart mode).
//   --no-auto-bypass                   Disable fullscreen auto-bypass.
//   --once                             Apply once and exit (never spawns/notifies daemon).
//   --daemon                           Run background watchdog + tray icon.
//   --restore                          Restore everything and stop daemon (alias: --mode 0).
//   --status                           Print read-only status.
//   --help                             Print usage.

using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32;

namespace CaihongWoA.CornerGuard
{
    internal static class Native
    {
        internal const string VERSION = "1.2.0";

        internal const int MODE_OFF = 0;
        internal const int MODE_WORKAREA_ONLY = 1;
        internal const int MODE_SMART = 2;

        internal const int SCOPE_INTERNAL = 0;
        internal const int SCOPE_PRIMARY = 1;
        internal const int SCOPE_ALL = 2;

        internal const uint SPI_GETWORKAREA = 0x0030;
        internal const uint SPI_SETWORKAREA = 0x002F;
        internal const uint SPIF_SENDCHANGE = 0x0002;
        internal const uint MONITORINFOF_PRIMARY = 0x00000001;
        internal const uint MONITOR_DEFAULTTONEAREST = 0x00000002;

        internal const int GWL_STYLE = -16;
        internal const int GWL_EXSTYLE = -20;
        internal const int WS_CAPTION = 0x00C00000;
        internal const int WS_POPUP = unchecked((int)0x80000000);
        internal const int WS_EX_TOOLWINDOW = 0x00000080;

        internal const uint SWP_NOSIZE = 0x0001;
        internal const uint SWP_NOMOVE = 0x0002;
        internal const uint SWP_NOZORDER = 0x0004;
        internal const uint SWP_NOACTIVATE = 0x0010;
        internal const uint SWP_FRAMECHANGED = 0x0020;

        internal const int SW_MAXIMIZE = 3;

        // Invisible resize border of a maximized window: SM_CXSIZEFRAME + SM_CXPADDEDBORDER.
        internal const int SM_CXSIZEFRAME = 32;
        internal const int SM_CXPADDEDBORDER = 92;

        // Read-only AppBar position/state queries only (never register AppBars).
        internal const uint ABM_GETSTATE = 0x00000004;
        internal const uint ABM_GETTASKBARPOS = 0x00000005;

        internal const uint ABE_LEFT = 0;
        internal const uint ABE_TOP = 1;
        internal const uint ABE_RIGHT = 2;
        internal const uint ABE_BOTTOM = 3;

        internal const uint ABS_AUTOHIDE = 0x1;

        internal const int ABN_STATECHANGE = 0;
        internal const int ABN_POSCHANGED = 1;
        internal const int ABN_FULLSCREENAPP = 2;
        internal const int ABN_WINDOWARRANGE = 3;

        internal const int QUNS_BUSY = 2;
        internal const int QUNS_RUNNING_D3D_FULL_SCREEN = 3;

        internal const uint NIM_ADD = 0;
        internal const uint NIM_MODIFY = 1;
        internal const uint NIM_DELETE = 2;
        internal const uint NIM_SETVERSION = 4;

        internal const uint NIF_MESSAGE = 0x1;
        internal const uint NIF_ICON = 0x2;
        internal const uint NIF_TIP = 0x4;
        internal const uint NIF_INFO = 0x10;
        internal const uint NIF_SHOWTIP = 0x80;

        internal const uint NOTIFYICON_VERSION_4 = 4;
        internal const uint NIIF_INFO = 0x1;
        internal const uint NIIF_NOSOUND = 0x10;

        internal const uint WM_NULL = 0x0000;
        internal const uint WM_CLOSE = 0x0010;
        internal const uint WM_QUIT = 0x0012;
        internal const uint WM_SETTINGCHANGE = 0x001A;
        internal const uint WM_SYSCOMMAND = 0x0112;
        internal const uint SC_MAXIMIZE = 0xF030;
        internal const uint WM_CONTEXTMENU = 0x007B;
        internal const uint WM_DISPLAYCHANGE = 0x007E;
        internal const uint WM_LBUTTONUP = 0x0202;
        internal const uint WM_RBUTTONUP = 0x0205;
        internal const uint WM_DPICHANGED = 0x02E0;
        internal const uint WM_USER = 0x0400;
        internal const uint NIN_SELECT = 0x0400;
        internal const uint NIN_KEYSELECT = 0x0401;
        internal const uint WM_TRAY_CALLBACK = 0x0470;

        internal const uint PM_REMOVE = 0x0001;
        internal const uint QS_ALLINPUT = 0x04FF;
        internal const uint MWMO_INPUTAVAILABLE = 0x0004;
        internal const uint WAIT_OBJECT_0 = 0x00000000;
        internal const uint WAIT_ABANDONED = 0x00000080;
        internal const uint WAIT_TIMEOUT = 0x00000102;

        internal const uint MF_STRING = 0x0000;
        internal const uint MF_CHECKED = 0x0008;
        internal const uint MF_SEPARATOR = 0x0800;
        internal const uint TPM_RIGHTBUTTON = 0x0002;
        internal const uint TPM_BOTTOMALIGN = 0x0020;
        internal const uint TPM_RETURNCMD = 0x0100;

        internal const uint DWMWA_CLOAKED = 14;

        internal const uint SYNCHRONIZE = 0x00100000;
        internal const uint MUTEX_MODIFY_STATE = 0x00000001;
        internal const uint EVENT_MODIFY_STATE = 0x0002;
        internal const int ERROR_ALREADY_EXISTS = 183;

        internal const int IDI_APPLICATION = 32512;

        internal const string REG_ROOT = "Software\\CaihongWoA\\CornerGuard";
        internal const string REG_EXPLORER_ADV = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
        internal const string MUTEX_NAME = "Local\\CaihongCornerGuardDaemonMutex";
        internal const string RELOAD_EVENT_NAME = "Local\\CaihongCornerGuard_Reload";
        internal const string LEGACY_RELOAD_EVENT_NAME = "Local\\CaihongCornerGuardReloadEvent";
        internal const string ACK_EVENT_NAME = "Local\\CaihongCornerGuardAckEvent";
        internal const string WINDOW_CLASS_NAME = "CaihongCornerGuardHiddenWindow";
        internal const string LOG_PATH = "C:\\WinCaihong\\CaihongCornerGuard.log";
        internal const string LOG_DIR = "C:\\WinCaihong";

        [StructLayout(LayoutKind.Sequential)]
        internal struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;

            public int Width
            {
                get { return Right - Left; }
            }

            public int Height
            {
                get { return Bottom - Top; }
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        internal struct POINT
        {
            public int X;
            public int Y;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        internal struct MONITORINFOEXW
        {
            public uint cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
            public string szDevice;
        }

        [StructLayout(LayoutKind.Sequential)]
        internal struct APPBARDATA
        {
            public uint cbSize;
            public IntPtr hWnd;
            public uint uCallbackMessage;
            public uint uEdge;
            public RECT rc;
            public IntPtr lParam;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        internal struct NOTIFYICONDATAW
        {
            public int cbSize;
            public IntPtr hWnd;
            public uint uID;
            public uint uFlags;
            public uint uCallbackMessage;
            public IntPtr hIcon;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
            public string szTip;
            public uint dwState;
            public uint dwStateMask;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
            public string szInfo;
            public uint uVersion;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
            public string szInfoTitle;
            public uint dwInfoFlags;
            public Guid guidItem;
            public IntPtr hBalloonIcon;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        internal struct WNDCLASSEXW
        {
            public uint cbSize;
            public uint style;
            public IntPtr lpfnWndProc;
            public int cbClsExtra;
            public int cbWndExtra;
            public IntPtr hInstance;
            public IntPtr hIcon;
            public IntPtr hCursor;
            public IntPtr hbrBackground;
            public string lpszMenuName;
            public string lpszClassName;
            public IntPtr hIconSm;
        }

        [StructLayout(LayoutKind.Sequential)]
        internal struct MSG
        {
            public IntPtr hwnd;
            public uint message;
            public UIntPtr wParam;
            public IntPtr lParam;
            public uint time;
            public int ptX;
            public int ptY;
        }

        internal delegate bool MonitorEnumProc(IntPtr hMonitor, IntPtr hdcMonitor, ref RECT lprcMonitor, IntPtr dwData);
        internal delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [UnmanagedFunctionPointer(CallingConvention.Winapi)]
        internal delegate IntPtr WndProc(IntPtr hWnd, uint msg, UIntPtr wParam, IntPtr lParam);

        // user32.dll
        [DllImport("user32.dll", SetLastError = true)]
        internal static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

        [DllImport("user32.dll", SetLastError = true)]
        internal static extern bool SetProcessDPIAware();

        [DllImport("user32.dll")]
        internal static extern uint GetDpiForSystem();

        [DllImport("user32.dll")]
        internal static extern int GetSystemMetrics(int nIndex);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern bool SystemParametersInfoW(uint uiAction, uint uiParam, ref RECT pvParam, uint fWinIni);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool EnumDisplayMonitors(IntPtr hdc, IntPtr lprcClip, MonitorEnumProc lpfnEnum, IntPtr dwData);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool GetMonitorInfoW(IntPtr hMonitor, ref MONITORINFOEXW lpmi);

        [DllImport("user32.dll")]
        internal static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint dwFlags);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr FindWindowW(string lpClassName, string lpWindowName);

        [DllImport("user32.dll")]
        internal static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

        [DllImport("user32.dll")]
        internal static extern bool IsWindowVisible(IntPtr hWnd);

        [DllImport("user32.dll")]
        internal static extern bool IsWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        internal static extern bool IsZoomed(IntPtr hWnd);

        [DllImport("user32.dll")]
        internal static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

        [DllImport("user32.dll", SetLastError = true)]
        internal static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

        [DllImport("user32.dll")]
        internal static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

        [DllImport("user32.dll")]
        internal static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll")]
        internal static extern int GetWindowLongW(IntPtr hWnd, int nIndex);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern int GetClassNameW(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern int GetWindowTextW(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

        [DllImport("user32.dll")]
        internal static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll")]
        internal static extern bool GetCursorPos(out POINT lpPoint);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern ushort RegisterClassExW(ref WNDCLASSEXW lpwcx);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern bool UnregisterClassW(string lpClassName, IntPtr hInstance);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr CreateWindowExW(uint dwExStyle, string lpClassName, string lpWindowName, uint dwStyle, int x, int y, int nWidth, int nHeight, IntPtr hWndParent, IntPtr hMenu, IntPtr hInstance, IntPtr lpParam);

        [DllImport("user32.dll")]
        internal static extern bool DestroyWindow(IntPtr hWnd);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern IntPtr DefWindowProcW(IntPtr hWnd, uint msg, UIntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool PeekMessageW(out MSG lpMsg, IntPtr hWnd, uint wMsgFilterMin, uint wMsgFilterMax, uint wRemoveMsg);

        [DllImport("user32.dll")]
        internal static extern bool TranslateMessage(ref MSG lpMsg);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern IntPtr DispatchMessageW(ref MSG lpMsg);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool PostMessageW(IntPtr hWnd, uint Msg, UIntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        internal static extern bool SetForegroundWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        internal static extern uint MsgWaitForMultipleObjectsEx(uint nCount, IntPtr[] pHandles, uint dwMilliseconds, uint dwWakeMask, uint dwFlags);

        [DllImport("user32.dll")]
        internal static extern IntPtr CreatePopupMenu();

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool AppendMenuW(IntPtr hMenu, uint uFlags, UIntPtr uIDNewItem, string lpNewItem);

        [DllImport("user32.dll")]
        internal static extern IntPtr TrackPopupMenuEx(IntPtr hMenu, uint uFlags, int x, int y, IntPtr hwnd, IntPtr lptpm);

        [DllImport("user32.dll")]
        internal static extern bool DestroyMenu(IntPtr hMenu);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        internal static extern IntPtr LoadIconW(IntPtr hInstance, IntPtr lpIconName);

        // shell32.dll
        [DllImport("shell32.dll")]
        internal static extern UIntPtr SHAppBarMessage(uint dwMessage, ref APPBARDATA pData);

        [DllImport("shell32.dll")]
        internal static extern int SHQueryUserNotificationState(out int pState);

        [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
        internal static extern bool Shell_NotifyIconW(uint dwMessage, ref NOTIFYICONDATAW lpData);

        // kernel32.dll
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr CreateMutexW(IntPtr lpMutexAttributes, bool bInitialOwner, string lpName);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr OpenMutexW(uint dwDesiredAccess, bool bInheritHandle, string lpName);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr CreateEventW(IntPtr lpEventAttributes, bool bManualReset, bool bInitialState, string lpName);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr OpenEventW(uint dwDesiredAccess, bool bInheritHandle, string lpName);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool SetEvent(IntPtr hEvent);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool ResetEvent(IntPtr hEvent);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern uint WaitForSingleObject(IntPtr hHandle, uint dwMilliseconds);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool ReleaseMutex(IntPtr hMutex);

        [DllImport("kernel32.dll", SetLastError = true)]
        internal static extern bool CloseHandle(IntPtr hObject);

        [DllImport("kernel32.dll")]
        internal static extern uint GetCurrentProcessId();

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        internal static extern IntPtr GetModuleHandleW(string lpModuleName);

        // dwmapi.dll
        [DllImport("dwmapi.dll")]
        internal static extern int DwmGetWindowAttribute(IntPtr hwnd, uint dwAttribute, out int pvAttribute, int cbAttribute);

        // shcore.dll
        [DllImport("shcore.dll")]
        internal static extern int GetDpiForMonitor(IntPtr hmonitor, int dpiType, out uint dpiX, out uint dpiY);

        internal static bool RectEquals(RECT a, RECT b, int tolerance)
        {
            return Math.Abs(a.Left - b.Left) <= tolerance &&
                   Math.Abs(a.Top - b.Top) <= tolerance &&
                   Math.Abs(a.Right - b.Right) <= tolerance &&
                   Math.Abs(a.Bottom - b.Bottom) <= tolerance;
        }

        internal static bool RectIntersects(RECT a, RECT b)
        {
            return a.Left < b.Right && a.Right > b.Left && a.Top < b.Bottom && a.Bottom > b.Top;
        }

        internal static string RectToString(RECT r)
        {
            return string.Format(CultureInfo.InvariantCulture, "({0},{1})-({2},{3}) {4}x{5}", r.Left, r.Top, r.Right, r.Bottom, r.Width, r.Height);
        }
    }

    // Timestamped append-only log at C:\WinCaihong\CaihongCornerGuard.log (best-effort, never throws).
    internal static class CornerLog
    {
        private static readonly object s_Lock = new object();

        internal static string LogPath
        {
            get { return Native.LOG_PATH; }
        }

        internal static void Write(string message)
        {
            try
            {
                string line = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture)
                    + " [pid " + Native.GetCurrentProcessId().ToString(CultureInfo.InvariantCulture) + "] "
                    + (message == null ? "" : message) + "\r\n";
                lock (s_Lock)
                {
                    try
                    {
                        if (!Directory.Exists(Native.LOG_DIR)) Directory.CreateDirectory(Native.LOG_DIR);
                    }
                    catch
                    {
                    }
                    for (int attempt = 0; attempt < 3; attempt++)
                    {
                        try
                        {
                            using (FileStream fs = new FileStream(Native.LOG_PATH, FileMode.Append, FileAccess.Write, FileShare.ReadWrite))
                            using (StreamWriter sw = new StreamWriter(fs, new UTF8Encoding(false)))
                            {
                                sw.Write(line);
                            }
                            break;
                        }
                        catch
                        {
                        }
                    }
                }
            }
            catch
            {
            }
        }
    }

    internal sealed class CornerConfig
    {
        // DEFAULT SAFE MODE: workarea-only (ZERO Shell_TrayWnd fighting, ZERO AppBar spam).
        internal int Mode = Native.MODE_WORKAREA_ONLY;
        internal int InsetPx = 32;
        internal bool InsetAuto = true;
        internal int TopInsetPx = 0;
        internal bool CenterTaskbar = true;
        internal bool HideWidgets = false;
        internal bool ResizeTaskbar = false;
        internal bool AutoBypassFullscreen = true;
        internal int MonitorScope = Native.SCOPE_INTERNAL;

        internal void Clamp()
        {
            if (Mode < Native.MODE_OFF || Mode > Native.MODE_SMART) Mode = Native.MODE_SMART;
            if (InsetPx < 0) InsetPx = 0;
            if (InsetPx > 160) InsetPx = 160;
            if (TopInsetPx < 0) TopInsetPx = 0;
            if (TopInsetPx > 120) TopInsetPx = 120;
            if (MonitorScope < Native.SCOPE_INTERNAL || MonitorScope > Native.SCOPE_ALL) MonitorScope = Native.SCOPE_INTERNAL;
        }

        internal static CornerConfig Load()
        {
            CornerConfig c = new CornerConfig();
            try
            {
                using (RegistryKey k = Registry.CurrentUser.OpenSubKey(Native.REG_ROOT, false))
                {
                    if (k != null)
                    {
                        // Mode accepts BOTH DWORD 0/1/2 and REG_SZ "off"/"workarea-only"/"smart".
                        c.Mode = ReadMode(k, "Mode", c.Mode);
                        c.InsetPx = ReadInt(k, "InsetPx", c.InsetPx);
                        c.InsetAuto = ReadInt(k, "InsetAuto", c.InsetAuto ? 1 : 0) != 0;
                        c.TopInsetPx = ReadInt(k, "TopInsetPx", c.TopInsetPx);
                        c.CenterTaskbar = ReadInt(k, "CenterTaskbar", c.CenterTaskbar ? 1 : 0) != 0;
                        c.HideWidgets = ReadInt(k, "HideWidgets", c.HideWidgets ? 1 : 0) != 0;
                        c.ResizeTaskbar = ReadInt(k, "ResizeTaskbar", c.ResizeTaskbar ? 1 : 0) != 0;
                        c.AutoBypassFullscreen = ReadInt(k, "AutoBypassFullscreen", c.AutoBypassFullscreen ? 1 : 0) != 0;
                        c.MonitorScope = ReadInt(k, "MonitorScope", c.MonitorScope);
                    }
                }
            }
            catch
            {
            }
            c.Clamp();
            return c;
        }

        internal void Save()
        {
            Clamp();
            try
            {
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(Native.REG_ROOT))
                {
                    if (k == null) return;
                    k.SetValue("Mode", Mode, RegistryValueKind.DWord);
                    k.SetValue("InsetPx", InsetPx, RegistryValueKind.DWord);
                    k.SetValue("InsetAuto", InsetAuto ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue("TopInsetPx", TopInsetPx, RegistryValueKind.DWord);
                    k.SetValue("CenterTaskbar", CenterTaskbar ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue("HideWidgets", HideWidgets ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue("ResizeTaskbar", ResizeTaskbar ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue("AutoBypassFullscreen", AutoBypassFullscreen ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue("MonitorScope", MonitorScope, RegistryValueKind.DWord);
                }
            }
            catch
            {
            }
        }

        internal static int ClampMode(int mode)
        {
            if (mode < Native.MODE_OFF || mode > Native.MODE_SMART) return Native.MODE_WORKAREA_ONLY;
            return mode;
        }

        // Reads HKCU Mode accepting BOTH DWORD (0/1/2) and REG_SZ ("off"/"workarea-only"/"smart").
        internal static int ReadMode(RegistryKey key, string name, int defaultValue)
        {
            try
            {
                object o = key.GetValue(name, null);
                if (o == null) return defaultValue;
                if (o is int) return ClampMode((int)o);
                if (o is long) return ClampMode((int)(long)o);
                string s = o as string;
                if (s != null)
                {
                    int parsed = ParseMode(s);
                    if (parsed >= 0) return parsed;
                    int v;
                    if (int.TryParse(s.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out v)) return ClampMode(v);
                }
            }
            catch
            {
            }
            return defaultValue;
        }

        internal static int ReadInt(RegistryKey key, string name, int defaultValue)
        {
            try
            {
                object o = key.GetValue(name, null);
                if (o == null) return defaultValue;
                if (o is int) return (int)o;
                if (o is long) return (int)(long)o;
                if (o is string)
                {
                    int v;
                    if (int.TryParse((string)o, NumberStyles.Integer, CultureInfo.InvariantCulture, out v)) return v;
                }
            }
            catch
            {
            }
            return defaultValue;
        }

        internal static string ModeName(int mode)
        {
            if (mode == Native.MODE_SMART) return "smart";
            if (mode == Native.MODE_WORKAREA_ONLY) return "workarea-only";
            return "off";
        }

        internal static string ModeDescription(int mode)
        {
            if (mode == Native.MODE_SMART) return "Smart Safe-Area (36px Auto WorkArea + 12px Top Default + Centered Taskbar + Fullscreen Auto-Bypass + Opt-in ResizeTaskbar)";
            if (mode == Native.MODE_WORKAREA_ONLY) return "Safe WorkArea Inset (32px Auto) + Centered Taskbar (Taskbar Window Untouched, No AppBars)";
            return "Off / Restored";
        }

        internal static int ParseMode(string s)
        {
            if (s == null) return -1;
            string t = s.Trim().ToLowerInvariant();
            if (t == "smart" || t == "full" || t == "corner-safe" || t == "corner-safe-full" || t == "mode2" || t == "2") return Native.MODE_SMART;
            if (t == "workarea-only" || t == "workarea" || t == "work-area" || t == "workarea_only" || t == "minimal" || t == "mode1" || t == "1") return Native.MODE_WORKAREA_ONLY;
            if (t == "off" || t == "restore" || t == "none" || t == "mode0" || t == "0") return Native.MODE_OFF;
            return -1;
        }

        internal static int ParseMonitorScope(string s)
        {
            if (s == null) return -1;
            string t = s.Trim().ToLowerInvariant();
            if (t == "internal" || t == "panel" || t == "tablet") return Native.SCOPE_INTERNAL;
            if (t == "primary") return Native.SCOPE_PRIMARY;
            if (t == "all") return Native.SCOPE_ALL;
            return -1;
        }
    }

    internal sealed class MonitorInfo
    {
        internal IntPtr Handle;
        internal string DeviceName = "";
        internal Native.RECT MonitorRect;
        internal Native.RECT WorkRect;
        internal bool IsPrimary;
        internal uint DpiX = 96;
        internal uint DpiY = 96;
    }

    internal static class CornerGuardEngine
    {
        private const int CHANGED_TASKBAR_AL = 1;
        private const int CHANGED_TASKBAR_DA = 2;

        // Anti-loop debounce constants (must be >= 2000 ms).
        internal const int WORKAREA_COOLDOWN_MS = 2000;
        internal const int WORKAREA_BACKOFF_MAX_MS = 30000;
        internal const int NUDGE_COOLDOWN_MS = 2000;

        private static List<MonitorInfo> s_MonitorSink;
        private static uint s_LastNudgeTick;

        private static IntPtr s_NudgeMonitorHandle;
        private static Native.RECT s_NudgeDesired;
        private static Native.RECT s_NudgeTarget;
        private static int s_NudgeExamined;
        private static int s_NudgeCount;

        private static List<IntPtr> s_TaskbarSink;

        internal static void EnableDpiAwareness()
        {
            try
            {
                Native.SetProcessDpiAwarenessContext(new IntPtr(-4));
                return;
            }
            catch
            {
            }
            try
            {
                Native.SetProcessDPIAware();
            }
            catch
            {
            }
        }

        internal static uint SafeGetSystemDpi()
        {
            try
            {
                uint d = Native.GetDpiForSystem();
                if (d >= 96) return d;
            }
            catch
            {
            }
            return 96;
        }

        internal static List<MonitorInfo> EnumerateMonitors()
        {
            List<MonitorInfo> list = new List<MonitorInfo>();
            s_MonitorSink = list;
            try
            {
                Native.MonitorEnumProc proc = new Native.MonitorEnumProc(MonitorEnumCallback);
                Native.EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, proc, IntPtr.Zero);
            }
            catch
            {
            }
            s_MonitorSink = null;
            return list;
        }

        private static bool MonitorEnumCallback(IntPtr hMonitor, IntPtr hdcMonitor, ref Native.RECT lprcMonitor, IntPtr dwData)
        {
            try
            {
                Native.MONITORINFOEXW mi = new Native.MONITORINFOEXW();
                mi.cbSize = (uint)Marshal.SizeOf(typeof(Native.MONITORINFOEXW));
                mi.szDevice = "";
                if (Native.GetMonitorInfoW(hMonitor, ref mi))
                {
                    MonitorInfo info = new MonitorInfo();
                    info.Handle = hMonitor;
                    info.DeviceName = mi.szDevice == null ? "" : mi.szDevice;
                    info.MonitorRect = mi.rcMonitor;
                    info.WorkRect = mi.rcWork;
                    info.IsPrimary = (mi.dwFlags & Native.MONITORINFOF_PRIMARY) != 0;
                    uint dx = 0;
                    uint dy = 0;
                    bool gotDpi = false;
                    try
                    {
                        if (Native.GetDpiForMonitor(hMonitor, 0, out dx, out dy) == 0 && dx > 0)
                        {
                            info.DpiX = dx;
                            info.DpiY = dy;
                            gotDpi = true;
                        }
                    }
                    catch
                    {
                    }
                    if (!gotDpi)
                    {
                        uint sysDpi = SafeGetSystemDpi();
                        info.DpiX = sysDpi;
                        info.DpiY = sysDpi;
                    }
                    if (s_MonitorSink != null) s_MonitorSink.Add(info);
                }
            }
            catch
            {
            }
            return true;
        }

        internal static MonitorInfo FindMonitorByHandle(List<MonitorInfo> list, IntPtr hMonitor)
        {
            foreach (MonitorInfo m in list)
            {
                if (m.Handle == hMonitor) return m;
            }
            return null;
        }

        internal static MonitorInfo GetMonitorForWindow(List<MonitorInfo> all, IntPtr hwnd)
        {
            IntPtr hmon = Native.MonitorFromWindow(hwnd, Native.MONITOR_DEFAULTTONEAREST);
            return FindMonitorByHandle(all, hmon);
        }

        internal static bool IsInternalPanelCandidate(MonitorInfo m)
        {
            int w = m.MonitorRect.Width;
            int h = m.MonitorRect.Height;
            if ((w == 3000 && h == 2120) || (w == 2120 && h == 3000)) return true;
            if (string.Equals(m.DeviceName, "\\\\.\\DISPLAY1", StringComparison.OrdinalIgnoreCase)) return true;
            return false;
        }

        internal static List<MonitorInfo> SelectTargetMonitors(CornerConfig cfg)
        {
            List<MonitorInfo> all = EnumerateMonitors();
            if (cfg.MonitorScope == Native.SCOPE_ALL) return all;

            List<MonitorInfo> res = new List<MonitorInfo>();
            if (cfg.MonitorScope == Native.SCOPE_PRIMARY)
            {
                foreach (MonitorInfo m in all)
                {
                    if (m.IsPrimary) res.Add(m);
                }
            }
            else
            {
                foreach (MonitorInfo m in all)
                {
                    if (IsInternalPanelCandidate(m)) res.Add(m);
                }
            }

            if (res.Count == 0)
            {
                foreach (MonitorInfo m in all)
                {
                    if (m.IsPrimary)
                    {
                        res.Add(m);
                        break;
                    }
                }
            }
            if (res.Count == 0 && all.Count > 0) res.Add(all[0]);
            return res;
        }

        internal static bool IsTarget(List<MonitorInfo> targets, MonitorInfo m)
        {
            if (m == null || targets == null) return false;
            foreach (MonitorInfo t in targets)
            {
                if (t.Handle == m.Handle) return true;
            }
            return false;
        }

        internal static void ResolveInsets(MonitorInfo mon, CornerConfig cfg, out int insetPx, out int topInsetPx)
        {
            int longEdge = 3000;
            if (mon != null)
            {
                int w = mon.MonitorRect.Width;
                int h = mon.MonitorRect.Height;
                longEdge = Math.Max(w, h);
                if (longEdge <= 0) longEdge = 3000;
            }

            if (cfg.InsetAuto)
            {
                // workarea-only (1): 32 px @ 3000x2120; smart (2): 36 px @ 3000x2120.
                if (cfg.Mode == Native.MODE_SMART)
                {
                    insetPx = (int)Math.Round(36.0 * (double)longEdge / 3000.0, MidpointRounding.AwayFromZero);
                }
                else
                {
                    insetPx = (int)Math.Round(32.0 * (double)longEdge / 3000.0, MidpointRounding.AwayFromZero);
                }
            }
            else
            {
                insetPx = cfg.InsetPx;
            }

            if (insetPx < 0) insetPx = 0;
            if (insetPx > 160) insetPx = 160;

            topInsetPx = cfg.TopInsetPx;
            if (topInsetPx < 0) topInsetPx = 0;
            if (topInsetPx > 120) topInsetPx = 120;
            // Smart mode default top inset: 12 px so even tall top corners clear 100%.
            if (cfg.Mode == Native.MODE_SMART && topInsetPx == 0) topInsetPx = 12;
        }

        internal static bool GetTaskbarPos(out Native.RECT rc, out uint edge, out bool autoHide)
        {
            Native.APPBARDATA abd = new Native.APPBARDATA();
            abd.cbSize = (uint)Marshal.SizeOf(typeof(Native.APPBARDATA));
            UIntPtr r = Native.SHAppBarMessage(Native.ABM_GETTASKBARPOS, ref abd);
            Native.APPBARDATA st = new Native.APPBARDATA();
            st.cbSize = (uint)Marshal.SizeOf(typeof(Native.APPBARDATA));
            UIntPtr sr = Native.SHAppBarMessage(Native.ABM_GETSTATE, ref st);
            uint state = (uint)sr.ToUInt64();
            autoHide = (state & Native.ABS_AUTOHIDE) != 0;
            rc = abd.rc;
            edge = abd.uEdge;
            return r.ToUInt64() != 0UL;
        }

        internal static Native.RECT GetNaturalWorkArea(MonitorInfo mon)
        {
            Native.RECT n = mon.MonitorRect;
            Native.RECT tb;
            uint edge;
            bool autoHide;
            bool applied = false;
            if (GetTaskbarPos(out tb, out edge, out autoHide))
            {
                if (!autoHide && tb.Width > 0 && tb.Height > 0 && Native.RectIntersects(tb, mon.MonitorRect))
                {
                    applied = true;
                    if (edge == Native.ABE_LEFT)
                    {
                        if (tb.Right > n.Left && tb.Right < n.Right) n.Left = tb.Right;
                    }
                    else if (edge == Native.ABE_TOP)
                    {
                        if (tb.Bottom > n.Top && tb.Bottom < n.Bottom) n.Top = tb.Bottom;
                    }
                    else if (edge == Native.ABE_RIGHT)
                    {
                        if (tb.Left < n.Right && tb.Left > n.Left) n.Right = tb.Left;
                    }
                    else
                    {
                        if (tb.Top < n.Bottom && tb.Top > n.Top) n.Bottom = tb.Top;
                    }
                }
            }
            if (!applied)
            {
                // Fallback when ABM_GETTASKBARPOS is unavailable (non-interactive / Explorer restarting):
                // read the taskbar window rect directly, read-only, no SetWindowPos.
                IntPtr tray = Native.FindWindowW("Shell_TrayWnd", null);
                if (tray != IntPtr.Zero)
                {
                    Native.RECT tr;
                    if (Native.GetWindowRect(tray, out tr) && tr.Width > 0 && tr.Height > 0 && Native.RectIntersects(tr, mon.MonitorRect))
                    {
                        bool trayHorizontal = tr.Width >= tr.Height;
                        if (trayHorizontal && tr.Width >= mon.MonitorRect.Width / 2 && tr.Top > mon.MonitorRect.Top && tr.Top < n.Bottom)
                        {
                            n.Bottom = tr.Top;
                        }
                        else if (!trayHorizontal && tr.Height >= mon.MonitorRect.Height / 2 && tr.Left > mon.MonitorRect.Left && tr.Left < n.Right)
                        {
                            n.Right = tr.Left;
                        }
                    }
                }
            }
            if (n.Right < n.Left + 200) n.Right = n.Left + 200;
            if (n.Bottom < n.Top + 200) n.Bottom = n.Top + 200;
            return n;
        }

        internal static int GetTaskbarHeight(MonitorInfo mon)
        {
            if (mon == null) return 0;
            Native.RECT natural = GetNaturalWorkArea(mon);
            int h = mon.MonitorRect.Bottom - natural.Bottom;
            if (h < 0) h = 0;
            if (h > mon.MonitorRect.Height / 2) h = 0;
            return h;
        }

        // Builds the clean restore RECT: (0, 0, fullW, fullH - taskbarH) for the primary panel
        // (monitor origin + fullW x fullH - taskbarH for non-origin panels).
        internal static Native.RECT BuildRestoreWorkArea(MonitorInfo mon)
        {
            Native.RECT m = mon.MonitorRect;
            int fullW = m.Width;
            int fullH = m.Height;
            int taskbarH = GetTaskbarHeight(mon);
            if (taskbarH < 0) taskbarH = 0;
            if (taskbarH > fullH / 2) taskbarH = 0;
            Native.RECT r = new Native.RECT();
            r.Left = m.Left;
            r.Top = m.Top;
            r.Right = m.Left + fullW;
            r.Bottom = m.Top + fullH - taskbarH;
            if (r.Bottom <= r.Top + 100) r.Bottom = m.Bottom;
            return r;
        }

        internal static Native.RECT GetSafeWorkArea(MonitorInfo mon, int insetPx, int topInsetPx)
        {
            Native.RECT w = GetNaturalWorkArea(mon);
            w.Left += insetPx;
            w.Right -= insetPx;
            w.Top += topInsetPx;
            if (w.Right < w.Left + 200) w.Right = w.Left + 200;
            if (w.Bottom < w.Top + 200) w.Bottom = w.Top + 200;
            return w;
        }

        internal static bool GetWorkArea(out Native.RECT rc)
        {
            Native.RECT r = new Native.RECT();
            try
            {
                if (Native.SystemParametersInfoW(Native.SPI_GETWORKAREA, 0, ref r, 0))
                {
                    rc = r;
                    return true;
                }
            }
            catch
            {
            }
            rc = new Native.RECT();
            return false;
        }

        // SPI_SETWORKAREA with full diagnostics: tries SPIF_SENDCHANGE first, then falls back
        // to no-broadcast, and always reports the exact Win32 error code on failure.
        internal static bool SetWorkAreaChecked(Native.RECT rc, out int win32Error, out bool usedNoBroadcast)
        {
            win32Error = 0;
            usedNoBroadcast = false;
            Native.RECT r = rc;
            try
            {
                if (Native.SystemParametersInfoW(Native.SPI_SETWORKAREA, 0, ref r, Native.SPIF_SENDCHANGE))
                {
                    return true;
                }
                win32Error = Marshal.GetLastWin32Error();
                r = rc;
                if (Native.SystemParametersInfoW(Native.SPI_SETWORKAREA, 0, ref r, 0))
                {
                    usedNoBroadcast = true;
                    return true;
                }
                int err2 = Marshal.GetLastWin32Error();
                if (err2 != 0) win32Error = err2;
                return false;
            }
            catch (Exception ex)
            {
                win32Error = Marshal.GetHRForException(ex);
                return false;
            }
        }

        internal static bool SetWorkArea(Native.RECT rc)
        {
            int err;
            bool noBroadcast;
            return SetWorkAreaChecked(rc, out err, out noBroadcast);
        }

        internal static string FormatWin32Error(int err)
        {
            if (err == 0) return "0 (no Win32 error code)";
            try
            {
                return err.ToString(CultureInfo.InvariantCulture) + " (" + new Win32Exception(err).Message + ")";
            }
            catch
            {
                return err.ToString(CultureInfo.InvariantCulture);
            }
        }

        internal static List<IntPtr> GetTaskbarWindows()
        {
            List<IntPtr> list = new List<IntPtr>();
            IntPtr main = Native.FindWindowW("Shell_TrayWnd", null);
            if (main != IntPtr.Zero) list.Add(main);

            s_TaskbarSink = list;
            try
            {
                Native.EnumWindowsProc proc = new Native.EnumWindowsProc(EnumSecondaryTaskbarCallback);
                Native.EnumWindows(proc, IntPtr.Zero);
            }
            catch
            {
            }
            s_TaskbarSink = null;
            return list;
        }

        private static bool EnumSecondaryTaskbarCallback(IntPtr hWnd, IntPtr lParam)
        {
            try
            {
                StringBuilder sb = new StringBuilder(64);
                Native.GetClassNameW(hWnd, sb, sb.Capacity);
                string cls = sb.ToString();
                if (string.Equals(cls, "Shell_SecondaryTrayWnd", StringComparison.OrdinalIgnoreCase))
                {
                    if (s_TaskbarSink != null && !s_TaskbarSink.Contains(hWnd)) s_TaskbarSink.Add(hWnd);
                }
            }
            catch
            {
            }
            return true;
        }

        internal static Native.RECT ComputeTaskbarInsetRect(Native.RECT current, Native.RECT mon, int insetPx, bool horizontal)
        {
            Native.RECT r = current;
            if (horizontal)
            {
                r.Left = mon.Left + insetPx;
                r.Right = mon.Right - insetPx;
                if (r.Right < r.Left + 100)
                {
                    r.Left = mon.Left;
                    r.Right = mon.Right;
                }
            }
            else
            {
                r.Top = mon.Top + insetPx;
                r.Bottom = mon.Bottom - insetPx;
                if (r.Bottom < r.Top + 20)
                {
                    r.Top = mon.Top;
                    r.Bottom = mon.Bottom;
                }
            }
            return r;
        }

        // Optional opt-in ONLY (--resize-taskbar): outer taskbars are resized with SetWindowPos
        // to clear the rounded corners. OFF by default because Windows 11 XAML Taskbar fights
        // external SetWindowPos and triggers Explorer/DWM re-layout loops. Never called in a
        // timer loop when ResizeTaskbar is false; returns 0 immediately without touching windows.
        internal static int SyncAllTaskbars(List<MonitorInfo> targets, CornerConfig cfg, bool bypass)
        {
            if (!cfg.ResizeTaskbar) return 0;

            int changed = 0;
            List<MonitorInfo> all = EnumerateMonitors();
            List<IntPtr> wins = GetTaskbarWindows();
            foreach (IntPtr hwnd in wins)
            {
                Native.RECT tr;
                if (!Native.GetWindowRect(hwnd, out tr)) continue;
                if (tr.Width <= 0 || tr.Height <= 0) continue;

                MonitorInfo mon = GetMonitorForWindow(all, hwnd);
                if (mon == null) continue;

                bool isTarget = IsTarget(targets, mon);
                bool wantInset = isTarget && !bypass && cfg.Mode == Native.MODE_SMART;

                bool horizontal = tr.Width >= tr.Height;
                Native.RECT desired = tr;
                if (wantInset)
                {
                    int insetPx;
                    int topInsetPx;
                    ResolveInsets(mon, cfg, out insetPx, out topInsetPx);
                    desired = ComputeTaskbarInsetRect(tr, mon.MonitorRect, insetPx, horizontal);
                }
                else
                {
                    if (horizontal)
                    {
                        desired.Left = mon.MonitorRect.Left;
                        desired.Right = mon.MonitorRect.Right;
                    }
                    else
                    {
                        desired.Top = mon.MonitorRect.Top;
                        desired.Bottom = mon.MonitorRect.Bottom;
                    }
                }

                if (!Native.RectEquals(tr, desired, 1))
                {
                    Native.SetWindowPos(hwnd, IntPtr.Zero, desired.Left, desired.Top, desired.Width, desired.Height, Native.SWP_NOZORDER | Native.SWP_NOACTIVATE);
                    changed++;
                }
            }
            if (changed > 0 && cfg.Mode == Native.MODE_SMART && !bypass) MarkTaskbarResized(true);
            return changed;
        }

        internal static bool HasResizedTaskbar()
        {
            try
            {
                using (RegistryKey k = Registry.CurrentUser.OpenSubKey(Native.REG_ROOT, false))
                {
                    if (k == null) return false;
                    return CornerConfig.ReadInt(k, "TaskbarResizedByUs", 0) != 0;
                }
            }
            catch
            {
                return false;
            }
        }

        internal static void MarkTaskbarResized(bool resized)
        {
            try
            {
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(Native.REG_ROOT))
                {
                    if (k != null) k.SetValue("TaskbarResizedByUs", resized ? 1 : 0, RegistryValueKind.DWord);
                }
            }
            catch
            {
            }
        }

        internal static void SaveTrackedPrevValue(RegistryKey cg, RegistryKey adv, string valueName, string prevName, string existedName)
        {
            int existed = 0;
            int prev = 0;
            object o = adv.GetValue(valueName, null);
            if (o != null)
            {
                existed = 1;
                try
                {
                    prev = Convert.ToInt32(o, CultureInfo.InvariantCulture);
                }
                catch
                {
                    prev = 0;
                }
            }
            cg.SetValue(prevName, prev, RegistryValueKind.DWord);
            cg.SetValue(existedName, existed, RegistryValueKind.DWord);
        }

        internal static void RestoreTrackedPrevValue(RegistryKey adv, string valueName, int writtenValue, RegistryKey cg, string prevName, string existedName)
        {
            int cur = CornerConfig.ReadInt(adv, valueName, -999);
            if (cur != writtenValue) return;
            int existed = CornerConfig.ReadInt(cg, existedName, 0);
            if (existed != 0)
            {
                int prev = CornerConfig.ReadInt(cg, prevName, 0);
                adv.SetValue(valueName, prev, RegistryValueKind.DWord);
            }
            else
            {
                adv.DeleteValue(valueName, false);
            }
        }

        internal static void ApplyExplorerPreferences(CornerConfig cfg, out string note)
        {
            note = "";
            try
            {
                using (RegistryKey adv = Registry.CurrentUser.OpenSubKey(Native.REG_EXPLORER_ADV, true))
                using (RegistryKey cg = Registry.CurrentUser.CreateSubKey(Native.REG_ROOT))
                {
                    if (adv == null || cg == null) return;
                    int flags = CornerConfig.ReadInt(cg, "ChangedByUs", 0);

                    if (cfg.CenterTaskbar)
                    {
                        int cur = CornerConfig.ReadInt(adv, "TaskbarAl", -1);
                        if (cur != 1)
                        {
                            if ((flags & CHANGED_TASKBAR_AL) == 0)
                            {
                                SaveTrackedPrevValue(cg, adv, "TaskbarAl", "PrevTaskbarAl", "PrevTaskbarAlExisted");
                                flags |= CHANGED_TASKBAR_AL;
                                cg.SetValue("ChangedByUs", flags, RegistryValueKind.DWord);
                            }
                            adv.SetValue("TaskbarAl", 1, RegistryValueKind.DWord);
                            note = note + "TaskbarAl=1; ";
                        }
                    }
                    else if ((flags & CHANGED_TASKBAR_AL) != 0)
                    {
                        RestoreTrackedPrevValue(adv, "TaskbarAl", 1, cg, "PrevTaskbarAl", "PrevTaskbarAlExisted");
                        flags &= ~CHANGED_TASKBAR_AL;
                        cg.SetValue("ChangedByUs", flags, RegistryValueKind.DWord);
                    }

                    if (cfg.HideWidgets)
                    {
                        int cur = CornerConfig.ReadInt(adv, "TaskbarDa", -1);
                        if (cur != 0)
                        {
                            if ((flags & CHANGED_TASKBAR_DA) == 0)
                            {
                                SaveTrackedPrevValue(cg, adv, "TaskbarDa", "PrevTaskbarDa", "PrevTaskbarDaExisted");
                                flags |= CHANGED_TASKBAR_DA;
                                cg.SetValue("ChangedByUs", flags, RegistryValueKind.DWord);
                            }
                            adv.SetValue("TaskbarDa", 0, RegistryValueKind.DWord);
                            note = note + "TaskbarDa=0; ";
                        }
                    }
                    else if ((flags & CHANGED_TASKBAR_DA) != 0)
                    {
                        RestoreTrackedPrevValue(adv, "TaskbarDa", 0, cg, "PrevTaskbarDa", "PrevTaskbarDaExisted");
                        flags &= ~CHANGED_TASKBAR_DA;
                        cg.SetValue("ChangedByUs", flags, RegistryValueKind.DWord);
                    }
                }
            }
            catch
            {
            }
        }

        internal static void RestoreExplorerPreferences()
        {
            try
            {
                using (RegistryKey adv = Registry.CurrentUser.OpenSubKey(Native.REG_EXPLORER_ADV, true))
                using (RegistryKey cg = Registry.CurrentUser.CreateSubKey(Native.REG_ROOT))
                {
                    if (adv == null || cg == null) return;
                    int flags = CornerConfig.ReadInt(cg, "ChangedByUs", 0);
                    if ((flags & CHANGED_TASKBAR_AL) != 0)
                    {
                        RestoreTrackedPrevValue(adv, "TaskbarAl", 1, cg, "PrevTaskbarAl", "PrevTaskbarAlExisted");
                        flags &= ~CHANGED_TASKBAR_AL;
                    }
                    if ((flags & CHANGED_TASKBAR_DA) != 0)
                    {
                        RestoreTrackedPrevValue(adv, "TaskbarDa", 0, cg, "PrevTaskbarDa", "PrevTaskbarDaExisted");
                        flags &= ~CHANGED_TASKBAR_DA;
                    }
                    cg.SetValue("ChangedByUs", flags, RegistryValueKind.DWord);
                }
            }
            catch
            {
            }
        }

        internal static bool IsFullscreenAppActive(List<MonitorInfo> targets)
        {
            int quns = 0;
            try
            {
                if (Native.SHQueryUserNotificationState(out quns) == 0)
                {
                    if (quns == Native.QUNS_RUNNING_D3D_FULL_SCREEN) return true;
                }
            }
            catch
            {
            }

            IntPtr fg = Native.GetForegroundWindow();
            if (fg == IntPtr.Zero) return false;

            uint pid = 0;
            Native.GetWindowThreadProcessId(fg, out pid);
            if (pid == Native.GetCurrentProcessId()) return false;

            string cls = GetClassName(fg);
            if (cls == "Progman" || cls == "WorkerW" || cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd" || cls == "SHELLDLL_DefView") return false;

            Native.RECT wr;
            if (!Native.GetWindowRect(fg, out wr)) return false;

            List<MonitorInfo> all = EnumerateMonitors();
            MonitorInfo mon = GetMonitorForWindow(all, fg);
            if (mon == null) return false;
            if (!IsTarget(targets, mon)) return false;

            Native.RECT mr = mon.MonitorRect;
            bool covers = wr.Left <= mr.Left + 1 && wr.Top <= mr.Top + 1 && wr.Right >= mr.Right - 1 && wr.Bottom >= mr.Bottom - 1;
            if (!covers) return false;

            int style = Native.GetWindowLongW(fg, Native.GWL_STYLE);
            bool hasCaption = (style & Native.WS_CAPTION) == Native.WS_CAPTION;
            if (!hasCaption) return true;
            if (quns == Native.QUNS_BUSY) return true;
            return false;
        }

        internal static string GetClassName(IntPtr hwnd)
        {
            try
            {
                StringBuilder sb = new StringBuilder(128);
                Native.GetClassNameW(hwnd, sb, sb.Capacity);
                return sb.ToString();
            }
            catch
            {
                return "";
            }
        }

        // Invisible resize border thickness of a maximized window (scaled by system DPI).
        internal static int ComputeMaximizedBorderPad(MonitorInfo target)
        {
            int frame = 0;
            int pad = 0;
            try
            {
                frame = Native.GetSystemMetrics(Native.SM_CXSIZEFRAME);
                pad = Native.GetSystemMetrics(Native.SM_CXPADDEDBORDER);
            }
            catch
            {
            }
            int border = frame + pad;
            if (border <= 0) border = 8;
            if (border > 32) border = 32;
            return border;
        }

        internal static int LastNudgeExamined
        {
            get { return s_NudgeExamined; }
        }

        internal static int NudgeMaximizedWindows(MonitorInfo target, Native.RECT desiredWork)
        {
            if (target == null) return 0;
            // Global cooldown: never nudge/re-maximize windows in a tight loop.
            uint now = unchecked((uint)Environment.TickCount);
            if (s_LastNudgeTick != 0 && unchecked(now - s_LastNudgeTick) < (uint)NUDGE_COOLDOWN_MS) return 0;
            s_LastNudgeTick = now;
            s_NudgeMonitorHandle = target.Handle;
            s_NudgeDesired = desiredWork;

            // Maximized window geometry native to Windows 11: a maximized window's GetWindowRect
            // equals the work area expanded by the invisible resize border.
            int borderPad = ComputeMaximizedBorderPad(target);
            s_NudgeTarget.Left = desiredWork.Left - borderPad;
            s_NudgeTarget.Top = desiredWork.Top - borderPad;
            s_NudgeTarget.Right = desiredWork.Right + borderPad;
            s_NudgeTarget.Bottom = desiredWork.Bottom + borderPad;

            s_NudgeExamined = 0;
            s_NudgeCount = 0;
            try
            {
                Native.EnumWindowsProc proc = new Native.EnumWindowsProc(EnumWindowsNudgeCallback);
                Native.EnumWindows(proc, IntPtr.Zero);
            }
            catch
            {
            }
            return s_NudgeCount;
        }

        private static bool EnumWindowsNudgeCallback(IntPtr hWnd, IntPtr lParam)
        {
            try
            {
                if (!Native.IsWindowVisible(hWnd)) return true;
                if (!Native.IsZoomed(hWnd)) return true;

                uint pid = 0;
                Native.GetWindowThreadProcessId(hWnd, out pid);
                if (pid == Native.GetCurrentProcessId()) return true;

                int cloak = 0;
                try
                {
                    if (Native.DwmGetWindowAttribute(hWnd, Native.DWMWA_CLOAKED, out cloak, sizeof(int)) == 0 && cloak != 0) return true;
                }
                catch
                {
                }

                string cls = GetClassName(hWnd);
                if (cls == "Progman" || cls == "WorkerW" || cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd") return true;

                int exStyle = Native.GetWindowLongW(hWnd, Native.GWL_EXSTYLE);
                if ((exStyle & Native.WS_EX_TOOLWINDOW) != 0) return true;

                IntPtr hmon = Native.MonitorFromWindow(hWnd, Native.MONITOR_DEFAULTTONEAREST);
                if (hmon != s_NudgeMonitorHandle) return true;

                Native.RECT wr;
                if (!Native.GetWindowRect(hWnd, out wr)) return true;

                s_NudgeExamined++;
                // Already at the padded maximized rect (or exactly at the safe work area): skip.
                if (Native.RectEquals(wr, s_NudgeTarget, 2)) return true;
                if (Native.RectEquals(wr, s_NudgeDesired, 2)) return true;

                // Zero-flicker apply: SetWindowPos moves/resizes the already-maximized window
                // directly to the new safe maximized rect (work area expanded by the invisible
                // border). Unlike ShowWindow(SW_MAXIMIZE) on Windows 11 (often a no-op on an
                // already-maximized window), this is instant and never restores/re-maximizes
                // (no flash).
                uint flags = Native.SWP_NOZORDER | Native.SWP_NOACTIVATE | Native.SWP_FRAMECHANGED;
                bool moved = Native.SetWindowPos(hWnd, IntPtr.Zero, s_NudgeTarget.Left, s_NudgeTarget.Top, s_NudgeTarget.Width, s_NudgeTarget.Height, flags);
                Native.RECT wr2;
                if (moved && Native.GetWindowRect(hWnd, out wr2) && Native.RectEquals(wr2, s_NudgeTarget, 2))
                {
                    s_NudgeCount++;
                    return true;
                }

                // Fallback for stubborn windows that ignored SetWindowPos: async maximize
                // request against the updated work area (never synchronous SW_RESTORE, which
                // would flicker). ShowWindow(SW_MAXIMIZE) is a last resort if SetWindowPos failed.
                Native.PostMessageW(hWnd, Native.WM_SYSCOMMAND, new UIntPtr(Native.SC_MAXIMIZE), IntPtr.Zero);
                if (!moved) Native.ShowWindow(hWnd, Native.SW_MAXIMIZE);
                s_NudgeCount++;
            }
            catch
            {
            }
            return true;
        }

        // Restores the natural (full 3000x2120 minus taskbar) work area on the primary target
        // monitor without nudging windows (used by smart-mode fullscreen auto-bypass).
        internal static void ApplyNaturalWorkArea(List<MonitorInfo> targets)
        {
            if (targets == null) return;
            foreach (MonitorInfo mon in targets)
            {
                if (!mon.IsPrimary) continue;
                Native.RECT natural = GetNaturalWorkArea(mon);
                Native.RECT live;
                if (GetWorkArea(out live) && Native.RectEquals(live, natural, 2)) continue;
                Native.RECT r = natural;
                int err;
                bool noBroadcast;
                SetWorkAreaChecked(r, out err, out noBroadcast);
            }
        }

        internal static bool ApplyOnce(CornerConfig cfg, out string summary)
        {
            cfg.Clamp();
            summary = "";
            List<MonitorInfo> targets = SelectTargetMonitors(cfg);
            if (targets.Count == 0)
            {
                summary = "No target monitor found.";
                CornerLog.Write("APPLY-FAIL " + summary);
                return false;
            }

            if (cfg.Mode == Native.MODE_OFF)
            {
                return RestoreAll(out summary);
            }

            if (cfg.Mode == Native.MODE_SMART && cfg.AutoBypassFullscreen && IsFullscreenAppActive(targets))
            {
                // Fullscreen game / borderless D3D app active: restore the full 3000x2120 work
                // area immediately (no insets, no window nudge while fullscreen).
                ApplyNaturalWorkArea(targets);
                summary = "Fullscreen app active: bypassed (no insets applied, natural work area restored).";
                CornerLog.Write("APPLY-BYPASS mode=smart(2) fullscreen=active inset=0 top=0");
                return true;
            }

            // TaskbarAl=1 registry preference is safe in both active modes (pure HKCU value,
            // zero SetWindowPos, zero AppBar registration, zero Explorer window fighting).
            string prefNote = "";
            ApplyExplorerPreferences(cfg, out prefNote);

            // Returns 0 immediately unless cfg.ResizeTaskbar is explicit opt-in (OFF by default).
            int taskbarChanged = SyncAllTaskbars(targets, cfg, false);

            foreach (MonitorInfo mon in targets)
            {
                int insetPx;
                int topInsetPx;
                ResolveInsets(mon, cfg, out insetPx, out topInsetPx);
                Native.RECT safe = GetSafeWorkArea(mon, insetPx, topInsetPx);

                bool workAreaSet = false;
                bool workAreaChanged = false;
                int waErr = 0;
                bool waNoBroadcast = false;
                string waText;
                if (mon.IsPrimary)
                {
                    Native.RECT live;
                    if (GetWorkArea(out live) && Native.RectEquals(live, safe, 2))
                    {
                        workAreaSet = true;
                        waText = "ok(already)";
                    }
                    else
                    {
                        workAreaSet = SetWorkAreaChecked(safe, out waErr, out waNoBroadcast);
                        workAreaChanged = workAreaSet;
                        if (workAreaSet) waText = waNoBroadcast ? "ok(noBroadcast)" : "ok";
                        else waText = "failed(win32=" + FormatWin32Error(waErr) + ")";
                    }
                }
                else
                {
                    waText = "n/a(non-primary)";
                }

                // Immediate zero-flicker visual effect: nudge visible maximized windows on the
                // primary target monitor to the new safe rect even when WorkArea was already set
                // (NudgeMaximizedWindows skips windows already at the padded target rect).
                int nudged = 0;
                int examined = 0;
                if (mon.IsPrimary)
                {
                    nudged = NudgeMaximizedWindows(mon, safe);
                    examined = LastNudgeExamined;
                }

                summary = summary + string.Format(CultureInfo.InvariantCulture,
                    "[{0}{1}] inset={2}px top={3}px safe={4} workAreaSet={5} workAreaChanged={6} taskbarChanged={7} nudged={8} examined={9}; ",
                    mon.DeviceName,
                    mon.IsPrimary ? " primary" : "",
                    insetPx, topInsetPx, Native.RectToString(safe),
                    waText, workAreaChanged ? "true" : "false", taskbarChanged, nudged, examined);
            }
            if (prefNote.Length > 0) summary = summary + "prefs: " + prefNote;

            CornerLog.Write(string.Format(CultureInfo.InvariantCulture,
                "APPLY mode={0}({1}) insetAuto={2} insetCfg={3} topCfg={4} {5}",
                CornerConfig.ModeName(cfg.Mode), cfg.Mode, cfg.InsetAuto ? "true" : "false", cfg.InsetPx, cfg.TopInsetPx, summary));
            return true;
        }

        internal static bool RestoreAll(out string summary)
        {
            CornerConfig restoreCfg = new CornerConfig();
            restoreCfg.Mode = Native.MODE_OFF;
            List<MonitorInfo> all = EnumerateMonitors();

            // Taskbar windows are restored ONLY if we previously resized them via explicit opt-in.
            bool taskbarWasResized = HasResizedTaskbar();
            restoreCfg.ResizeTaskbar = taskbarWasResized;
            int taskbarChanged = SyncAllTaskbars(all, restoreCfg, true);
            if (taskbarWasResized) MarkTaskbarResized(false);
            RestoreExplorerPreferences();

            bool workAreaRestored = false;
            int workAreaError = 0;
            bool workAreaNoBroadcast = false;
            bool workAreaAlready = false;
            int nudged = 0;
            bool foundPrimary = false;
            foreach (MonitorInfo mon in all)
            {
                if (!mon.IsPrimary) continue;
                foundPrimary = true;
                Native.RECT natural = BuildRestoreWorkArea(mon);
                Native.RECT live;
                if (GetWorkArea(out live) && Native.RectEquals(live, natural, 2))
                {
                    workAreaRestored = true;
                    workAreaAlready = true;
                }
                else
                {
                    workAreaRestored = SetWorkAreaChecked(natural, out workAreaError, out workAreaNoBroadcast);
                }
                if (workAreaRestored) nudged = NudgeMaximizedWindows(mon, natural);
                break;
            }

            string waState;
            if (!foundPrimary)
            {
                waState = "failed(no-primary-monitor)";
            }
            else if (workAreaRestored)
            {
                if (workAreaAlready) waState = "ok(already)";
                else if (workAreaNoBroadcast) waState = "ok(noBroadcast)";
                else waState = "ok";
            }
            else
            {
                waState = "failed(win32=" + FormatWin32Error(workAreaError) + ")";
            }

            summary = string.Format(CultureInfo.InvariantCulture,
                "Restored: taskbarChanged={0} workAreaRestored={1} nudged={2} userInteractive={3}",
                taskbarChanged, waState, nudged, Environment.UserInteractive ? "true" : "false");
            CornerLog.Write("RESTORE " + summary);
            return workAreaRestored;
        }

        internal static bool IsDaemonRunning()
        {
            IntPtr mu = Native.OpenMutexW(Native.SYNCHRONIZE, false, Native.MUTEX_NAME);
            if (mu == IntPtr.Zero) return false;
            Native.CloseHandle(mu);
            return true;
        }

        internal static bool SignalNamedEvent(string name)
        {
            if (string.IsNullOrEmpty(name)) return false;
            IntPtr ev = Native.OpenEventW(Native.EVENT_MODIFY_STATE, false, name);
            if (ev == IntPtr.Zero) return false;
            Native.SetEvent(ev);
            Native.CloseHandle(ev);
            return true;
        }

        internal static bool TryReloadDaemon(int timeoutMs)
        {
            IntPtr mu = Native.OpenMutexW(Native.SYNCHRONIZE, false, Native.MUTEX_NAME);
            if (mu == IntPtr.Zero) return false;
            Native.CloseHandle(mu);

            IntPtr ack = Native.OpenEventW(Native.SYNCHRONIZE, false, Native.ACK_EVENT_NAME);
            if (ack != IntPtr.Zero) Native.ResetEvent(ack);

            // Signal the canonical Local\CaihongCornerGuard_Reload event and the legacy name
            // (v1.1.0 daemon) so an already-running old daemon still reloads.
            bool signaled = false;
            if (SignalNamedEvent(Native.RELOAD_EVENT_NAME)) signaled = true;
            if (SignalNamedEvent(Native.LEGACY_RELOAD_EVENT_NAME)) signaled = true;
            if (!signaled)
            {
                if (ack != IntPtr.Zero) Native.CloseHandle(ack);
                return false;
            }

            bool ok = true;
            if (ack != IntPtr.Zero)
            {
                uint w = Native.WaitForSingleObject(ack, (uint)timeoutMs);
                ok = (w == Native.WAIT_OBJECT_0);
                Native.CloseHandle(ack);
            }
            return ok;
        }

        internal static void StopDaemonAndWait(int timeoutMs)
        {
            IntPtr mu = Native.OpenMutexW(Native.SYNCHRONIZE | Native.MUTEX_MODIFY_STATE, false, Native.MUTEX_NAME);
            if (mu == IntPtr.Zero) return;
            SignalNamedEvent(Native.RELOAD_EVENT_NAME);
            SignalNamedEvent(Native.LEGACY_RELOAD_EVENT_NAME);
            uint w = Native.WaitForSingleObject(mu, (uint)timeoutMs);
            if (w == Native.WAIT_OBJECT_0 || w == Native.WAIT_ABANDONED) Native.ReleaseMutex(mu);
            Native.CloseHandle(mu);
        }

        // Launches a detached, hidden --daemon child (v1.2.0: automatic takeover after a
        // Control Center / CLI toggle when no daemon is running yet). Returns child pid or 0.
        internal static int SpawnDaemonProcess()
        {
            try
            {
                string exe = "";
                try
                {
                    exe = System.Reflection.Assembly.GetExecutingAssembly().Location;
                }
                catch
                {
                    exe = "";
                }
                if (string.IsNullOrEmpty(exe) || !File.Exists(exe))
                {
                    string[] cmd = Environment.GetCommandLineArgs();
                    if (cmd != null && cmd.Length > 0) exe = cmd[0];
                }
                if (string.IsNullOrEmpty(exe) || !File.Exists(exe)) return 0;

                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo();
                psi.FileName = exe;
                psi.Arguments = "--daemon";
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                try
                {
                    psi.WorkingDirectory = Path.GetDirectoryName(exe);
                }
                catch
                {
                }
                System.Diagnostics.Process p = System.Diagnostics.Process.Start(psi);
                if (p == null) return 0;
                int pid = 0;
                try
                {
                    pid = p.Id;
                }
                catch
                {
                    pid = 0;
                }
                try
                {
                    p.Dispose();
                }
                catch
                {
                }
                return pid;
            }
            catch
            {
                return 0;
            }
        }

        internal static string BuildStatusReport(CornerConfig cfg)
        {
            StringBuilder sb = new StringBuilder();
            uint sysDpi = SafeGetSystemDpi();
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "CaihongCornerGuard {0} (C# 5.0 / .NET 4.0, userspace, zero-kernel-risk)", Native.VERSION));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "Registry: HKCU\\{0}", Native.REG_ROOT));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "Log: {0} (mode accepts DWORD 0/1/2 and REG_SZ off/workarea-only/smart)", Native.LOG_PATH));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "Mode: {0} ({1}) - {2}", CornerConfig.ModeName(cfg.Mode), cfg.Mode, CornerConfig.ModeDescription(cfg.Mode)));

            string insetText;
            if (cfg.InsetAuto)
            {
                insetText = (cfg.Mode == Native.MODE_SMART) ? "auto (36 @ 3000x2120)" : "auto (32 @ 3000x2120)";
            }
            else
            {
                insetText = cfg.InsetPx.ToString(CultureInfo.InvariantCulture) + " (fixed)";
            }
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "InsetPx: {0} | TopInsetPx: {1}{2} | MonitorScope: {3}",
                insetText, cfg.TopInsetPx,
                (cfg.Mode == Native.MODE_SMART && cfg.TopInsetPx == 0) ? " (smart default 12)" : "",
                cfg.MonitorScope == Native.SCOPE_INTERNAL ? "internal" : (cfg.MonitorScope == Native.SCOPE_PRIMARY ? "primary" : "all")));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "Options: CenterTaskbar={0} HideWidgets={1} AutoBypassFullscreen={2} ResizeTaskbar={3} (opt-in, off by default)",
                cfg.CenterTaskbar ? "on" : "off", cfg.HideWidgets ? "on" : "off", cfg.AutoBypassFullscreen ? "on" : "off",
                cfg.ResizeTaskbar ? "OPT-IN" : "off"));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "Anti-loop: AppBars=disabled | TaskbarWindowResize={0} | WorkAreaCooldownMs={1} | BackoffMaxMs={2} | NudgeCooldownMs={3}",
                cfg.ResizeTaskbar ? "on(opt-in)" : "off", WORKAREA_COOLDOWN_MS, WORKAREA_BACKOFF_MAX_MS, NUDGE_COOLDOWN_MS));
            sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                "System DPI: {0} ({1}%) | Daemon: {2}", sysDpi, (sysDpi * 100) / 96,
                IsDaemonRunning() ? "RUNNING" : "stopped"));

            List<MonitorInfo> all = EnumerateMonitors();
            List<MonitorInfo> targets = SelectTargetMonitors(cfg);
            List<IntPtr> taskbars = GetTaskbarWindows();

            int idx = 0;
            foreach (MonitorInfo m in all)
            {
                bool target = IsTarget(targets, m);
                int insetPx = 0;
                int topInsetPx = 0;
                ResolveInsets(m, cfg, out insetPx, out topInsetPx);
                Native.RECT safe = GetSafeWorkArea(m, insetPx, topInsetPx);
                sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                    "Monitor[{0}] {1} {2} {3}x{4} @ {5} DPI ({6}%) monitor={7} work={8} safe={9} (inset={10}, top={11})",
                    idx, m.DeviceName, m.IsPrimary ? "PRIMARY" : "secondary", m.MonitorRect.Width, m.MonitorRect.Height,
                    m.DpiX, (m.DpiX * 100) / 96,
                    Native.RectToString(m.MonitorRect), Native.RectToString(m.WorkRect), Native.RectToString(safe),
                    insetPx, topInsetPx));
                if (target)
                {
                    string compliance = Native.RectEquals(m.WorkRect, safe, 2) ? "SAFE-OK" : "NEEDS-APPLY";
                    sb.AppendLine("    Target: yes | WorkArea compliance: " + compliance + " | expected safe " + Native.RectToString(safe));
                }
                idx++;
            }

            foreach (IntPtr hwnd in taskbars)
            {
                Native.RECT tr;
                if (!Native.GetWindowRect(hwnd, out tr)) continue;
                StringBuilder cls = new StringBuilder(64);
                Native.GetClassNameW(hwnd, cls, cls.Capacity);
                MonitorInfo tm = GetMonitorForWindow(all, hwnd);
                sb.AppendLine(string.Format(CultureInfo.InvariantCulture,
                    "Taskbar {0} mon={1} rect={2} width={3}/{4}",
                    cls.ToString(), tm != null ? tm.DeviceName : "?", Native.RectToString(tr), tr.Width,
                    tm != null ? tm.MonitorRect.Width : 0));
            }

            sb.AppendLine("Use --once to apply, --daemon to run background tray guardian, --restore to clean up.");
            return sb.ToString();
        }
    }

    internal sealed class TrayIconHost
    {
        private readonly IntPtr m_Hwnd;
        private bool m_Added;
        private readonly uint m_Id = 1;

        internal TrayIconHost(IntPtr hwnd)
        {
            m_Hwnd = hwnd;
        }

        private Native.NOTIFYICONDATAW NewNid(uint flags)
        {
            Native.NOTIFYICONDATAW nid = new Native.NOTIFYICONDATAW();
            nid.cbSize = Marshal.SizeOf(typeof(Native.NOTIFYICONDATAW));
            nid.hWnd = m_Hwnd;
            nid.uID = m_Id;
            nid.uFlags = flags;
            nid.szTip = "";
            nid.szInfo = "";
            nid.szInfoTitle = "";
            return nid;
        }

        private static string Truncate(string s, int maxChars)
        {
            if (s == null) return "";
            if (s.Length <= maxChars) return s;
            return s.Substring(0, maxChars);
        }

        internal bool Add(string tooltip)
        {
            Native.NOTIFYICONDATAW nid = NewNid(Native.NIF_MESSAGE | Native.NIF_ICON | Native.NIF_TIP | Native.NIF_SHOWTIP);
            nid.uCallbackMessage = Native.WM_TRAY_CALLBACK;
            nid.hIcon = Native.LoadIconW(IntPtr.Zero, new IntPtr(Native.IDI_APPLICATION));
            nid.szTip = Truncate(tooltip, 127);
            bool ok = Native.Shell_NotifyIconW(Native.NIM_ADD, ref nid);
            if (ok)
            {
                Native.NOTIFYICONDATAW ver = NewNid(0);
                ver.uVersion = Native.NOTIFYICON_VERSION_4;
                Native.Shell_NotifyIconW(Native.NIM_SETVERSION, ref ver);
                m_Added = true;
            }
            return ok;
        }

        internal void ModifyTip(string tooltip)
        {
            if (!m_Added) return;
            Native.NOTIFYICONDATAW nid = NewNid(Native.NIF_TIP | Native.NIF_SHOWTIP);
            nid.szTip = Truncate(tooltip, 127);
            Native.Shell_NotifyIconW(Native.NIM_MODIFY, ref nid);
        }

        internal void ShowBalloon(string title, string text)
        {
            if (!m_Added) return;
            Native.NOTIFYICONDATAW nid = NewNid(Native.NIF_INFO);
            nid.szInfoTitle = Truncate(title, 63);
            nid.szInfo = Truncate(text, 255);
            nid.dwInfoFlags = Native.NIIF_INFO | Native.NIIF_NOSOUND;
            Native.Shell_NotifyIconW(Native.NIM_MODIFY, ref nid);
        }

        internal void Remove()
        {
            if (!m_Added) return;
            Native.NOTIFYICONDATAW nid = NewNid(0);
            Native.Shell_NotifyIconW(Native.NIM_DELETE, ref nid);
            m_Added = false;
        }
    }

    internal sealed class CornerGuardDaemon
    {
        private CornerConfig m_Cfg;
        private List<MonitorInfo> m_Targets = new List<MonitorInfo>();
        private string m_MonitorSignature = "";

        private IntPtr m_Instance;
        private IntPtr m_MainHwnd;
        private IntPtr m_MutexHandle;
        private IntPtr m_ReloadEvent;
        private IntPtr m_AckEvent;
        private TrayIconHost m_Tray;
        private Native.WndProc m_WndProcDelegate;

        private bool m_PendingDisplayChange;
        private bool m_StopRequested;
        private bool m_CleanedUp;

        private bool m_BypassActive;
        private int m_FsTrueTicks;
        private int m_FsFalseTicks;
        private int m_WorkAreaMismatchStreak;
        private IntPtr m_LastShellTrayHwnd;
        private uint m_LastWorkAreaFixTick;
        private uint m_LastStateApplyTick;
        private int m_WorkAreaRetryBackoffMs = CornerGuardEngine.WORKAREA_COOLDOWN_MS;

        internal int Run()
        {
            m_Cfg = CornerConfig.Load();
            CornerLog.Write(string.Format(CultureInfo.InvariantCulture,
                "DAEMON-START pid={0} mode={1}({2}) insetAuto={3} insetCfg={4} topCfg={5}",
                Native.GetCurrentProcessId(), CornerConfig.ModeName(m_Cfg.Mode), m_Cfg.Mode,
                m_Cfg.InsetAuto ? "true" : "false", m_Cfg.InsetPx, m_Cfg.TopInsetPx));
            if (m_Cfg.Mode == Native.MODE_OFF)
            {
                Console.WriteLine("CornerGuard mode is off; daemon not started.");
                return 0;
            }

            m_MutexHandle = Native.CreateMutexW(IntPtr.Zero, true, Native.MUTEX_NAME);
            if (m_MutexHandle == IntPtr.Zero)
            {
                Console.Error.WriteLine("Failed to create daemon mutex.");
                return 1;
            }
            if (Marshal.GetLastWin32Error() == Native.ERROR_ALREADY_EXISTS)
            {
                // Another daemon already owns the mutex: ask it to reload config via both the
                // canonical reload event and the legacy v1.1.0 event name.
                bool signaled = false;
                if (CornerGuardEngine.SignalNamedEvent(Native.RELOAD_EVENT_NAME)) signaled = true;
                if (CornerGuardEngine.SignalNamedEvent(Native.LEGACY_RELOAD_EVENT_NAME)) signaled = true;
                Native.CloseHandle(m_MutexHandle);
                m_MutexHandle = IntPtr.Zero;
                CornerLog.Write("DAEMON-EXISTS notify reload event=" + Native.RELOAD_EVENT_NAME + " signaled=" + (signaled ? "true" : "false"));
                Console.WriteLine("Existing CornerGuard daemon notified to reload.");
                return 0;
            }

            m_ReloadEvent = Native.CreateEventW(IntPtr.Zero, true, false, Native.RELOAD_EVENT_NAME);
            m_AckEvent = Native.CreateEventW(IntPtr.Zero, false, false, Native.ACK_EVENT_NAME);

            m_WndProcDelegate = new Native.WndProc(DaemonWndProc);
            m_Instance = Native.GetModuleHandleW(null);

            Native.WNDCLASSEXW wc = new Native.WNDCLASSEXW();
            wc.cbSize = (uint)Marshal.SizeOf(typeof(Native.WNDCLASSEXW));
            wc.style = 0;
            wc.lpfnWndProc = Marshal.GetFunctionPointerForDelegate(m_WndProcDelegate);
            wc.cbClsExtra = 0;
            wc.cbWndExtra = 0;
            wc.hInstance = m_Instance;
            wc.hIcon = IntPtr.Zero;
            wc.hCursor = IntPtr.Zero;
            wc.hbrBackground = IntPtr.Zero;
            wc.lpszMenuName = null;
            wc.lpszClassName = Native.WINDOW_CLASS_NAME;
            wc.hIconSm = IntPtr.Zero;
            ushort atom = Native.RegisterClassExW(ref wc);
            if (atom == 0 && Marshal.GetLastWin32Error() != 1410)
            {
                Console.Error.WriteLine("Failed to register hidden window class.");
                ReleaseDaemonSyncObjects();
                return 1;
            }

            m_MainHwnd = Native.CreateWindowExW(0, Native.WINDOW_CLASS_NAME, "CaihongCornerGuardHost", unchecked((uint)Native.WS_POPUP), 0, 0, 0, 0, IntPtr.Zero, IntPtr.Zero, m_Instance, IntPtr.Zero);
            if (m_MainHwnd == IntPtr.Zero)
            {
                Console.Error.WriteLine("Failed to create hidden host window.");
                Native.UnregisterClassW(Native.WINDOW_CLASS_NAME, m_Instance);
                ReleaseDaemonSyncObjects();
                return 1;
            }

            m_Tray = new TrayIconHost(m_MainHwnd);
            m_Tray.Add(BuildTrayTip());

            Console.CancelKeyPress += new ConsoleCancelEventHandler(OnCancelKeyPress);
            AppDomain.CurrentDomain.ProcessExit += new EventHandler(OnProcessExit);

            m_LastShellTrayHwnd = Native.FindWindowW("Shell_TrayWnd", null);
            m_LastStateApplyTick = unchecked((uint)Environment.TickCount);
            ApplyState(true);

            Loop();

            Cleanup();
            Console.WriteLine("CaihongCornerGuard daemon stopped.");
            return 0;
        }

        private void OnCancelKeyPress(object sender, ConsoleCancelEventArgs e)
        {
            e.Cancel = true;
            m_StopRequested = true;
            if (m_ReloadEvent != IntPtr.Zero) Native.SetEvent(m_ReloadEvent);
        }

        private void OnProcessExit(object sender, EventArgs e)
        {
            Cleanup();
        }

        private void ReleaseDaemonSyncObjects()
        {
            if (m_ReloadEvent != IntPtr.Zero)
            {
                Native.CloseHandle(m_ReloadEvent);
                m_ReloadEvent = IntPtr.Zero;
            }
            if (m_AckEvent != IntPtr.Zero)
            {
                Native.CloseHandle(m_AckEvent);
                m_AckEvent = IntPtr.Zero;
            }
            if (m_MutexHandle != IntPtr.Zero)
            {
                try
                {
                    Native.ReleaseMutex(m_MutexHandle);
                }
                catch
                {
                }
                Native.CloseHandle(m_MutexHandle);
                m_MutexHandle = IntPtr.Zero;
            }
        }

        private void Loop()
        {
            IntPtr[] handles = new IntPtr[1];
            while (!m_StopRequested)
            {
                handles[0] = m_ReloadEvent;
                uint wait = Native.MsgWaitForMultipleObjectsEx(1, handles, 500, Native.QS_ALLINPUT, Native.MWMO_INPUTAVAILABLE);

                if (wait == Native.WAIT_OBJECT_0)
                {
                    if (m_StopRequested) break;
                    Native.ResetEvent(m_ReloadEvent);
                    CornerConfig nc = CornerConfig.Load();
                    if (nc.Mode == Native.MODE_OFF)
                    {
                        CornerLog.Write("RELOAD event=" + Native.RELOAD_EVENT_NAME + " mode=off(0) -> stopping daemon");
                        m_StopRequested = true;
                        break;
                    }
                    m_Cfg = nc;
                    m_BypassActive = false;
                    m_FsTrueTicks = 0;
                    m_FsFalseTicks = 0;
                    m_WorkAreaMismatchStreak = 0;
                    m_LastWorkAreaFixTick = 0;
                    m_WorkAreaRetryBackoffMs = CornerGuardEngine.WORKAREA_COOLDOWN_MS;
                    m_LastStateApplyTick = unchecked((uint)Environment.TickCount);
                    CornerLog.Write(string.Format(CultureInfo.InvariantCulture,
                        "RELOAD event={0} mode={1}({2}) insetAuto={3} insetCfg={4} topCfg={5}",
                        Native.RELOAD_EVENT_NAME, CornerConfig.ModeName(m_Cfg.Mode), m_Cfg.Mode,
                        m_Cfg.InsetAuto ? "true" : "false", m_Cfg.InsetPx, m_Cfg.TopInsetPx));
                    ApplyState(true);
                    if (m_AckEvent != IntPtr.Zero) Native.SetEvent(m_AckEvent);
                    continue;
                }

                Native.MSG msg;
                while (Native.PeekMessageW(out msg, IntPtr.Zero, 0, 0, Native.PM_REMOVE))
                {
                    if (msg.message == Native.WM_QUIT)
                    {
                        m_StopRequested = true;
                        break;
                    }
                    Native.TranslateMessage(ref msg);
                    Native.DispatchMessageW(ref msg);
                }
                if (m_StopRequested) break;

                if (wait == Native.WAIT_TIMEOUT || wait == Native.WAIT_OBJECT_0 + 1)
                {
                    WatchdogStep();
                }
            }
        }

        private string BuildTrayTip()
        {
            int insetPx = m_Cfg.InsetPx;
            int topInsetPx = m_Cfg.TopInsetPx;
            if (m_Targets != null && m_Targets.Count > 0)
            {
                CornerGuardEngine.ResolveInsets(m_Targets[0], m_Cfg, out insetPx, out topInsetPx);
            }
            else if (m_Cfg.InsetAuto)
            {
                insetPx = (m_Cfg.Mode == Native.MODE_SMART) ? 36 : 32;
                if (m_Cfg.Mode == Native.MODE_SMART && topInsetPx == 0) topInsetPx = 12;
            }
            return string.Format(CultureInfo.InvariantCulture, "CaihongCornerGuard: {0} | Inset {1}px | Top {2}px",
                CornerConfig.ModeName(m_Cfg.Mode), insetPx, topInsetPx);
        }

        private void UpdateTrayTip()
        {
            if (m_Tray != null) m_Tray.ModifyTip(BuildTrayTip());
        }

        private string BuildMonitorSignature(List<MonitorInfo> targets)
        {
            StringBuilder sb = new StringBuilder();
            foreach (MonitorInfo m in targets)
            {
                sb.AppendFormat(CultureInfo.InvariantCulture, "{0}:{1},{2},{3},{4};",
                    m.DeviceName, m.MonitorRect.Left, m.MonitorRect.Top, m.MonitorRect.Right, m.MonitorRect.Bottom);
            }
            return sb.ToString();
        }

        private void ApplyState(bool nudgeWindows)
        {
            m_Cfg.Clamp();
            m_Targets = CornerGuardEngine.SelectTargetMonitors(m_Cfg);
            m_MonitorSignature = BuildMonitorSignature(m_Targets);
            m_LastShellTrayHwnd = Native.FindWindowW("Shell_TrayWnd", null);
            m_WorkAreaMismatchStreak = 0;

            if (m_Cfg.Mode == Native.MODE_SMART && m_Cfg.AutoBypassFullscreen && CornerGuardEngine.IsFullscreenAppActive(m_Targets))
            {
                m_BypassActive = true;
                EnterBypass();
                UpdateTrayTip();
                CornerLog.Write("DAEMON-BYPASS mode=smart(2) fullscreen=active");
                return;
            }

            m_BypassActive = false;
            m_FsTrueTicks = 0;
            m_FsFalseTicks = 0;

            // TaskbarAl=1 (centered taskbar) is a pure HKCU registry preference; safe in both
            // active modes and never touches Shell_TrayWnd windows.
            string prefNote = "";
            CornerGuardEngine.ApplyExplorerPreferences(m_Cfg, out prefNote);

            // Optional opt-in only (returns 0 unless m_Cfg.ResizeTaskbar is true; OFF by default).
            CornerGuardEngine.SyncAllTaskbars(m_Targets, m_Cfg, false);

            // Enforce safe WorkArea via SPI_SETWORKAREA (primary monitor), only when live rect differs.
            foreach (MonitorInfo mon in m_Targets)
            {
                if (!mon.IsPrimary) continue;
                int insetPx;
                int topInsetPx;
                CornerGuardEngine.ResolveInsets(mon, m_Cfg, out insetPx, out topInsetPx);
                Native.RECT safe = CornerGuardEngine.GetSafeWorkArea(mon, insetPx, topInsetPx);
                Native.RECT live;
                if (CornerGuardEngine.GetWorkArea(out live) && Native.RectEquals(live, safe, 2)) continue;
                Native.RECT r = safe;
                int err;
                bool noBroadcast;
                CornerGuardEngine.SetWorkAreaChecked(r, out err, out noBroadcast);
                m_LastWorkAreaFixTick = unchecked((uint)Environment.TickCount);
            }

            int nudgedTotal = 0;
            if (nudgeWindows)
            {
                // One-shot only (startup / manual config change), never in WatchdogStep.
                // NudgeMaximizedWindows enforces its own 2000 ms global cooldown.
                foreach (MonitorInfo mon in m_Targets)
                {
                    int insetPx;
                    int topInsetPx;
                    CornerGuardEngine.ResolveInsets(mon, m_Cfg, out insetPx, out topInsetPx);
                    Native.RECT safe = CornerGuardEngine.GetSafeWorkArea(mon, insetPx, topInsetPx);
                    nudgedTotal += CornerGuardEngine.NudgeMaximizedWindows(mon, safe);
                }
            }

            UpdateTrayTip();
            CornerLog.Write(string.Format(CultureInfo.InvariantCulture,
                "DAEMON-APPLY mode={0}({1}) insetAuto={2} insetCfg={3} topCfg={4} nudgeRequested={5} nudged={6} targets={7}",
                CornerConfig.ModeName(m_Cfg.Mode), m_Cfg.Mode, m_Cfg.InsetAuto ? "true" : "false",
                m_Cfg.InsetPx, m_Cfg.TopInsetPx, nudgeWindows ? "true" : "false", nudgedTotal, m_Targets.Count));
        }

        private void EnterBypass()
        {
            // No AppBars to remove. Optionally restore taskbar windows ONLY if opted in.
            if (m_Cfg.ResizeTaskbar)
            {
                CornerConfig offCfg = new CornerConfig();
                offCfg.Mode = Native.MODE_OFF;
                offCfg.ResizeTaskbar = true;
                CornerGuardEngine.SyncAllTaskbars(m_Targets, offCfg, true);
            }
            CornerGuardEngine.ApplyNaturalWorkArea(m_Targets);
            m_LastWorkAreaFixTick = unchecked((uint)Environment.TickCount);
        }

        private void WatchdogStep()
        {
            if (m_Cfg.Mode == Native.MODE_OFF) return;

            uint now = unchecked((uint)Environment.TickCount);
            bool displayChanged = m_PendingDisplayChange;
            m_PendingDisplayChange = false;

            IntPtr curTray = Native.FindWindowW("Shell_TrayWnd", null);
            if (curTray != IntPtr.Zero && curTray != m_LastShellTrayHwnd)
            {
                m_LastShellTrayHwnd = curTray;
                displayChanged = true;
            }

            List<MonitorInfo> fresh = CornerGuardEngine.SelectTargetMonitors(m_Cfg);
            string sig = BuildMonitorSignature(fresh);
            if (sig != m_MonitorSignature)
            {
                m_MonitorSignature = sig;
                m_Targets = fresh;
                displayChanged = true;
            }

            if (displayChanged)
            {
                // Coalesce Explorer/display/WM_SETTINGCHANGE bursts: at most one re-apply per cooldown.
                if (m_LastStateApplyTick != 0 && unchecked(now - m_LastStateApplyTick) < (uint)CornerGuardEngine.WORKAREA_COOLDOWN_MS)
                {
                    m_PendingDisplayChange = true;
                    return;
                }
                m_LastStateApplyTick = now;
                m_BypassActive = false;
                m_FsTrueTicks = 0;
                m_FsFalseTicks = 0;
                m_WorkAreaMismatchStreak = 0;
                CornerLog.Write("WATCHDOG-REAPPLY displayChanged=true");
                ApplyState(false);
                return;
            }

            m_Targets = fresh;

            if (m_Cfg.Mode == Native.MODE_SMART && m_Cfg.AutoBypassFullscreen)
            {
                bool fs = CornerGuardEngine.IsFullscreenAppActive(m_Targets);
                if (fs)
                {
                    m_FsTrueTicks++;
                    m_FsFalseTicks = 0;
                    if (!m_BypassActive && m_FsTrueTicks >= 1)
                    {
                        if (m_LastWorkAreaFixTick != 0 && unchecked(now - m_LastWorkAreaFixTick) < (uint)CornerGuardEngine.WORKAREA_COOLDOWN_MS)
                        {
                            return;
                        }
                        m_BypassActive = true;
                        EnterBypass();
                        UpdateTrayTip();
                        CornerLog.Write("WATCHDOG-BYPASS-ENTER mode=smart(2)");
                    }
                    return;
                }
                else
                {
                    m_FsTrueTicks = 0;
                    if (m_BypassActive)
                    {
                        m_FsFalseTicks++;
                        if (m_FsFalseTicks >= 2)
                        {
                            if (m_LastStateApplyTick != 0 && unchecked(now - m_LastStateApplyTick) < (uint)CornerGuardEngine.WORKAREA_COOLDOWN_MS)
                            {
                                return;
                            }
                            m_LastStateApplyTick = now;
                            m_BypassActive = false;
                            CornerLog.Write("WATCHDOG-BYPASS-EXIT mode=smart(2)");
                            ApplyState(false);
                        }
                        return;
                    }
                }
            }

            if (m_BypassActive) return;

            // Verify live WorkArea via read-only SPI_GETWORKAREA; only re-apply SPI_SETWORKAREA
            // when the OS-reported rect actually differs from the desired safe rect (>= 2 ticks),
            // debounced by >= WORKAREA_COOLDOWN_MS with exponential backoff up to WORKAREA_BACKOFF_MAX_MS.
            // NEVER register AppBars, NEVER move taskbar windows, NEVER nudge windows here.
            bool needWorkAreaFix = false;
            foreach (MonitorInfo mon in m_Targets)
            {
                if (!mon.IsPrimary) continue;
                int insetPx;
                int topInsetPx;
                CornerGuardEngine.ResolveInsets(mon, m_Cfg, out insetPx, out topInsetPx);
                Native.RECT safe = CornerGuardEngine.GetSafeWorkArea(mon, insetPx, topInsetPx);
                Native.RECT live;
                if (!CornerGuardEngine.GetWorkArea(out live) || !Native.RectEquals(live, safe, 2))
                {
                    needWorkAreaFix = true;
                    break;
                }
            }

            if (!needWorkAreaFix)
            {
                m_WorkAreaMismatchStreak = 0;
                m_WorkAreaRetryBackoffMs = CornerGuardEngine.WORKAREA_COOLDOWN_MS;
                return;
            }

            m_WorkAreaMismatchStreak++;
            if (m_WorkAreaMismatchStreak < 2) return;

            int cooldown = m_WorkAreaRetryBackoffMs;
            if (cooldown < CornerGuardEngine.WORKAREA_COOLDOWN_MS) cooldown = CornerGuardEngine.WORKAREA_COOLDOWN_MS;
            if (m_LastWorkAreaFixTick != 0 && unchecked(now - m_LastWorkAreaFixTick) < (uint)cooldown) return;

            foreach (MonitorInfo mon in m_Targets)
            {
                if (!mon.IsPrimary) continue;
                int insetPx;
                int topInsetPx;
                CornerGuardEngine.ResolveInsets(mon, m_Cfg, out insetPx, out topInsetPx);
                Native.RECT safe = CornerGuardEngine.GetSafeWorkArea(mon, insetPx, topInsetPx);
                Native.RECT r = safe;
                int err;
                bool noBroadcast;
                CornerGuardEngine.SetWorkAreaChecked(r, out err, out noBroadcast);
                m_LastWorkAreaFixTick = unchecked((uint)Environment.TickCount);
                m_WorkAreaMismatchStreak = 0;
                CornerLog.Write("WATCHDOG-FIX-WORKAREA mode=" + CornerConfig.ModeName(m_Cfg.Mode));
            }

            // Exponential backoff prevents any Explorer/DWM feedback loop if the OS keeps reverting.
            if (m_WorkAreaRetryBackoffMs < CornerGuardEngine.WORKAREA_BACKOFF_MAX_MS) m_WorkAreaRetryBackoffMs *= 2;
            if (m_WorkAreaRetryBackoffMs > CornerGuardEngine.WORKAREA_BACKOFF_MAX_MS) m_WorkAreaRetryBackoffMs = CornerGuardEngine.WORKAREA_BACKOFF_MAX_MS;
        }

        private void HandleMenuCommand(int id)
        {
            bool changed = false;
            if (id == 101)
            {
                m_Cfg.Mode = Native.MODE_SMART;
                changed = true;
            }
            else if (id == 102)
            {
                m_Cfg.Mode = Native.MODE_WORKAREA_ONLY;
                changed = true;
            }
            else if (id == 201)
            {
                m_Cfg.InsetAuto = true;
                changed = true;
            }
            else if (id >= 202 && id <= 206)
            {
                int[] vals = new int[] { 24, 28, 32, 36, 44 };
                m_Cfg.InsetAuto = false;
                m_Cfg.InsetPx = vals[id - 202];
                changed = true;
            }
            else if (id == 301)
            {
                m_Cfg.TopInsetPx = 0;
                changed = true;
            }
            else if (id == 302)
            {
                m_Cfg.TopInsetPx = 8;
                changed = true;
            }
            else if (id == 303)
            {
                m_Cfg.TopInsetPx = 16;
                changed = true;
            }
            else if (id == 401)
            {
                m_Cfg.CenterTaskbar = !m_Cfg.CenterTaskbar;
                changed = true;
            }
            else if (id == 402)
            {
                m_Cfg.HideWidgets = !m_Cfg.HideWidgets;
                changed = true;
            }
            else if (id == 403)
            {
                m_Cfg.AutoBypassFullscreen = !m_Cfg.AutoBypassFullscreen;
                changed = true;
            }
            else if (id == 404)
            {
                m_Cfg.ResizeTaskbar = !m_Cfg.ResizeTaskbar;
                changed = true;
            }
            else if (id == 901)
            {
                m_Cfg.Mode = Native.MODE_OFF;
                m_Cfg.Save();
                m_StopRequested = true;
                return;
            }

            if (changed)
            {
                m_Cfg.Save();
                m_BypassActive = false;
                m_FsTrueTicks = 0;
                m_FsFalseTicks = 0;
                m_WorkAreaMismatchStreak = 0;
                m_LastWorkAreaFixTick = 0;
                m_WorkAreaRetryBackoffMs = CornerGuardEngine.WORKAREA_COOLDOWN_MS;
                m_LastStateApplyTick = unchecked((uint)Environment.TickCount);
                ApplyState(true);
            }
        }

        private void AppendMenuItem(IntPtr menu, int id, string label, bool checkedFlag)
        {
            uint flags = Native.MF_STRING;
            if (checkedFlag) flags |= Native.MF_CHECKED;
            Native.AppendMenuW(menu, flags, new UIntPtr((uint)id), label);
        }

        private void ShowTrayMenu()
        {
            Native.SetForegroundWindow(m_MainHwnd);
            IntPtr menu = Native.CreatePopupMenu();
            if (menu == IntPtr.Zero) return;

            bool smart = m_Cfg.Mode == Native.MODE_SMART;
            bool wa = m_Cfg.Mode == Native.MODE_WORKAREA_ONLY;
            AppendMenuItem(menu, 101, "Smart Safe-Area (WorkArea + Taskbar Center + Fullscreen Bypass)", smart);
            AppendMenuItem(menu, 102, "WorkArea Only + Centered Taskbar (Default Safe)", wa);
            Native.AppendMenuW(menu, Native.MF_SEPARATOR, UIntPtr.Zero, null);
            AppendMenuItem(menu, 201, "Inset: Auto (32 workarea / 36 smart px @ 3000x2120)", m_Cfg.InsetAuto);
            AppendMenuItem(menu, 202, "Inset: 24 px", !m_Cfg.InsetAuto && m_Cfg.InsetPx == 24);
            AppendMenuItem(menu, 203, "Inset: 28 px", !m_Cfg.InsetAuto && m_Cfg.InsetPx == 28);
            AppendMenuItem(menu, 204, "Inset: 32 px", !m_Cfg.InsetAuto && m_Cfg.InsetPx == 32);
            AppendMenuItem(menu, 205, "Inset: 36 px", !m_Cfg.InsetAuto && m_Cfg.InsetPx == 36);
            AppendMenuItem(menu, 206, "Inset: 44 px", !m_Cfg.InsetAuto && m_Cfg.InsetPx == 44);
            Native.AppendMenuW(menu, Native.MF_SEPARATOR, UIntPtr.Zero, null);
            AppendMenuItem(menu, 301, "Top Inset: Auto (0 px; smart default 12 px)", m_Cfg.TopInsetPx == 0);
            AppendMenuItem(menu, 302, "Top Inset: 8 px", m_Cfg.TopInsetPx == 8);
            AppendMenuItem(menu, 303, "Top Inset: 16 px", m_Cfg.TopInsetPx == 16);
            Native.AppendMenuW(menu, Native.MF_SEPARATOR, UIntPtr.Zero, null);
            AppendMenuItem(menu, 401, "Center Taskbar (TaskbarAl=1)", m_Cfg.CenterTaskbar);
            AppendMenuItem(menu, 402, "Hide Widgets Button (TaskbarDa=0)", m_Cfg.HideWidgets);
            AppendMenuItem(menu, 403, "Auto-Bypass Fullscreen Apps", m_Cfg.AutoBypassFullscreen);
            AppendMenuItem(menu, 404, "Opt-in: Resize Taskbar Window (Fights XAML Taskbar)", m_Cfg.ResizeTaskbar);
            Native.AppendMenuW(menu, Native.MF_SEPARATOR, UIntPtr.Zero, null);
            AppendMenuItem(menu, 901, "Exit and Restore Everything", false);

            Native.POINT pt;
            if (!Native.GetCursorPos(out pt))
            {
                pt.X = 0;
                pt.Y = 0;
            }
            long cmd = Native.TrackPopupMenuEx(menu, Native.TPM_RIGHTBUTTON | Native.TPM_RETURNCMD | Native.TPM_BOTTOMALIGN, pt.X, pt.Y, m_MainHwnd, IntPtr.Zero).ToInt64();
            Native.PostMessageW(m_MainHwnd, Native.WM_NULL, UIntPtr.Zero, IntPtr.Zero);
            Native.DestroyMenu(menu);
            if (cmd > 0) HandleMenuCommand((int)cmd);
        }

        private void ShowTrayBalloon()
        {
            if (m_Tray == null) return;
            int insetPx = m_Cfg.InsetPx;
            int topInsetPx = m_Cfg.TopInsetPx;
            if (m_Targets != null && m_Targets.Count > 0)
            {
                CornerGuardEngine.ResolveInsets(m_Targets[0], m_Cfg, out insetPx, out topInsetPx);
            }
            else if (m_Cfg.InsetAuto)
            {
                insetPx = (m_Cfg.Mode == Native.MODE_SMART) ? 36 : 32;
                if (m_Cfg.Mode == Native.MODE_SMART && topInsetPx == 0) topInsetPx = 12;
            }
            string text = string.Format(CultureInfo.InvariantCulture, "Mode: {0} | Inset: {1} px | Top: {2} px",
                CornerConfig.ModeName(m_Cfg.Mode), insetPx, topInsetPx);
            m_Tray.ShowBalloon("CaihongCornerGuard", text);
        }

        private IntPtr DaemonWndProc(IntPtr hWnd, uint msg, UIntPtr wParam, IntPtr lParam)
        {
            if (msg == Native.WM_TRAY_CALLBACK)
            {
                long lp = lParam.ToInt64();
                uint ev = (uint)(lp & 0xFFFF);
                if (ev == Native.WM_CONTEXTMENU || ev == Native.WM_RBUTTONUP || ev == Native.NIN_KEYSELECT)
                {
                    ShowTrayMenu();
                }
                else if (ev == Native.NIN_SELECT || ev == Native.WM_LBUTTONUP)
                {
                    ShowTrayBalloon();
                }
                return IntPtr.Zero;
            }

            if (msg == Native.WM_DISPLAYCHANGE || msg == Native.WM_DPICHANGED)
            {
                m_PendingDisplayChange = true;
                return IntPtr.Zero;
            }

            if (msg == Native.WM_SETTINGCHANGE)
            {
                long wp = (long)wParam.ToUInt64();
                if (wp != (long)Native.SPI_SETWORKAREA)
                {
                    m_PendingDisplayChange = true;
                }
                return IntPtr.Zero;
            }

            if (msg == Native.WM_CLOSE)
            {
                m_StopRequested = true;
                return IntPtr.Zero;
            }

            return Native.DefWindowProcW(hWnd, msg, wParam, lParam);
        }

        private void Cleanup()
        {
            if (m_CleanedUp) return;
            m_CleanedUp = true;

            if (m_Tray != null)
            {
                m_Tray.Remove();
                m_Tray = null;
            }

            try
            {
                string restoreSummary;
                CornerGuardEngine.RestoreAll(out restoreSummary);
                Console.WriteLine(restoreSummary);
            }
            catch
            {
            }
            CornerLog.Write(string.Format(CultureInfo.InvariantCulture, "DAEMON-STOP pid={0}", Native.GetCurrentProcessId()));

            if (m_MainHwnd != IntPtr.Zero)
            {
                Native.DestroyWindow(m_MainHwnd);
                m_MainHwnd = IntPtr.Zero;
            }
            if (m_Instance != IntPtr.Zero)
            {
                Native.UnregisterClassW(Native.WINDOW_CLASS_NAME, m_Instance);
            }
            ReleaseDaemonSyncObjects();
        }
    }

    internal static class Program
    {
        private static void PrintUsage()
        {
            Console.WriteLine("CaihongCornerGuard " + Native.VERSION);
            Console.WriteLine("Userspace rounded-corner safe-area manager for OnePlus Pad Pro (3000x2120 @ 200% DPI).");
            Console.WriteLine("Default safe mode: workarea-only (32px auto inset + SPI_SETWORKAREA + zero-flicker SetWindowPos nudge + TaskbarAl=1).");
            Console.WriteLine("Modes accept numeric 0/1/2 AND strings off/workarea-only/smart (CLI --mode and HKCU Mode value).");
            Console.WriteLine("");
            Console.WriteLine("Usage: CaihongCornerGuard.exe [options]");
            Console.WriteLine("  --mode <0|1|2|smart|workarea-only|off>  Operating mode (0=off, 1=workarea-only, 2=smart).");
            Console.WriteLine("  --inset <px|auto>                  Horizontal safe inset in physical px (auto: 32 workarea-only / 36 smart @ 3000x2120).");
            Console.WriteLine("  --top-inset <px>                   Top safe inset in physical px (default 0; smart uses 12 when 0).");
            Console.WriteLine("  --auto-inset                       Use DPI/resolution-scaled auto inset.");
            Console.WriteLine("  --monitor <internal|primary|all>   Monitor scope (default internal).");
            Console.WriteLine("  --center-taskbar                   Set TaskbarAl=1 (default in workarea-only and smart).");
            Console.WriteLine("  --no-center-taskbar                Do not modify TaskbarAl.");
            Console.WriteLine("  --hide-widgets                     Opt-in: set TaskbarDa=0 (hide Widgets button).");
            Console.WriteLine("  --show-widgets                     Restore/show Widgets button (default).");
            Console.WriteLine("  --resize-taskbar                   Opt-in: SetWindowPos taskbar inset (OFF by default; can fight XAML taskbar).");
            Console.WriteLine("  --no-resize-taskbar                Leave taskbar windows untouched (default).");
            Console.WriteLine("  --auto-bypass                      Bypass insets for fullscreen apps (default in smart mode).");
            Console.WriteLine("  --no-auto-bypass                   Disable fullscreen auto-bypass.");
            Console.WriteLine("  --once                             Apply once and exit (never spawns/notifies daemon).");
            Console.WriteLine("  --daemon                           Run background watchdog + tray icon.");
            Console.WriteLine("  --restore                          Restore WorkArea/taskbar/prefs and stop daemon (alias: --mode 0).");
            Console.WriteLine("  --status                           Print current status (read-only).");
            Console.WriteLine("  --help                             Show this help.");
            Console.WriteLine("");
            Console.WriteLine("Default action for --mode / --inset: apply immediately, notify daemon via Local\\CaihongCornerGuard_Reload or spawn --daemon.");
            Console.WriteLine("Config registry: HKCU\\" + Native.REG_ROOT);
            Console.WriteLine("Log: " + Native.LOG_PATH);
        }

        private static bool TryParseInt(string s, out int value)
        {
            return int.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out value);
        }

        private static int Main(string[] args)
        {
            try
            {
                Console.OutputEncoding = Encoding.UTF8;
            }
            catch
            {
            }

            CornerGuardEngine.EnableDpiAwareness();

            bool wantHelp = false;
            bool wantStatus = false;
            bool wantOnce = false;
            bool wantDaemon = false;
            bool wantRestore = false;
            bool hasConfigOverride = false;

            CornerConfig cfg = CornerConfig.Load();

            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i];
                string norm = a == null ? "" : a.Trim();
                string key = norm;
                string inlineVal = null;
                int eq = norm.IndexOf('=');
                if (eq > 0)
                {
                    key = norm.Substring(0, eq);
                    inlineVal = norm.Substring(eq + 1);
                }

                if (key == "--help" || key == "-h" || key == "/?")
                {
                    wantHelp = true;
                }
                else if (key == "--status" || key == "-s")
                {
                    wantStatus = true;
                }
                else if (key == "--once")
                {
                    wantOnce = true;
                }
                else if (key == "--daemon")
                {
                    wantDaemon = true;
                }
                else if (key == "--restore")
                {
                    wantRestore = true;
                }
                else if (key == "--mode" || key == "-m")
                {
                    string v = inlineVal;
                    if (v == null)
                    {
                        if (i + 1 >= args.Length)
                        {
                            Console.Error.WriteLine("Missing value for --mode.");
                            return 1;
                        }
                        i++;
                        v = args[i];
                    }
                    int parsed = CornerConfig.ParseMode(v);
                    if (parsed < 0)
                    {
                        Console.Error.WriteLine("Invalid mode: " + v + " (expected 0/1/2 or smart, workarea-only, off).");
                        return 1;
                    }
                    cfg.Mode = parsed;
                    hasConfigOverride = true;
                }
                else if (key == "--inset")
                {
                    string v = inlineVal;
                    if (v == null)
                    {
                        if (i + 1 >= args.Length)
                        {
                            Console.Error.WriteLine("Missing value for --inset.");
                            return 1;
                        }
                        i++;
                        v = args[i];
                    }
                    if (string.Equals(v, "auto", StringComparison.OrdinalIgnoreCase))
                    {
                        cfg.InsetAuto = true;
                    }
                    else
                    {
                        int px;
                        if (!TryParseInt(v, out px) || px < 0 || px > 160)
                        {
                            Console.Error.WriteLine("Invalid --inset value: " + v + " (expected 0..160 px or auto).");
                            return 1;
                        }
                        cfg.InsetAuto = false;
                        cfg.InsetPx = px;
                    }
                    hasConfigOverride = true;
                }
                else if (key == "--auto-inset")
                {
                    cfg.InsetAuto = true;
                    hasConfigOverride = true;
                }
                else if (key == "--top-inset")
                {
                    string v = inlineVal;
                    if (v == null)
                    {
                        if (i + 1 >= args.Length)
                        {
                            Console.Error.WriteLine("Missing value for --top-inset.");
                            return 1;
                        }
                        i++;
                        v = args[i];
                    }
                    int px;
                    if (!TryParseInt(v, out px) || px < 0 || px > 120)
                    {
                        Console.Error.WriteLine("Invalid --top-inset value: " + v + " (expected 0..120 px).");
                        return 1;
                    }
                    cfg.TopInsetPx = px;
                    hasConfigOverride = true;
                }
                else if (key == "--monitor")
                {
                    string v = inlineVal;
                    if (v == null)
                    {
                        if (i + 1 >= args.Length)
                        {
                            Console.Error.WriteLine("Missing value for --monitor.");
                            return 1;
                        }
                        i++;
                        v = args[i];
                    }
                    int scope = CornerConfig.ParseMonitorScope(v);
                    if (scope < 0)
                    {
                        Console.Error.WriteLine("Invalid --monitor value: " + v + " (expected internal, primary, all).");
                        return 1;
                    }
                    cfg.MonitorScope = scope;
                    hasConfigOverride = true;
                }
                else if (key == "--center-taskbar")
                {
                    cfg.CenterTaskbar = true;
                    hasConfigOverride = true;
                }
                else if (key == "--no-center-taskbar")
                {
                    cfg.CenterTaskbar = false;
                    hasConfigOverride = true;
                }
                else if (key == "--hide-widgets")
                {
                    cfg.HideWidgets = true;
                    hasConfigOverride = true;
                }
                else if (key == "--show-widgets")
                {
                    cfg.HideWidgets = false;
                    hasConfigOverride = true;
                }
                else if (key == "--resize-taskbar")
                {
                    cfg.ResizeTaskbar = true;
                    hasConfigOverride = true;
                }
                else if (key == "--no-resize-taskbar")
                {
                    cfg.ResizeTaskbar = false;
                    hasConfigOverride = true;
                }
                else if (key == "--auto-bypass")
                {
                    cfg.AutoBypassFullscreen = true;
                    hasConfigOverride = true;
                }
                else if (key == "--no-auto-bypass")
                {
                    cfg.AutoBypassFullscreen = false;
                    hasConfigOverride = true;
                }
                else
                {
                    Console.Error.WriteLine("Unknown argument: " + a);
                    Console.Error.WriteLine("Run with --help for usage.");
                    return 1;
                }
            }

            cfg.Clamp();

            if (wantHelp)
            {
                PrintUsage();
                return 0;
            }

            if (wantStatus)
            {
                Console.Write(CornerGuardEngine.BuildStatusReport(cfg));
                return 0;
            }

            if (wantRestore || (cfg.Mode == Native.MODE_OFF && (hasConfigOverride || wantOnce)))
            {
                // --restore or --mode 0/off: execute --restore immediately (stop daemon + restore).
                cfg.Mode = Native.MODE_OFF;
                cfg.Save();
                CornerGuardEngine.StopDaemonAndWait(3000);
                string restoreSummary;
                bool restored = CornerGuardEngine.RestoreAll(out restoreSummary);
                CornerLog.Write("CLI RESTORE " + restoreSummary);
                Console.WriteLine(restoreSummary);
                return restored ? 0 : 2;
            }

            if (hasConfigOverride)
            {
                cfg.Save();
                CornerLog.Write(string.Format(CultureInfo.InvariantCulture,
                    "CLI OVERRIDE mode={0}({1}) insetAuto={2} inset={3} top={4} once={5} daemon={6}",
                    CornerConfig.ModeName(cfg.Mode), cfg.Mode, cfg.InsetAuto ? "true" : "false",
                    cfg.InsetPx, cfg.TopInsetPx, wantOnce ? "true" : "false", wantDaemon ? "true" : "false"));
            }

            if (wantDaemon)
            {
                CornerGuardDaemon daemon = new CornerGuardDaemon();
                return daemon.Run();
            }

            if (wantOnce)
            {
                // Explicit --once: apply in this process and exit (never spawns a daemon).
                string onceSummary;
                bool onceOk = CornerGuardEngine.ApplyOnce(cfg, out onceSummary);
                Console.WriteLine(onceSummary);
                if (CornerGuardEngine.IsDaemonRunning())
                {
                    bool onceReloaded = CornerGuardEngine.TryReloadDaemon(1500);
                    CornerLog.Write("CLI NOTIFY daemon event=" + Native.RELOAD_EVENT_NAME + " ack=" + (onceReloaded ? "true" : "false"));
                }
                return onceOk ? 0 : 1;
            }

            if (hasConfigOverride)
            {
                // v1.2.0 default action for --mode / --inset WITHOUT --daemon/--status/--once:
                // 1) apply immediately (SPI_SETWORKAREA + zero-flicker maximized-window nudge) so
                //    toggling the CornerGuard tile in the Control Center is instantly visible;
                // 2) notify a running daemon via Local\CaihongCornerGuard_Reload or spawn a
                //    detached --daemon child when no daemon is running yet.
                string summary;
                bool ok = CornerGuardEngine.ApplyOnce(cfg, out summary);
                Console.WriteLine(summary);

                if (CornerGuardEngine.IsDaemonRunning())
                {
                    bool reloaded = CornerGuardEngine.TryReloadDaemon(1500);
                    CornerLog.Write("CLI NOTIFY daemon event=" + Native.RELOAD_EVENT_NAME + " ack=" + (reloaded ? "true" : "false"));
                }
                else
                {
                    int childPid = CornerGuardEngine.SpawnDaemonProcess();
                    CornerLog.Write("CLI SPAWN daemon --daemon pid=" + childPid.ToString(CultureInfo.InvariantCulture));
                }
                return ok ? 0 : 1;
            }

            Console.Write(CornerGuardEngine.BuildStatusReport(cfg));
            Console.WriteLine();
            PrintUsage();
            return 0;
        }
    }
}