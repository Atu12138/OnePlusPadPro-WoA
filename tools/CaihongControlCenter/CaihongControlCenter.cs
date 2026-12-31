/*
 * CaihongControlCenter.cs
 * -----------------------------------------------------------------------------
 * OnePlus Pad Pro (OPD2404 / caihong / SM8650) Windows 11 ARM64 tray utility
 * and background UX daemon.
 *
 * Zero external dependencies: compiles directly with the built-in .NET
 * Framework 4.x C# 5 compiler:
 *
 *   C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe
 *     /noconfig /target:winexe /platform:anycpu /codepage:65001
 *     /r:System.dll /r:System.Core.dll
 *     /r:System.Windows.Forms.dll /r:System.Drawing.dll
 *     /r:System.Management.dll /r:System.Web.Extensions.dll
 *     /out:CaihongControlCenter.exe
 *     CaihongControlCenter.cs CaihongArmouryUI.cs
 *
 * v3.7.6.0 SE (live profile power/cap visibility + one-click E-Bank + safe OS switch) adds:
 *   - Performance profile live strip (Overview + Page 1 性能与电源): directly beside the
 *     省电 / 均衡 / 性能 selectors it shows the active profile's real CPU/GPU frequency cap
 *     (X4 <=1.80/2.80/3.30GHz, Adreno 750 <=500/720/903MHz) AND the live whole-system
 *     power draw (W) derived from QcomPower battery/USB telemetry (plus batt/USB split).
 *   - 一键网银模式 (E-Bank Mode) surfaced as a prominent full-width Dashboard Overview card
 *     with a big Accent pill, live service/U-Key/admin/script status line; backend now runs
 *     管理员权限自检, invokes OptimizeBankEBank.ps1 -Apply when present (Edge IE compatibility,
 *     U-Key anti-drop, DPI) before the native SCM 5-service live toggle + 80% battery
 *     protection; busy state locks re-entry; still available in the 3x4 Quick Overlay
 *     16-tile catalog (default slot 9 = ebank) with the pencil edit icon untouched.
 *   - 电池保护 toggle now writes QcomPower Parameters, sends IOCTL_SHENG_CHARGE_MODE
 *     (0x0029A400, QcomPower battery control device, 0=AUTO / 1=BYPASS), reads back the
 *     driver/registry state and pops an immediate success/failure toast + badge/badge-tone
 *     refresh (never a silent no-op).
 *   - Safe one-click OS switch buttons (ConfirmSwitchToAndroid / ConfirmSwitchToMacOS):
 *     zero-GPT hardware SDAM2 direct reboot confirmation dialogs; runs
 *     C:\WinCaihong\CaihongBootSwitch.exe --to-android / --to-macos with NO boot329 image
 *     pre-flight, and transparently falls back to `shutdown.exe /r /t 0` (Sharky Boot
 *     Menu) when the tool is missing or exits non-zero.
 *   - AppVersion bumped to 3.7.6.0; all v3.7.5.0 SE invariants (zero left-edge trigger
 *     window, 3x4 overlay + pencil customizer, heart badge, twin buttons, Balanced-only
 *     S0ix, pure advapi32 SCM E-Bank backend, strict C# 5.0) kept 100%.
 *
 * v3.7.5.0 SE (complete removal of the legacy left-edge swipe trigger window) adds:
 *   - Completely removed the legacy left-edge swipe bar/pill trigger window and ALL
 *     of its wiring: the form class and its Win32 layered-window / pointer-capture
 *     code are gone from CaihongArmouryUI.cs, and CaihongControlCenter.cs no longer
 *     has the context field, constructor init, property, Set/Update methods, Cleanup
 *     disposal, AppConfig field or the dead user32/gdi32 layered-window P/Invokes and
 *     structs. No left-edge pill/strip window is ever created, shown, or polled.
 *   - Removed the Dashboard left-edge gesture switch entirely; the Page 3 card is
 *     now 热键与自动场景 with 3 clean switches (游戏插电 80% 旁路 / 应用自动配置 (Per-App)
 *     / 全局热键). Old config.json files that still contain the retired toggle key
 *     are ignored cleanly by the dictionary-based deserializer (backwards compatible).
 *   - 3x4 Quick Command Center overlay (CommandCenterOverlayForm) stays 100% intact:
 *     tray left-click opens it / tray double-click opens Dashboard, tray menu has
 *     快捷控制中心 SE (Ctrl+Alt+Space) + 自定义 3×4 快捷浮层…, global hotkeys
 *     Ctrl+Alt+Space / Win+Alt+C/R/B are unchanged, Dashboard 诊断与配置 keeps its
 *     快捷控制浮层 pill, and the header Pencil ✎ button + 16-tile customizer +
 *     zero tile right-click/long-press customizer are untouched.
 *   - Removed the unused RealTimeMonitorHudForm.lastCorner field (clean csc build).
 *   - AppVersion bumped to 3.7.5.0; all v3.7.3.0 SE invariants (dynamic tray ♥ heart
 *     badge + DestroyIcon safety, header pencil, 16-tile customizer, 7 StandardClick=
 *     false controls, zero legacy cleanup refs, twin buttons, Balanced-only S0ix,
 *     pure advapi32 SCM E-Bank backend, strict C# 5.0) kept 100%.
 *
 * v3.7.3.0 SE (dynamic taskbar tray ♥ battery-health-protection heart badge) adds:
 *   - 3-state dynamic taskbar tray icon via IconFactory.Create(bool pogoAttached,
 *     int heartState): HeartNormal = 0 (existing crisp ROG tablet icon — 80%
 *     protection OFF or one-time 100% override active), HeartArmed = 1
 *     (ChargeLimitEnable == 1 && !BypassOnce && ChargeLimitActive == 0 — emerald-
 *     green #22E58A miniature Heart (♥) badge in the bottom-right corner),
 *     HeartBypass = 2 (ChargeLimitActive == 1 — glowing crimson #FF3B5C Heart (♥)
 *     badge with soft halo ring + dark rim + specular highlight so the taskbar
 *     clearly shows "80% 旁路保护生效中 ♥" at a glance).
 *   - IconFactory.HeartPath / DrawHeartBadge: smooth bezier heart with dark rim
 *     and highlight; every HICON from Bitmap.GetHicon() is ALWAYS released via
 *     Native.DestroyIcon(hIcon) in a finally block (zero GDI handle leaks), and
 *     Icon.FromHandle clone owns the returned Icon for later Dispose().
 *   - ControlCenterContext caches all 6 possible tray icons (2 Pogo states x 3
 *     heart states) lazily in trayStateIcons[2, 3]; UpdateTrayBadgeState()
 *     compares the composite key (pogo ? 0 : 3) + heartState against
 *     trayIconStateKey and ONLY swaps tray.Icon when the state actually changes
 *     (never regenerated every tick; cached Icons disposed in Cleanup()).
 *   - CurrentTrayHeartState(): 2 when qcomChargeLimitActive != 0, else 1 when
 *     chargeLimitEnable != 0 && chargeLimitBypassOnce == 0 && qcomChargeLimitBypassOnce == 0,
 *     else 0 (normal).
 *   - BuildTrayTip() appends " | ♥ 80%旁路中" when ChargeLimitActive == 1 or
 *     " | ♥ 80%保护开" when armed; NotifyIcon.Text is clamped with
 *     Utils.Truncate(BuildTrayTip(), 62) (Windows hard limit is 63 chars, so
 *     NotifyIcon.Text can never throw ArgumentOutOfRangeException).
 *
 * v3.7.2.0 SE (header pencil tile editor) adds:
 *   - CommandCenterOverlayForm: all tile right-click / long-press menus removed
 *     (12 tiles are pure 1-tap controls); new header pencil button
 *     (ArmouryGlyph.Edit, PillKind.WindowBtn, 28x24dp, tooltip 自定义 3×4 磁贴)
 *     directly opens ctx.ShowOverlayCustomizer(); tray + system menu entries kept.
 *   - New ArmouryGlyph.Edit crisp vector pencil glyph in ArmouryTheme.DrawGlyph.
 *
 * v3.7.0.0 SE (ROG Ally-style customizable 3x4 Quick Command Center overlay tiles) adds:
 *   - OverlayTileCatalog with 16 canonical tile IDs (perf, hz, fastcharge, hud,
 *     night, eq, bt, swaplr, rotate, ebank, battprotect, system, taskbar,
 *     autobright, coloros, macos) + default 12-slot layout whose slot 9 is
 *     'ebank' so E-Bank Mode is immediately 1-tap visible on the 3x4 overlay.
 *   - AppConfig.OverlayTileIds persisted in config.json; strict normalization
 *     drops unknown IDs, removes duplicates and always yields exactly 12
 *     unique valid IDs (malformed values fall back cleanly to defaults).
 *   - ControlCenterContext.GetOverlayTileIds / SetOverlayTileIds /
 *     SetOverlayTileSlot (swaps when the tile already lives in another slot,
 *     never duplicates; saves config + SyncUi) / ResetOverlayTileIds /
 *     ShowOverlayCustomizer (modal ArmouryOverlayCustomizerForm).
 *   - Tray menu entry 自定义 3×4 快捷浮层…; Quick Overlay right-click menus
 *     (all 12 tiles) add 自定义此磁贴 ▸ + 编辑全部 12 格布局… + 恢复默认布局;
 *     Quick Overlay system menu adds 自定义 3×4 磁贴….
 *
 * v3.6.0.0 SE (native E-Bank Mode + live USB U-Key detection) adds:
 *   - Native SCM backend ArmouryEBankManager using pure advapi32.dll P/Invoke
 *     (OpenSCManagerW / OpenServiceW / QueryServiceStatus / StartServiceW /
 *     ControlService / CloseServiceHandle; ZERO System.ServiceProcess refs):
 *     manages 5 x86 Chinese enterprise banking background services
 *     (abcEBService, ICBC Daemon Service, OnKey Service _ICBC,
 *     HDZB_Service_PSBC, PSBCNetSignCNGGuardService). ON starts every installed
 *     bank service + SmartCard SCardSvr / CertPropSvc (polls briefly up to ~3s)
 *     and automatically enables QcomPower 80% Battery Protection
 *     (ChargeLimitEnable=1); OFF cleanly stops ONLY the 5 bank services (never
 *     touches SCardSvr / CertPropSvc / display / IFPC / any driver). Async
 *     ThreadPool worker (SetEBankModeAsync) never blocks the UI thread.
 *   - Live USB U-Key detection (Win32_PnPEntity WHERE Status='OK') runs in the
 *     background TelemetryWorker every ~5s and is cached in LiveTelemetrySnapshot
 *     (zero UI lag): TENDYRON -> 天地融 U 盾, INTERPASS / FEITIAN / VID_096E ->
 *     飞天诚信 U 盾, CIDCPSBC / HDZB -> 邮储/华大 U 盾, VID_1677 -> 银行 U 盾.
 *   - Overview quick toggle #4 is now 网银办公模式 (live checked = any bank service
 *     running); Page 3 诊断与配置 shows the live 企业网银与 U 盾 line + 网银模式
 *     toggle pill; tray menu and Quick Overlay system menu add
 *     网银办公模式 (农/工/邮储) with checked state and live status; [ArmourySE]
 *     diagnostics export adds EBankMode=... Services=... UKey=....
 *
 * v3.5.0.0 SE (double-click toggle fix + full ROG Armoury Crate SE UI declutter) adds:
 *   - Fixed the double-click toggle bug in all 6 custom clickable controls of
 *     CaihongArmouryUI.cs: constructors now set
 *     ControlStyles.StandardClick | ControlStyles.StandardDoubleClick = false so
 *     base.OnMouseUp no longer raises OnClick a second time (every toggle button
 *     such as 80% 旁路保护 / 单次充至 100% / quick toggles now flips exactly once).
 *   - Dashboard re-laid out on a strict 1060dp symmetric grid: Overview = 3 mode
 *     cards + 3 unified telemetry hero cards (CPU / GPU / 电池与供电) + 80% 电池健康
 *     保护 & 三系统一键切换 (2 equal cards) + 2x4 quick toggles; Page 1 = modes +
 *     unified live telemetry grid + 充电功率策略 & 实时监控悬浮窗 HUD; Page 2 = clean
 *     2x2 刷新率/音频 EQ/亮度与缩放/护眼色温; Page 3 = clean 2x2 键盘触控板/热键与自动场景
 *     /三系统切换与电源/诊断与配置.
 *   - 一键回 ColorOS + 一键切 macOS now share the exact same PillKind.Normal,
 *     ArmouryGlyph.System, size and font on both Overview and Peripherals; every
 *     card subtitle is a short human-readable Chinese phrase.
 *
 * v3.4.0.0 SE (Cleanup + S0ix-safe Turbo overlay) adds:
 *   - Removed dead corner-guard backend/config + legacy sound-fx helpers
 *     (zero remaining UI/backend/config references).
 *   - Overlay Tile 10 and Dashboard Quick Tile 6 are now live
 *     "80% 电池保护" toggles (QcomPower ChargeLimitEnable 0 <-> 1).
 *   - Display & Audio tab "电池保护与快充摘要" card (replaces old corner-guard card).
 *   - All 3 perf modes (省电/性能/增强) keep the S0ix-native Balanced scheme
 *     381b4222-f694-41f0-9685-ff5bb260df2e (High Performance scheme removed);
 *     Windows Modern Standby overlay power mode is applied via powrprof
 *     PowerSetActiveOverlayScheme (Better Battery / Balanced / Best Performance)
 *     alongside the SM8550Perf hardware IOCTLs.
 *
 * v3.3.0.0 SE (Mega Daily-Driver Upgrade) adds:
 *   - Instant <50ms open: native powrprof PowerSetActiveScheme (zero
 *     powercfg.exe spawn), pre-created/cached Dashboard + Command Center
 *     forms (Hide on close, async 1.5s pre-warm), and a dedicated background
 *     telemetry worker thread (1000ms when UI/HUD visible, 3000ms hidden)
 *     publishing an immutable LiveTelemetrySnapshot swapped atomically so
 *     ShowOverlay / OpenFullDashboard / RefreshLive do ZERO blocking I/O.
 *   - Real hardware 省电/性能/增强 profiles: SM8550Perf IOCTL
 *     SET_THERMAL_PROFILE (0x80002020) + SET_PRIME_CAP (0x80002018)
 *     (X4 1.8GHz / 2.8GHz / uncapped 3.3GHz) + S0ix-safe Balanced scheme +
 *     Modern Standby overlay power mode.
 *   - Full real-time telemetry: CPU % (GetSystemTimes) + X4/A720/A520 MHz &
 *     temp (PERF_STATUS_OUT 68B) + CPU W model, GPU %/MHz/°C (8KB tail of
 *     adreno750.log busy=/opp/Tgpu) + GPU W model, whole-system W from
 *     QcomPower\State (UsbPowerMw / BattPowerMw signed).
 *   - DPI presets (175/200/225% HKCU LogPixels), global Win+Alt hotkeys C/R/B
 *     (the original left-edge trigger strip was retired in v3.7.5.0 SE);
 *     Hardware DSPP gamma 3500-7500K + color presets
 *     (6500K / 6800K+contrast / 4500K) + Sunset auto-warm 19:00-07:00 +
 *     click-through night ultra-dim 0-65%; Per-App Auto Profile engine
 *     (config.ini [AppAutoProfile], office -> Silent, game -> Turbo+144Hz,
 *     optional game auto 80% bypass, restores previous profile on leave).
 * v3.2.0.0 SE adds 80% Battery Health Protection / Bypass Charging UI
 * (QcomPower Parameters: ChargeLimitEnable / ChargeLimitPercent /
 * ChargeLimitBypassOnce, clamped 60..95%; State: ChargeLimitActive /
 * ChargeLimitBypassOnce / ChargeLimitPct) with Dashboard pills + live badge
 * + HUD badge + tray/overlay quick toggles, AND Option B one-click
 * triple-boot switcher buttons (CaihongBootSwitch.exe --to-android /
 * --to-macos, boot329_boot.img pre-flight check, confirmation dialogs).
 * It builds on the v3.1.0.0 SE P1 Pure-Userspace Scenario Auto-Refresh Rate
 * (config.ini:\ScenarioRefresh Mode=0/1/2, 3s debounce) + fast-charge
 * telemetry (PowerMaxW, 27W/18W/5V selector) and the v3.0.0.0 SE ROG
 * Armoury Crate SE-style dark flagship UI (CaihongArmouryUI.cs): Floating
 * 3x4 Quick Command Center Overlay, full 4-page Armoury Dashboard SE with
 * GDI+ arc gauges, click-through Real-Time Monitor HUD, tray single/double
 * click routing, and global Ctrl+Alt+Space hotkey.
 *
 * Features:
 *   1. Modern Win11 dark tray icon + High-DPI quick control flyout
 *      (3000x2120 @ 200% scaling aware, PerMonitorV2)
 *   2. Pogo magnetic keyboard auto Tablet/Desktop handoff:
 *      - polls HKLM\SYSTEM\CurrentControlSet\Services\CaihongPogo\State
 *        (PogoAttached / AttachSeq / KeyboardBattery) every 500 ms, with
 *        GetRawInputDeviceList fallback when the State key does not exist;
 *      - on 1 -> 0 (detach): enables touch-keyboard auto-invoke
 *        (HKCU\Software\Microsoft\TabletTip\1.7\EnableDesktopModeAutoInvoke=1),
 *        refreshes Shell settings, looks for paired Bluetooth keyboards via
 *        bthprops.cpl (OnePlus / OPPO / Smart Keyboard / Pad / custom keyword),
 *        optionally keeps desktop mode when a BT keyboard is already connected,
 *        otherwise attempts an automatic HID service reconnect
 *        (BluetoothSetServiceState, HID UUID 00001124-0000-1000-8000-00805F9B34FB);
 *      - on 0 -> 1 (attach): restores EnableDesktopModeAutoInvoke=0 so the
 *        touch keyboard never pops up over the physical Pogo keyboard.
 *   3. Refresh rate switcher 60 / 90 / 120 / 144 Hz via EnumDisplaySettingsW +
 *      ChangeDisplaySettingsExW (native 3000x2120), plus Auto-DRR on AC/battery.
 *   4. Hardware night-light / colour temperature slider (2600K..6500K, presets
 *      6500K / 5000K / 4000K / 3200K) via gdi32 SetDeviceGammaRamp -> Adreno 750
 *      DPU10 hardware DSPP GC LUT. Restores 6500K on exit / session end.
 *   5. Smooth auto-brightness: QcomSensors ALS (HID collection VID 2717 /
 *      PID 5854 IOCTL_HID_GET_INPUT_REPORT, registry State and
 *      caihong_sensors.log fallbacks) -> CaihongBacklight dual-KTZ8866 hardware
 *      IOCTL (WMI WmiMonitorBrightness/Methods fallback) with EMA smoothing,
 *      7% deadband and 4%/tick slew limit (never jitters).
 *   6. Live telemetry dashboard: battery % + AC/DC + charge/discharge wattage
 *      (root\WMI BatteryStatus), Adreno750 Tgpu + latest devfreq MHz (tail of
 *      C:\Users\Public\adreno750.log), current resolution/refresh, Pogo state.
 *   7. Quick actions: Auto-Rotation toggle
 *      (HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\AutoRotation\Enable),
 *      Lock / Monitor off / Sleep, and confirmed clean reboot.
 *   8. Preferences persisted in %APPDATA%\CaihongControlCenter\config.json.
 *   9. Zero-latency detached BLE touchpad bridge: dedicated AboveNormal
 *      background thread parses the OnePlus keyboard touchpad COL03
 *      (VID 22D9 / PID 3869 / 7c6cf0aed8eb, UsagePage 0x000D Usage 0x0005,
 *      InLen 28) via HidP_GetUsages / HidP_GetUsageValue and injects 34-byte
 *      PTP frames (Report ID 11, 5 fingers + buttons) into CaihongPogo
 *      v1.2.4.0's certified Win11 PTP output collection COL08 (CAIH0004,
 *      UsagePage 0xFF00 Usage 0x01) only while PogoAttached == 0. First 5 raw
 *      frames are logged to C:\WinCaihong\CaihongControlCenter.log; lift-all
 *      is sent on pause / disconnect / exit.
 *  10. Live QcomPower\State fast-charge telemetry & policy submenu:
 *      UsbVoltMv / UsbCurrMa / UsbPowerMw / FastChargeMode / Sc8547Ready /
 *      BattPowerMw / BattTempDeciC (e.g. "充电: 8.4V / 1.9A (15.8W PD-9V) ·
 *      净入 +8.3W · 19.0°C · SC8547✓"), plus 充电策略 submenu writing
 *      HKLM\...\QcomPower\Parameters\EnableFastCharge (1=auto, 2=18W, 0=5V).
 *  11. Live BleTouchpadBridge telemetry (IsBridging / ForwardedFrames /
 *      LastPacketTick / LastError) in the tray keyboard line for detached
 *      Bluetooth touchpad bridging.
 *  12. One-click diagnostics export (导出系统状态报告) ->
 *      %USERPROFILE%\Desktop\CaihongWoA_Status.txt + notepad.exe.
 *  13. v3.2.0.0 SE 80% Battery Health Protection / Bypass Charging:
 *      toggles ChargeLimitEnable=1 + ChargeLimitPercent=80 (PM8550B system
 *      bypass power) or 0 (also clears ChargeLimitBypassOnce=0), one-time
 *      ChargeLimitBypassOnce=1 override to charge to 100% for the current
 *      plug session (QcomPower kernel auto-resets it to 0 on USB unplug),
 *      live badge from State: 旁路供电中 (80%) / 单次直充 100% / 80% 保护已启用.
 *  14. v3.2.0.0 SE Option B one-click triple-boot switcher:
 *      C:\WinCaihong\CaihongBootSwitch.exe --to-android / --to-macos with
 *      confirmation dialogs, boot329_boot.img pre-flight check, elevated
 *      hidden launch and stdout/stderr logging on non-zero exit; the
 *      existing 重启进 UEFI button stays as secondary option.
 */
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Text;
using System.Globalization;
using System.IO;
using System.Management;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Win32;
using WinTimer = System.Windows.Forms.Timer;

namespace CaihongControlCenter
{
    // =========================================================================
    // Native Win32 interop (64-bit ARM64 safe layouts)
    // =========================================================================

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    internal struct DEVMODEW
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmDeviceName;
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
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmFormName;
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

    [StructLayout(LayoutKind.Sequential)]
    internal struct SYSTEMTIME
    {
        public ushort wYear;
        public ushort wMonth;
        public ushort wDayOfWeek;
        public ushort wDay;
        public ushort wHour;
        public ushort wMinute;
        public ushort wSecond;
        public ushort wMilliseconds;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    internal struct BLUETOOTH_DEVICE_INFO
    {
        public uint dwSize;
        public ulong btAddr;
        public Guid Assigned;
        public uint ulClassOfDevice;
        public int fConnected;
        public int fRemembered;
        public int fAuthenticated;
        public SYSTEMTIME stLastSeen;
        public SYSTEMTIME stLastUsed;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 248)]
        public string szName;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct BLUETOOTH_DEVICE_SEARCH_PARAMS
    {
        public uint dwSize;
        public int fReturnAuthenticated;
        public int fReturnRemembered;
        public int fReturnUnknown;
        public int fReturnConnected;
        public int fIssueInquiry;
        public byte timeoutMultiplier;
        public IntPtr hRadio;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct BLUETOOTH_FIND_RADIO_PARAMS
    {
        public uint dwSize;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    internal struct BLUETOOTH_RADIO_INFO
    {
        public uint dwSize;
        public ulong ullAddress;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 248)]
        public string szName;
        public uint ulClassofDevice;
        public ushort lmpSubversion;
        public ushort manufacturer;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct RECT
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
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

    [StructLayout(LayoutKind.Sequential)]
    internal struct RAWINPUTDEVICELIST
    {
        public IntPtr hDevice;
        public uint dwType;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct SYSTEM_POWER_STATUS
    {
        public byte ACLineStatus;
        public byte BatteryFlag;
        public byte BatteryLifePercent;
        public byte SystemStatusFlag;
        public int BatteryLifeTime;
        public int BatteryFullLifeTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct SP_DEVICE_INTERFACE_DATA
    {
        public uint cbSize;
        public Guid InterfaceClassGuid;
        public uint Flags;
        public UIntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct HIDD_ATTRIBUTES
    {
        public uint Size;
        public ushort VendorID;
        public ushort ProductID;
        public ushort VersionNumber;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct CaihongBlReq
    {
        public uint Magic;
        public uint Cmd;
        public int Value;
        public uint Percent;
        public uint PowerOn;
        public int Status;
    }

    // Win32 OVERLAPPED (x64 / ARM64: 32 bytes; x86: 20 bytes).
    // Internal / InternalHigh must be pointer-sized (never uint) so the union
    // and hEvent land at the native ARM64 offsets (16..24..32).
    [StructLayout(LayoutKind.Sequential)]
    internal struct OVERLAPPED
    {
        public IntPtr Internal;
        public IntPtr InternalHigh;
        public uint Offset;
        public uint OffsetHigh;
        public IntPtr hEvent;
    }

    // Full native HIDP_CAPS (32 x USHORT = 64 bytes). HidP_GetCaps writes the
    // complete structure, so it must never be truncated to only used fields.
    [StructLayout(LayoutKind.Sequential)]
    internal struct HIDP_CAPS
    {
        public ushort Usage;
        public ushort UsagePage;
        public ushort InputReportByteLength;
        public ushort OutputReportByteLength;
        public ushort FeatureReportByteLength;
        public ushort Reserved0;
        public ushort Reserved1;
        public ushort Reserved2;
        public ushort Reserved3;
        public ushort Reserved4;
        public ushort Reserved5;
        public ushort Reserved6;
        public ushort Reserved7;
        public ushort Reserved8;
        public ushort Reserved9;
        public ushort Reserved10;
        public ushort Reserved11;
        public ushort Reserved12;
        public ushort Reserved13;
        public ushort Reserved14;
        public ushort Reserved15;
        public ushort Reserved16;
        public ushort NumberLinkCollectionNodes;
        public ushort NumberInputButtonCaps;
        public ushort NumberInputValueCaps;
        public ushort NumberInputDataIndices;
        public ushort NumberOutputButtonCaps;
        public ushort NumberOutputValueCaps;
        public ushort NumberOutputDataIndices;
        public ushort NumberFeatureButtonCaps;
        public ushort NumberFeatureValueCaps;
        public ushort NumberFeatureDataIndices;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct FILETIME
    {
        public uint dwLowDateTime;
        public uint dwHighDateTime;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct MEMORYSTATUSEX
    {
        public uint dwLength;
        public uint dwMemoryLoad;
        public ulong ullTotalPhys;
        public ulong ullAvailPhys;
        public ulong ullTotalPageFile;
        public ulong ullAvailPageFile;
        public ulong ullTotalVirtual;
        public ulong ullAvailVirtual;
        public ulong ullAvailExtendedVirtual;
    }

    internal static class Native
    {
        public const int ENUM_CURRENT_SETTINGS = -1;
        public const uint DM_BITSPERPEL = 0x00040000u;
        public const uint DM_PELSWIDTH = 0x00080000u;
        public const uint DM_PELSHEIGHT = 0x00100000u;
        public const uint DM_DISPLAYFREQUENCY = 0x00400000u;
        public const uint CDS_TEST = 0x00000002u;
        public const uint CDS_UPDATEREGISTRY = 0x00000001u;

        public const int SM_CONVERTIBLESLATEMODE = 0x2003;
        public const uint ABS_AUTOHIDE = 0x00000001u;
        public const uint ABS_ALWAYSONTOP = 0x00000002u;
        public const uint ABM_GETSTATE = 0x00000004u;
        public const uint ABM_SETSTATE = 0x0000000Au;
        public const ulong WNF_PO_SCENARIO_CHANGE = 0x7508BCA33D01C641UL;

        // BLE touchpad bridge (CreateFile / overlapped HID I/O)
        public const uint GENERIC_READ = 0x80000000u;
        public const uint GENERIC_WRITE = 0x40000000u;
        public const uint FILE_SHARE_READ_WRITE = 0x00000003u;
        public const uint OPEN_EXISTING = 3u;
        public const uint FILE_FLAG_OVERLAPPED = 0x40000000u;
        public const uint WAIT_OBJECT_0 = 0u;
        public const uint WAIT_TIMEOUT = 0x00000102u;
        public const int ERROR_IO_PENDING = 997;

        // ROG SE Armoury UI (global hotkey, volume keys, CPU/RAM telemetry)
        public const uint MOD_ALT = 0x0001u;
        public const uint MOD_WIN = 0x0008u;
        public const uint MOD_CONTROL = 0x0002u;
        public const uint MOD_NOREPEAT = 0x4000u;
        public const uint VK_SPACE = 0x20u;
        public const uint VK_B = 0x42u;
        public const uint VK_C = 0x43u;
        public const uint VK_R = 0x52u;
        public const byte VK_VOLUME_MUTE = 0xAD;
        public const byte VK_VOLUME_DOWN = 0xAE;
        public const byte VK_VOLUME_UP = 0xAF;
        public const uint KEYEVENTF_KEYUP = 0x0002u;

        [DllImport("user32.dll", EntryPoint = "EnumDisplaySettingsW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern bool EnumDisplaySettingsW(string lpszDeviceName, int iModeNum, ref DEVMODEW lpDevMode);

        [DllImport("user32.dll", EntryPoint = "ChangeDisplaySettingsExW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern int ChangeDisplaySettingsExW(string lpszDeviceName, ref DEVMODEW lpDevMode, IntPtr hwnd, uint dwflags, IntPtr lParam);

        [DllImport("user32.dll")]
        public static extern IntPtr GetDC(IntPtr hWnd);

        [DllImport("user32.dll")]
        public static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);

        [DllImport("gdi32.dll", SetLastError = true)]
        public static extern bool SetDeviceGammaRamp(IntPtr hdc, [In] ushort[] lpRamp);

        [DllImport("user32.dll")]
        public static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

        [DllImport("user32.dll")]
        public static extern uint GetDpiForSystem();

        [DllImport("user32.dll")]
        public static extern bool SetProcessDPIAware();

        [DllImport("shcore.dll")]
        public static extern int SetProcessDpiAwareness(int awareness);

        [DllImport("dwmapi.dll")]
        public static extern int DwmSetWindowAttribute(IntPtr hwnd, int dwAttribute, ref int pvAttribute, int cbAttribute);

        [DllImport("user32.dll")]
        public static extern bool DestroyIcon(IntPtr hIcon);

        [DllImport("user32.dll")]
        public static extern bool ReleaseCapture();

        [DllImport("user32.dll", EntryPoint = "SendMessageW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr SendMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr SendMessageTimeoutW(IntPtr hWnd, uint Msg, IntPtr wParam, string lParam, uint fuFlags, uint uTimeout, out IntPtr lpdwResult);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern bool LockWorkStation();

        [DllImport("kernel32.dll")]
        public static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS lpSystemPowerStatus);

        [DllImport("powrprof.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool SetSuspendState(byte bHibernate, byte bForceCritical, byte bDisableWakeEvent);

        [DllImport("kernel32.dll", EntryPoint = "CreateFileW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CloseHandle(IntPtr hObject);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, ref CaihongBlReq lpInBuffer, int nInBufferSize, ref CaihongBlReq lpOutBuffer, int nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);

        // v3.3.0.0 SE: raw DeviceIoControl for SM8550Perf (PERF_STATUS_OUT 68B / uint args)
        [DllImport("kernel32.dll", EntryPoint = "DeviceIoControl", SetLastError = true)]
        public static extern bool DeviceIoControlRaw(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, int nInBufferSize, byte[] lpOutBuffer, int nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);

        // v3.3.0.0 SE: sub-millisecond Windows power scheme switch (replaces powercfg.exe spawn)
        [DllImport("powrprof.dll")]
        public static extern uint PowerSetActiveScheme(IntPtr UserRootPowerKey, ref Guid SchemeGuid);

        // v3.4.0.0 SE: Windows 11 Modern Standby overlay power mode (S0ix-safe; scheme stays Balanced)
        [DllImport("powrprof.dll")]
        public static extern uint PowerSetActiveOverlayScheme(ref Guid OverlaySchemeGuid);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern uint GetRawInputDeviceList(IntPtr pRawInputDeviceList, ref uint uiNumDevices, uint cbSize);

        [DllImport("user32.dll", EntryPoint = "GetRawInputDeviceInfoW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern uint GetRawInputDeviceInfoW(IntPtr hDevice, uint uiCommand, IntPtr pData, ref uint pcbSize);

        [DllImport("hid.dll")]
        public static extern void HidD_GetHidGuid(out Guid hidGuid);

        [DllImport("hid.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_GetAttributes(IntPtr hDevice, ref HIDD_ATTRIBUTES attributes);

        [DllImport("hid.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_GetInputReport(IntPtr hDevice, byte[] reportBuffer, int reportBufferLength);

        [DllImport("setupapi.dll", EntryPoint = "SetupDiGetClassDevsW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr SetupDiGetClassDevsW(ref Guid classGuid, IntPtr enumerator, IntPtr hwndParent, uint flags);

        [DllImport("setupapi.dll", SetLastError = true)]
        public static extern bool SetupDiEnumDeviceInterfaces(IntPtr deviceInfoSet, IntPtr deviceInfoData, ref Guid interfaceClassGuid, uint memberIndex, ref SP_DEVICE_INTERFACE_DATA deviceInterfaceData);

        [DllImport("setupapi.dll", EntryPoint = "SetupDiGetDeviceInterfaceDetailW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern bool SetupDiGetDeviceInterfaceDetailW(IntPtr deviceInfoSet, ref SP_DEVICE_INTERFACE_DATA deviceInterfaceData, IntPtr deviceInterfaceDetailData, int deviceInterfaceDetailDataSize, out int requiredSize, IntPtr deviceInfoData);

        [DllImport("setupapi.dll")]
        public static extern bool SetupDiDestroyDeviceInfoList(IntPtr deviceInfoSet);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern IntPtr BluetoothFindFirstDevice(ref BLUETOOTH_DEVICE_SEARCH_PARAMS searchParams, ref BLUETOOTH_DEVICE_INFO deviceInfo);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern bool BluetoothFindNextDevice(IntPtr hFind, ref BLUETOOTH_DEVICE_INFO deviceInfo);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern bool BluetoothFindDeviceClose(IntPtr hFind);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern IntPtr BluetoothFindFirstRadio(ref BLUETOOTH_FIND_RADIO_PARAMS findRadioParams, out IntPtr radio);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern bool BluetoothFindRadioClose(IntPtr hFind);

        [DllImport("bthprops.cpl", SetLastError = true)]
        public static extern uint BluetoothSetServiceState(IntPtr hRadio, ref BLUETOOTH_DEVICE_INFO deviceInfo, ref Guid serviceGuid, uint serviceFlags);

        [DllImport("BluetoothAPIs.dll", SetLastError = true)]
        public static extern uint BluetoothGetRadioInfo(IntPtr hRadio, ref BLUETOOTH_RADIO_INFO pRadioInfo);

        [DllImport("ntdll.dll")]
        public static extern int NtUpdateWnfStateData(ref ulong StateName, IntPtr Buffer, int Length, IntPtr TypeId, IntPtr ExplicitScope, int ChangeStamp, uint CheckStamp);

        [DllImport("user32.dll")]
        public static extern int GetSystemMetrics(int nIndex);

        [DllImport("user32.dll", EntryPoint = "FindWindowW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr FindWindowW(string lpClassName, string lpWindowName);

        [DllImport("shell32.dll")]
        public static extern UIntPtr SHAppBarMessage(uint dwMessage, ref APPBARDATA pData);

        [DllImport("kernel32.dll", EntryPoint = "CreateEventW", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr CreateEventW(IntPtr lpEventAttributes, bool bManualReset, bool bInitialState, string lpName);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool ResetEvent(IntPtr hEvent);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern uint WaitForSingleObject(IntPtr hHandle, uint dwMilliseconds);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool GetOverlappedResult(IntPtr hFile, ref OVERLAPPED lpOverlapped, out uint lpNumberOfBytesTransferred, bool bWait);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CancelIoEx(IntPtr hFile, ref OVERLAPPED lpOverlapped);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool ReadFile(IntPtr hFile, IntPtr lpBuffer, uint nNumberOfBytesToRead, IntPtr lpNumberOfBytesRead, ref OVERLAPPED lpOverlapped);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool WriteFile(IntPtr hFile, byte[] lpBuffer, uint nNumberOfBytesToWrite, out uint lpNumberOfBytesWritten, IntPtr lpOverlapped);

        [DllImport("hid.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_GetPreparsedData(IntPtr HidDeviceObject, out IntPtr PreparsedData);

        [DllImport("hid.dll")]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_FreePreparsedData(IntPtr PreparsedData);

        [DllImport("hid.dll")]
        public static extern int HidP_GetCaps(IntPtr PreparsedData, out HIDP_CAPS Capabilities);

        [DllImport("hid.dll")]
        public static extern int HidP_GetUsages(int ReportType, ushort UsagePage, ushort LinkCollection, [Out] ushort[] UsageList, ref uint UsageLength, IntPtr PreparsedData, IntPtr Report, uint ReportLength);

        [DllImport("hid.dll")]
        public static extern int HidP_GetUsageValue(int ReportType, ushort UsagePage, ushort LinkCollection, ushort Usage, out uint UsageValue, IntPtr PreparsedData, IntPtr Report, uint ReportLength);

        [DllImport("hid.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_SetNumInputBuffers(IntPtr HidDeviceObject, uint NumberBuffers);

        [DllImport("hid.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool HidD_SetOutputReport(IntPtr HidDeviceObject, byte[] ReportBuffer, int ReportBufferLength);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern bool RegisterHotKey(IntPtr hWnd, int id, uint fsModifiers, uint vk);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern bool UnregisterHotKey(IntPtr hWnd, int id);

        [DllImport("user32.dll")]
        public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);

        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool GetSystemTimes(out FILETIME lpIdleTime, out FILETIME lpKernelTime, out FILETIME lpUserTime);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.U1)]
        public static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX lpBuffer);

        // v3.1.0.0 SE scenario auto-refresh: foreground window / fullscreen game detection
        [DllImport("user32.dll")]
        public static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll", SetLastError = true)]
        public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll", SetLastError = true)]
        public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

        public static void EnableHighDpi()
        {
            try
            {
                if (SetProcessDpiAwarenessContext(new IntPtr(-4))) return;
            }
            catch { }
            try
            {
                SetProcessDpiAwareness(2);
                return;
            }
            catch { }
            try { SetProcessDPIAware(); } catch { }
        }

        public static bool IsAcOnline(out bool known)
        {
            known = false;
            try
            {
                SYSTEM_POWER_STATUS sps;
                if (!GetSystemPowerStatus(out sps)) return false;
                if (sps.ACLineStatus == 1) { known = true; return true; }
                if (sps.ACLineStatus == 0) { known = true; return false; }
            }
            catch { }
            return false;
        }

        public static void BroadcastSettingChange(string area)
        {
            BroadcastSettingChangeTimeout(area, 800u);
        }

        public static void BroadcastSettingChangeTimeout(string area, uint timeoutMs)
        {
            try
            {
                IntPtr res;
                SendMessageTimeoutW(new IntPtr(0xFFFF), 0x001Au, IntPtr.Zero, area, 0x0002u, timeoutMs, out res);
            }
            catch { }
        }

        public static int SignalWnfPoScenarioChange()
        {
            try
            {
                ulong stateName = WNF_PO_SCENARIO_CHANGE;
                return NtUpdateWnfStateData(ref stateName, IntPtr.Zero, 0, IntPtr.Zero, IntPtr.Zero, 0, 0u);
            }
            catch { return -1; }
        }
    }

    // =========================================================================
    // Misc helpers / logging / configuration
    // =========================================================================

    internal static class Utils
    {
        public static string Truncate(string s, int max)
        {
            if (string.IsNullOrEmpty(s)) return "";
            if (max <= 0) return "";
            if (s.Length <= max) return s;
            if (max == 1) return s.Substring(0, 1);
            return s.Substring(0, max - 1) + "\u2026";
        }

        public static int RegToInt(object v, int def)
        {
            if (v == null) return def;
            try { return Convert.ToInt32(v, CultureInfo.InvariantCulture); } catch { return def; }
        }

        public static int ClampInt(int v, int min, int max)
        {
            if (v < min) return min;
            if (v > max) return max;
            return v;
        }

        public static double Clamp01(double v)
        {
            if (v < 0.0) return 0.0;
            if (v > 1.0) return 1.0;
            return v;
        }

        public static bool BytesEqual(byte[] a, byte[] b)
        {
            if (a == null || b == null) return false;
            if (a.Length != b.Length) return false;
            for (int i = 0; i < a.Length; i++)
            {
                if (a[i] != b[i]) return false;
            }
            return true;
        }
    }

    internal static class AppLog
    {
        private static readonly object Sync = new object();

        public static void Write(string msg)
        {
            try
            {
                string dir = AppConfig.ConfigDir;
                Directory.CreateDirectory(dir);
                string path = Path.Combine(dir, "controlcenter.log");
                FileInfo fi = new FileInfo(path);
                if (fi.Exists && fi.Length > 262144L)
                {
                    try { File.Delete(path); } catch { }
                }
                string line = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture) + " " + msg + Environment.NewLine;
                lock (Sync)
                {
                    File.AppendAllText(path, line, Encoding.UTF8);
                }
            }
            catch { }
        }
    }

    // =========================================================================
    // v3.7.0.0 SE: 3x4 Quick Command Center overlay tile catalog + layout model
    // 16 canonical tile IDs, default 12-slot layout (slot 9 = 'ebank' out of
    // the box so E-Bank Mode is immediately 1-tap visible on the overlay),
    // strict normalization (12 unique valid IDs, unknown IDs dropped, missing
    // slots filled from defaults, malformed input falls back to defaults).
    // =========================================================================
    internal static class OverlayTileCatalog
    {
        public const int SlotCount = 12;
        public const int TileCount = 16;
        public const string IdPerf = "perf";
        public const string IdHz = "hz";
        public const string IdFastCharge = "fastcharge";
        public const string IdHud = "hud";
        public const string IdNight = "night";
        public const string IdEq = "eq";
        public const string IdBt = "bt";
        public const string IdSwapLr = "swaplr";
        public const string IdRotate = "rotate";
        public const string IdEBank = "ebank";
        public const string IdBattProtect = "battprotect";
        public const string IdSystem = "system";
        public const string IdTaskbar = "taskbar";
        public const string IdAutoBright = "autobright";
        public const string IdColorOs = "coloros";
        public const string IdMacOs = "macos";

        public static readonly string[] Ids = new string[]
        {
            "perf", "hz", "fastcharge", "hud", "night", "eq", "bt", "swaplr",
            "rotate", "ebank", "battprotect", "system", "taskbar", "autobright", "coloros", "macos"
        };

        // Default 12-slot 3x4 layout: slot 9 = 'ebank' so E-Bank Mode is 1-tap visible.
        public static readonly string[] DefaultIds = new string[]
        {
            "perf", "hz", "fastcharge", "hud", "night", "eq", "bt", "swaplr",
            "rotate", "ebank", "battprotect", "system"
        };

        private static readonly string[] Titles = new string[]
        {
            "\u8fd0\u884c\u6a21\u5f0f",             // perf       运行模式
            "\u5237\u65b0\u7387",                   // hz         刷新率
            "\u5145\u7535\u7b56\u7565",             // fastcharge 充电策略
            "\u5b9e\u65f6\u76d1\u63a7",             // hud        实时监控
            "\u62a4\u773c\u8272\u6e29",             // night      护眼色温
            "\u97f3\u9891 EQ",                      // eq         音频 EQ
            "\u84dd\u7259\u952e\u76d8",             // bt         蓝牙键盘
            "\u58f0\u9053\u7ffb\u8f6c",             // swaplr     声道翻转
            "\u81ea\u52a8\u65cb\u8f6c",             // rotate     自动旋转
            "\u7f51\u94f6\u529e\u516c",             // ebank      网银办公
            "80% \u4fdd\u62a4",                     // battprotect 80% 保护
            "\u4e09\u7cfb\u7edf",                   // system     三系统
            "\u5e73\u677f\u4efb\u52a1\u680f",       // taskbar    平板任务栏
            "\u81ea\u52a8\u4eae\u5ea6",             // autobright 自动亮度
            "\u56de ColorOS",                       // coloros    回 ColorOS
            "\u5207 macOS"                          // macos      切 macOS
        };

        private static readonly ArmouryGlyph[] Glyphs = new ArmouryGlyph[]
        {
            ArmouryGlyph.Power,
            ArmouryGlyph.Monitor,
            ArmouryGlyph.Battery,
            ArmouryGlyph.Hud,
            ArmouryGlyph.Moon,
            ArmouryGlyph.Audio,
            ArmouryGlyph.Keyboard,
            ArmouryGlyph.Swap,
            ArmouryGlyph.Rotate,
            ArmouryGlyph.Shield,
            ArmouryGlyph.Battery,
            ArmouryGlyph.System,
            ArmouryGlyph.Taskbar,
            ArmouryGlyph.Sun,
            ArmouryGlyph.System,
            ArmouryGlyph.System
        };

        public static string DefaultCsv
        {
            get { return string.Join(",", DefaultIds); }
        }

        public static string NormalizeId(string id)
        {
            if (id == null) return "";
            string s = id.Trim().ToLowerInvariant();
            for (int i = 0; i < Ids.Length; i++)
            {
                if (Ids[i] == s) return s;
            }
            return "";
        }

        public static int IndexOfId(string id)
        {
            string n = NormalizeId(id);
            if (n.Length == 0) return -1;
            for (int i = 0; i < Ids.Length; i++)
            {
                if (Ids[i] == n) return i;
            }
            return -1;
        }

        public static string GetTitle(string id)
        {
            int idx = IndexOfId(id);
            if (idx < 0) idx = 0;
            return Titles[idx];
        }

        public static ArmouryGlyph GetGlyph(string id)
        {
            int idx = IndexOfId(id);
            if (idx < 0) idx = 0;
            return Glyphs[idx];
        }

        public static string[] GetDefaultIds()
        {
            string[] copy = new string[SlotCount];
            for (int i = 0; i < SlotCount; i++) copy[i] = DefaultIds[i];
            return copy;
        }

        public static string NormalizeLayoutCsv(string csv)
        {
            string[] raw = string.IsNullOrEmpty(csv) ? new string[0] : csv.Split(',');
            return NormalizeLayoutArray(raw);
        }

        public static string NormalizeLayoutArray(string[] ids)
        {
            List<string> result = new List<string>(SlotCount);
            bool[] used = new bool[TileCount];
            if (ids != null)
            {
                for (int i = 0; i < ids.Length && result.Count < SlotCount; i++)
                {
                    int idx = IndexOfId(ids[i]);
                    if (idx < 0 || used[idx]) continue;
                    used[idx] = true;
                    result.Add(Ids[idx]);
                }
            }
            // Fill any remaining slots from the default layout first, then any
            // other canonical tile so the result is always exactly 12 unique IDs.
            for (int i = 0; i < DefaultIds.Length && result.Count < SlotCount; i++)
            {
                int idx = IndexOfId(DefaultIds[i]);
                if (idx < 0 || used[idx]) continue;
                used[idx] = true;
                result.Add(Ids[idx]);
            }
            for (int i = 0; i < Ids.Length && result.Count < SlotCount; i++)
            {
                if (used[i]) continue;
                used[i] = true;
                result.Add(Ids[i]);
            }
            return string.Join(",", result.ToArray());
        }

        public static string[] ParseLayout(string csv)
        {
            string normalized = NormalizeLayoutCsv(csv);
            string[] parts = normalized.Split(',');
            string[] result = new string[SlotCount];
            for (int i = 0; i < SlotCount; i++)
            {
                result[i] = (i < parts.Length && parts[i].Length > 0) ? parts[i] : DefaultIds[i];
            }
            return result;
        }
    }

    internal sealed class AppConfig
    {
        public string BluetoothKeyboardName = "";
        public bool AutoReconnectBtKeyboard = true;
        public bool KeepDesktopModeWhenBtKeyboardConnected = false;
        public bool AutoCollapseTaskbarInTabletMode = true;
        public bool AutoSwapAudioOn180 = true;
        public int EqPreset = 0;
        public bool ShowNotifications = true;
        public bool AutoDrrEnabled = false;
        public int AcRefreshHz = 144;
        public int BatteryRefreshHz = 90;
        public bool NightLightEnabled = false;
        public int NightLightKelvin = 6500;
        public bool AutoBrightnessEnabled = false;
        public int ManualBrightness = 50;
        // ROG Armoury Crate SE v3.0.0.0 state
        public int PerfProfile = 1;
        public int MonitorHudMode = 0;
        public int MonitorHudCorner = 0;
        public int MonitorHudOpacity = 90;
        public int MonitorHudInsetPx = 36;
        public int VolumePct = 65;
        public bool VolumeMuted = false;
        // ROG Armoury Crate SE v3.3.0.0 state (legacy swipe toggle key retired in v3.7.5.0;
        // unknown keys in old config.json files are ignored cleanly by the dictionary loader)
        public bool HotkeysEnabled = true;
        public bool SunsetAutoWarmEnabled = false;
        public int NightUltraDimPct = 0;
        public int DpiScalePct = 200;
        public int ColorPreset = 0;
        // v3.7.0.0 SE: 3x4 Quick Command Center overlay layout (12 comma-separated tile IDs)
        public string OverlayTileIds = OverlayTileCatalog.DefaultCsv;

        // Runtime only (never serialized)
        public bool LoadedFromDisk = false;

        public static string ConfigDir
        {
            get
            {
                return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "CaihongControlCenter");
            }
        }

        public static string ConfigPath
        {
            get { return Path.Combine(ConfigDir, "config.json"); }
        }

        public static AppConfig Load()
        {
            AppConfig c = new AppConfig();
            try
            {
                string path = ConfigPath;
                if (!File.Exists(path)) return c;
                JavaScriptSerializer ser = new JavaScriptSerializer();
                string json = File.ReadAllText(path, Encoding.UTF8);
                Dictionary<string, object> d = ser.Deserialize<Dictionary<string, object>>(json);
                if (d == null) return c;
                c.BluetoothKeyboardName = ReadString(d, "BluetoothKeyboardName", c.BluetoothKeyboardName);
                c.AutoReconnectBtKeyboard = ReadBool(d, "AutoReconnectBtKeyboard", c.AutoReconnectBtKeyboard);
                bool keepDesktop = c.KeepDesktopModeWhenBtKeyboardConnected;
                if (d.ContainsKey("KeepDesktopModeWhenBtKeyboardConnected")) keepDesktop = ReadBool(d, "KeepDesktopModeWhenBtKeyboardConnected", keepDesktop);
                else if (d.ContainsKey("KeepDesktopModeIfBtKeyboardConnected")) keepDesktop = ReadBool(d, "KeepDesktopModeIfBtKeyboardConnected", keepDesktop);
                c.KeepDesktopModeWhenBtKeyboardConnected = keepDesktop;
                c.AutoCollapseTaskbarInTabletMode = ReadBool(d, "AutoCollapseTaskbarInTabletMode", c.AutoCollapseTaskbarInTabletMode);
                c.AutoSwapAudioOn180 = ReadBool(d, "AutoSwapAudioOn180", c.AutoSwapAudioOn180);
                c.EqPreset = Utils.ClampInt(ReadInt(d, "EqPreset", c.EqPreset), 0, 3);
                c.ShowNotifications = ReadBool(d, "ShowNotifications", c.ShowNotifications);
                c.AutoDrrEnabled = ReadBool(d, "AutoDrrEnabled", c.AutoDrrEnabled);
                c.AcRefreshHz = ClampAcHz(ReadInt(d, "AcRefreshHz", c.AcRefreshHz));
                c.BatteryRefreshHz = ClampBatteryHz(ReadInt(d, "BatteryRefreshHz", c.BatteryRefreshHz));
                c.NightLightEnabled = ReadBool(d, "NightLightEnabled", c.NightLightEnabled);
                c.NightLightKelvin = Utils.ClampInt(ReadInt(d, "NightLightKelvin", c.NightLightKelvin), 3500, 7500);
                c.AutoBrightnessEnabled = ReadBool(d, "AutoBrightnessEnabled", c.AutoBrightnessEnabled);
                c.ManualBrightness = Utils.ClampInt(ReadInt(d, "ManualBrightness", c.ManualBrightness), 5, 100);
                c.PerfProfile = Utils.ClampInt(ReadInt(d, "PerfProfile", c.PerfProfile), 0, 2);
                c.MonitorHudMode = Utils.ClampInt(ReadInt(d, "MonitorHudMode", c.MonitorHudMode), 0, 2);
                c.MonitorHudCorner = Utils.ClampInt(ReadInt(d, "MonitorHudCorner", c.MonitorHudCorner), 0, 3);
                c.MonitorHudOpacity = Utils.ClampInt(ReadInt(d, "MonitorHudOpacity", c.MonitorHudOpacity), 35, 100);
                c.MonitorHudInsetPx = Utils.ClampInt(ReadInt(d, "MonitorHudInsetPx", c.MonitorHudInsetPx), 24, 140);
                c.VolumePct = Utils.ClampInt(ReadInt(d, "VolumePct", c.VolumePct), 0, 100);
                c.VolumeMuted = ReadBool(d, "VolumeMuted", c.VolumeMuted);
                c.HotkeysEnabled = ReadBool(d, "HotkeysEnabled", c.HotkeysEnabled);
                c.SunsetAutoWarmEnabled = ReadBool(d, "SunsetAutoWarmEnabled", c.SunsetAutoWarmEnabled);
                c.NightUltraDimPct = Utils.ClampInt(ReadInt(d, "NightUltraDimPct", c.NightUltraDimPct), 0, 65);
                c.DpiScalePct = ClampDpiPreset(ReadInt(d, "DpiScalePct", c.DpiScalePct));
                c.ColorPreset = Utils.ClampInt(ReadInt(d, "ColorPreset", c.ColorPreset), 0, 3);
                c.OverlayTileIds = OverlayTileCatalog.NormalizeLayoutCsv(ReadString(d, "OverlayTileIds", c.OverlayTileIds));
                c.LoadedFromDisk = true;
            }
            catch (Exception ex)
            {
                AppLog.Write("Config load error: " + ex.Message);
            }
            return c;
        }

        public void Save()
        {
            try
            {
                Directory.CreateDirectory(ConfigDir);
                Dictionary<string, object> d = new Dictionary<string, object>();
                d["BluetoothKeyboardName"] = BluetoothKeyboardName ?? "";
                d["AutoReconnectBtKeyboard"] = AutoReconnectBtKeyboard;
                d["KeepDesktopModeWhenBtKeyboardConnected"] = KeepDesktopModeWhenBtKeyboardConnected;
                d["KeepDesktopModeIfBtKeyboardConnected"] = KeepDesktopModeWhenBtKeyboardConnected;
                d["AutoCollapseTaskbarInTabletMode"] = AutoCollapseTaskbarInTabletMode;
                d["AutoSwapAudioOn180"] = AutoSwapAudioOn180;
                d["EqPreset"] = EqPreset;
                d["ShowNotifications"] = ShowNotifications;
                d["AutoDrrEnabled"] = AutoDrrEnabled;
                d["AcRefreshHz"] = AcRefreshHz;
                d["BatteryRefreshHz"] = BatteryRefreshHz;
                d["NightLightEnabled"] = NightLightEnabled;
                d["NightLightKelvin"] = NightLightKelvin;
                d["AutoBrightnessEnabled"] = AutoBrightnessEnabled;
                d["ManualBrightness"] = ManualBrightness;
                d["PerfProfile"] = PerfProfile;
                d["MonitorHudMode"] = MonitorHudMode;
                d["MonitorHudCorner"] = MonitorHudCorner;
                d["MonitorHudOpacity"] = MonitorHudOpacity;
                d["MonitorHudInsetPx"] = MonitorHudInsetPx;
                d["VolumePct"] = VolumePct;
                d["VolumeMuted"] = VolumeMuted;
                d["HotkeysEnabled"] = HotkeysEnabled;
                d["SunsetAutoWarmEnabled"] = SunsetAutoWarmEnabled;
                d["NightUltraDimPct"] = NightUltraDimPct;
                d["DpiScalePct"] = DpiScalePct;
                d["ColorPreset"] = ColorPreset;
                d["OverlayTileIds"] = OverlayTileCatalog.NormalizeLayoutCsv(OverlayTileIds);
                JavaScriptSerializer ser = new JavaScriptSerializer();
                string json = ser.Serialize(d);
                string path = ConfigPath;
                string tmp = path + ".tmp";
                File.WriteAllText(tmp, json, new UTF8Encoding(false));
                if (File.Exists(path)) File.Delete(path);
                File.Move(tmp, path);
            }
            catch (Exception ex)
            {
                AppLog.Write("Config save error: " + ex.Message);
            }
        }

        public static int ClampAcHz(int v)
        {
            if (v == 60 || v == 90 || v == 120 || v == 144) return v;
            return 144;
        }

        public static int ClampBatteryHz(int v)
        {
            if (v == 60 || v == 90 || v == 120) return v;
            return 90;
        }

        public static int ClampDpiPreset(int v)
        {
            if (v == 175 || v == 200 || v == 225) return v;
            return 200;
        }

        private static string ReadString(Dictionary<string, object> d, string k, string def)
        {
            object v;
            if (d.TryGetValue(k, out v) && v is string) return (string)v;
            return def;
        }

        private static bool ReadBool(Dictionary<string, object> d, string k, bool def)
        {
            object v;
            if (d.TryGetValue(k, out v) && v != null)
            {
                if (v is bool) return (bool)v;
                try { return Convert.ToInt32(v, CultureInfo.InvariantCulture) != 0; } catch { }
            }
            return def;
        }

        private static int ReadInt(Dictionary<string, object> d, string k, int def)
        {
            object v;
            if (d.TryGetValue(k, out v) && v != null)
            {
                try { return Convert.ToInt32(v, CultureInfo.InvariantCulture); } catch { }
            }
            return def;
        }
    }

    // =========================================================================
    // UI theme + custom Win11 dark controls
    // =========================================================================

    internal static class Ui
    {
        public static readonly Color Bg = Color.FromArgb(24, 24, 27);
        public static readonly Color Card = Color.FromArgb(34, 34, 38);
        public static readonly Color Border = Color.FromArgb(54, 54, 62);
        public static readonly Color TextMain = Color.FromArgb(245, 245, 247);
        public static readonly Color TextSub = Color.FromArgb(160, 160, 170);
        public static readonly Color Accent = Color.FromArgb(235, 0, 40);
        public static readonly Color AccentSoft = Color.FromArgb(255, 96, 118);
        public static readonly Color Good = Color.FromArgb(74, 222, 158);

        public static float Scale = 1f;
        public static string FontFamilyName = "Segoe UI";
        private static readonly Dictionary<string, Font> FontCache = new Dictionary<string, Font>();

        public static void Init()
        {
            Scale = 1f;
            try
            {
                uint dpi = Native.GetDpiForSystem();
                if (dpi >= 96u && dpi <= 480u) Scale = dpi / 96.0f;
            }
            catch { Scale = 1f; }
            if (Scale < 1f) Scale = 1f;

            try
            {
                bool hasYaHei = false;
                bool hasSegoe = false;
                using (InstalledFontCollection fc = new InstalledFontCollection())
                {
                    FontFamily[] fams = fc.Families;
                    for (int i = 0; i < fams.Length; i++)
                    {
                        string n = fams[i].Name;
                        if (string.Equals(n, "Microsoft YaHei UI", StringComparison.OrdinalIgnoreCase)) hasYaHei = true;
                        if (string.Equals(n, "Segoe UI", StringComparison.OrdinalIgnoreCase)) hasSegoe = true;
                    }
                }
                FontFamilyName = hasYaHei ? "Microsoft YaHei UI" : (hasSegoe ? "Segoe UI" : "Tahoma");
            }
            catch { FontFamilyName = "Segoe UI"; }

            FontCache.Clear();
        }

        public static int S(int px)
        {
            return (int)Math.Round(px * Scale);
        }

        public static float S(float px)
        {
            return px * Scale;
        }

        public static float SF(float px)
        {
            float v = px * Scale;
            if (v < 1f) v = 1f;
            return v;
        }

        public static Font MakeFont(float pt, bool bold)
        {
            string key = pt.ToString("0.##", CultureInfo.InvariantCulture) + "|" + (bold ? "B" : "R");
            Font f;
            if (FontCache.TryGetValue(key, out f)) return f;
            f = new Font(FontFamilyName, pt, bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Point);
            FontCache[key] = f;
            return f;
        }

        public static GraphicsPath RoundedPath(RectangleF r, float radius)
        {
            GraphicsPath p = new GraphicsPath();
            if (r.Width <= 0f || r.Height <= 0f) return p;
            float d = radius * 2f;
            if (d <= 0.5f)
            {
                p.AddRectangle(r);
                return p;
            }
            if (d > r.Width) d = r.Width;
            if (d > r.Height) d = r.Height;
            p.AddArc(r.X, r.Y, d, d, 180f, 90f);
            p.AddArc(r.Right - d, r.Y, d, d, 270f, 90f);
            p.AddArc(r.Right - d, r.Bottom - d, d, d, 0f, 90f);
            p.AddArc(r.X, r.Bottom - d, d, d, 90f, 90f);
            p.CloseFigure();
            return p;
        }

        public static Label MakeLabel(string text, int x, int y, int w, int h, float pt, Color color, bool bold, Color back)
        {
            Label l = new Label();
            l.AutoSize = false;
            l.Location = new Point(S(x), S(y));
            l.Size = new Size(S(w), S(h));
            l.Text = text;
            l.Font = MakeFont(pt, bold);
            l.ForeColor = color;
            l.BackColor = back;
            l.TextAlign = ContentAlignment.MiddleLeft;
            l.UseMnemonic = false;
            l.AutoEllipsis = true;
            l.Margin = new Padding(0);
            l.Padding = new Padding(0);
            return l;
        }
    }

    internal sealed class CardPanel : Panel
    {
        public CardPanel()
        {
            BackColor = Ui.Card;
            DoubleBuffered = true;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            e.Graphics.Clear(Parent != null ? Parent.BackColor : Ui.Bg);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            float inset = Ui.SF(1f);
            RectangleF r = new RectangleF(inset / 2f, inset / 2f, Width - inset, Height - inset);
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = Ui.RoundedPath(r, Ui.S(12)))
            {
                using (SolidBrush b = new SolidBrush(Ui.Card)) g.FillPath(b, p);
                using (Pen pen = new Pen(Ui.Border, inset)) g.DrawPath(pen, p);
            }
        }
    }

    internal sealed class ToggleSwitch : Control
    {
        private bool _checked;
        private bool _hover;

        public event EventHandler CheckedChanged;

        public ToggleSwitch(Color parentBack)
        {
            BackColor = parentBack;
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        public bool Checked
        {
            get { return _checked; }
            set
            {
                if (_checked != value)
                {
                    _checked = value;
                    Invalidate();
                }
            }
        }

        protected override void OnEnabledChanged(EventArgs e)
        {
            base.OnEnabledChanged(e);
            Invalidate();
        }

        protected override void OnMouseEnter(EventArgs e)
        {
            _hover = true;
            Invalidate();
            base.OnMouseEnter(e);
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            _hover = false;
            Invalidate();
            base.OnMouseLeave(e);
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (e.Button == MouseButtons.Left && Enabled && ClientRectangle.Contains(e.Location))
            {
                _checked = !_checked;
                Invalidate();
                EventHandler h = CheckedChanged;
                if (h != null) h(this, EventArgs.Empty);
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) && Enabled)
            {
                e.Handled = true;
                _checked = !_checked;
                Invalidate();
                EventHandler h = CheckedChanged;
                if (h != null) h(this, EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(BackColor);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            float w = Width;
            float h = Height;
            if (w <= 2f || h <= 2f) return;
            float r = h / 2f;
            Color track;
            if (!Enabled) track = _checked ? Color.FromArgb(112, 48, 58) : Color.FromArgb(52, 52, 60);
            else if (_checked) track = _hover ? Color.FromArgb(255, 34, 72) : Ui.Accent;
            else track = _hover ? Color.FromArgb(88, 88, 100) : Color.FromArgb(72, 72, 84);
            using (GraphicsPath p = Ui.RoundedPath(new RectangleF(0f, 0f, w - 0.5f, h - 0.5f), r))
            using (SolidBrush b = new SolidBrush(track))
            {
                g.FillPath(b, p);
            }
            float pad = Math.Max(2f, Ui.SF(2f));
            float d = h - pad * 2f;
            float x = _checked ? (w - pad - d) : pad;
            using (SolidBrush kb = new SolidBrush(Enabled ? Color.White : Color.FromArgb(190, 190, 196)))
            {
                g.FillEllipse(kb, x, pad, d, d);
            }
        }
    }

    internal sealed class ModernButton : Control
    {
        public enum ButtonKind
        {
            Normal,
            Subtle,
            Accent,
            Danger,
            Segment
        }

        private readonly ButtonKind _kind;
        private bool _hover;
        private bool _pressed;
        private bool _selected;

        public ModernButton(string text, ButtonKind kind, Color parentBack)
        {
            _kind = kind;
            Text = text;
            BackColor = parentBack;
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
        }

        public bool Selected
        {
            get { return _selected; }
            set
            {
                if (_selected != value)
                {
                    _selected = value;
                    Invalidate();
                }
            }
        }

        protected override void OnEnabledChanged(EventArgs e)
        {
            base.OnEnabledChanged(e);
            Invalidate();
        }

        protected override void OnMouseEnter(EventArgs e)
        {
            _hover = true;
            Invalidate();
            base.OnMouseEnter(e);
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            _hover = false;
            _pressed = false;
            Invalidate();
            base.OnMouseLeave(e);
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button == MouseButtons.Left && Enabled)
            {
                _pressed = true;
                Invalidate();
            }
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (_pressed)
            {
                _pressed = false;
                Invalidate();
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Enter || e.KeyCode == Keys.Space) && Enabled)
            {
                e.Handled = true;
                OnClick(EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        private void ResolveColors(out Color fill, out Color border, out Color text)
        {
            bool act = _hover || _pressed;
            if (!Enabled)
            {
                fill = Color.FromArgb(40, 40, 46);
                border = Color.FromArgb(58, 58, 66);
                text = Color.FromArgb(110, 110, 120);
                return;
            }
            switch (_kind)
            {
                case ButtonKind.Subtle:
                    fill = act ? Color.FromArgb(46, 46, 54) : BackColor;
                    border = Color.FromArgb(0, 0, 0, 0);
                    text = act ? Ui.TextMain : Ui.TextSub;
                    break;
                case ButtonKind.Accent:
                    fill = _pressed ? Color.FromArgb(198, 0, 34) : (_hover ? Color.FromArgb(255, 34, 72) : Ui.Accent);
                    border = Color.FromArgb(255, 90, 112);
                    text = Color.White;
                    break;
                case ButtonKind.Danger:
                    fill = act ? Color.FromArgb(86, 34, 42) : Color.FromArgb(58, 26, 32);
                    border = Color.FromArgb(150, 48, 62);
                    text = Color.FromArgb(255, 150, 162);
                    break;
                case ButtonKind.Segment:
                    if (_selected)
                    {
                        fill = act ? Color.FromArgb(98, 28, 38) : Color.FromArgb(72, 22, 30);
                        border = Ui.Accent;
                        text = Color.White;
                    }
                    else
                    {
                        fill = act ? Color.FromArgb(58, 58, 68) : Color.FromArgb(46, 46, 54);
                        border = Color.FromArgb(72, 72, 82);
                        text = Ui.TextMain;
                    }
                    break;
                default:
                    fill = _pressed ? Color.FromArgb(38, 38, 46) : (_hover ? Color.FromArgb(62, 62, 74) : Color.FromArgb(48, 48, 58));
                    border = Color.FromArgb(76, 76, 88);
                    text = Ui.TextMain;
                    break;
            }
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(BackColor);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            if (Width <= 2 || Height <= 2) return;
            Color fill, border, text;
            ResolveColors(out fill, out border, out text);
            RectangleF r = new RectangleF(0.5f, 0.5f, Width - 1.5f, Height - 1.5f);
            using (GraphicsPath p = Ui.RoundedPath(r, Ui.S(8)))
            {
                using (SolidBrush b = new SolidBrush(fill)) g.FillPath(b, p);
                if (border.A > 0)
                {
                    using (Pen pen = new Pen(border, Ui.SF(1f))) g.DrawPath(pen, p);
                }
            }
            TextRenderer.DrawText(g, Text, Font, ClientRectangle, text,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter |
                TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine);
        }
    }

    internal sealed class ModernSlider : Control
    {
        private int _min = 0;
        private int _max = 100;
        private int _step = 1;
        private int _value = 0;
        private bool _dragging;

        public event EventHandler ValueChanged;

        public ModernSlider(Color parentBack)
        {
            BackColor = parentBack;
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
        }

        public int Minimum
        {
            get { return _min; }
            set
            {
                _min = value;
                if (_max < _min) _max = _min;
                SetValueSilent(_value);
                Invalidate();
            }
        }

        public int Maximum
        {
            get { return _max; }
            set
            {
                _max = value;
                if (_min > _max) _min = _max;
                SetValueSilent(_value);
                Invalidate();
            }
        }

        public int Step
        {
            get { return _step; }
            set { _step = value > 0 ? value : 1; }
        }

        public int Value
        {
            get { return _value; }
            set { SetValueInternal(value, false); }
        }

        public bool Dragging
        {
            get { return _dragging; }
        }

        public void SetValueSilent(int value)
        {
            SetValueInternal(value, false);
        }

        private void SetValueInternal(int v, bool raise)
        {
            if (v < _min) v = _min;
            if (v > _max) v = _max;
            int step = _step > 0 ? _step : 1;
            if (step > 1)
            {
                v = _min + (int)Math.Round((v - _min) / (double)step) * step;
                if (v < _min) v = _min;
                if (v > _max) v = _max;
            }
            if (v == _value) return;
            _value = v;
            Invalidate();
            if (raise)
            {
                EventHandler h = ValueChanged;
                if (h != null) h(this, EventArgs.Empty);
            }
        }

        private void UpdateFromX(int x, bool raise)
        {
            int pad = Ui.S(8);
            int avail = Width - pad * 2;
            if (avail <= 0) return;
            float ratio = (float)(x - pad) / (float)avail;
            if (ratio < 0f) ratio = 0f;
            if (ratio > 1f) ratio = 1f;
            int raw = _min + (int)Math.Round(ratio * (_max - _min));
            SetValueInternal(raw, raise);
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button == MouseButtons.Left && Enabled)
            {
                _dragging = true;
                Capture = true;
                Focus();
                UpdateFromX(e.X, true);
                Invalidate();
            }
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            if (_dragging) UpdateFromX(e.X, true);
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (_dragging)
            {
                _dragging = false;
                Capture = false;
                Invalidate();
            }
        }

        protected override void OnMouseWheel(MouseEventArgs e)
        {
            base.OnMouseWheel(e);
            if (!Enabled) return;
            int step = _step > 0 ? _step : 1;
            int dir = e.Delta > 0 ? 1 : -1;
            SetValueInternal(_value + dir * step, true);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (Enabled)
            {
                int step = _step > 0 ? _step : 1;
                if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Down)
                {
                    e.Handled = true;
                    SetValueInternal(_value - step, true);
                    return;
                }
                if (e.KeyCode == Keys.Right || e.KeyCode == Keys.Up)
                {
                    e.Handled = true;
                    SetValueInternal(_value + step, true);
                    return;
                }
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(BackColor);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            int pad = Ui.S(8);
            int cy = Height / 2;
            int trackH = Math.Max(Ui.S(4), 4);
            int trackX = pad;
            int trackW = Width - pad * 2;
            if (trackW <= 4) return;

            using (GraphicsPath bgp = Ui.RoundedPath(new RectangleF(trackX, cy - trackH / 2f, trackW, trackH), trackH / 2f))
            using (SolidBrush bb = new SolidBrush(Color.FromArgb(62, 62, 70)))
            {
                g.FillPath(bb, bgp);
            }

            float ratio = _max > _min ? (float)(_value - _min) / (float)(_max - _min) : 0f;
            if (ratio < 0f) ratio = 0f;
            if (ratio > 1f) ratio = 1f;
            int fillW = (int)Math.Round(trackW * ratio);
            if (fillW > 0)
            {
                int wDraw = Math.Max(fillW, trackH);
                if (wDraw > trackW) wDraw = trackW;
                using (GraphicsPath fgp = Ui.RoundedPath(new RectangleF(trackX, cy - trackH / 2f, wDraw, trackH), trackH / 2f))
                using (SolidBrush fb = new SolidBrush(Enabled ? Ui.Accent : Color.FromArgb(96, 96, 104)))
                {
                    g.FillPath(fb, fgp);
                }
            }

            int thumbR = Ui.S(7);
            float tx = trackX + trackW * ratio;
            using (SolidBrush shadow = new SolidBrush(Color.FromArgb(20, 20, 23)))
            {
                g.FillEllipse(shadow, tx - thumbR - Ui.S(2), cy - thumbR - Ui.S(2), (thumbR + Ui.S(2)) * 2, (thumbR + Ui.S(2)) * 2);
            }
            using (SolidBrush tb = new SolidBrush(Enabled ? Color.White : Color.FromArgb(150, 150, 160)))
            {
                g.FillEllipse(tb, tx - thumbR, cy - thumbR, thumbR * 2, thumbR * 2);
            }
            if (Enabled)
            {
                using (Pen ring = new Pen(Ui.Accent, Ui.SF(2f)))
                {
                    g.DrawEllipse(ring, tx - thumbR + Ui.S(2), cy - thumbR + Ui.S(2), thumbR * 2 - Ui.S(4), thumbR * 2 - Ui.S(4));
                }
            }
        }
    }

    internal sealed class DarkColorTable : ProfessionalColorTable
    {
        public override Color ToolStripDropDownBackground { get { return Ui.Card; } }
        public override Color MenuBorder { get { return Ui.Border; } }
        public override Color MenuItemBorder { get { return Color.FromArgb(76, 76, 88); } }
        public override Color MenuItemSelected { get { return Color.FromArgb(54, 54, 64); } }
        public override Color MenuItemSelectedGradientBegin { get { return Color.FromArgb(54, 54, 64); } }
        public override Color MenuItemSelectedGradientEnd { get { return Color.FromArgb(54, 54, 64); } }
        public override Color MenuItemPressedGradientBegin { get { return Ui.Card; } }
        public override Color MenuItemPressedGradientEnd { get { return Ui.Card; } }
        public override Color ImageMarginGradientBegin { get { return Ui.Card; } }
        public override Color ImageMarginGradientMiddle { get { return Ui.Card; } }
        public override Color ImageMarginGradientEnd { get { return Ui.Card; } }
        public override Color SeparatorDark { get { return Ui.Border; } }
        public override Color SeparatorLight { get { return Ui.Border; } }
        public override Color ToolStripBorder { get { return Ui.Border; } }
        public override Color CheckBackground { get { return Color.FromArgb(72, 26, 34); } }
        public override Color CheckPressedBackground { get { return Color.FromArgb(90, 32, 42); } }
        public override Color CheckSelectedBackground { get { return Color.FromArgb(90, 32, 42); } }
    }

    internal sealed class DarkMenuRenderer : ToolStripProfessionalRenderer
    {
        public DarkMenuRenderer()
            : base(new DarkColorTable())
        {
            RoundedEdges = false;
        }

        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            if (!e.Item.Enabled) e.TextColor = Color.FromArgb(112, 112, 122);
            else if (e.Item.Selected) e.TextColor = Color.White;
            else e.TextColor = Ui.TextMain;
            base.OnRenderItemText(e);
        }

        protected override void OnRenderArrow(ToolStripArrowRenderEventArgs e)
        {
            e.ArrowColor = e.Item != null && e.Item.Enabled ? Ui.TextSub : Color.FromArgb(105, 105, 115);
            base.OnRenderArrow(e);
        }
    }

    // =========================================================================
    // Hardware / system services
    // =========================================================================

    internal static class PogoState
    {
        private const string StateKey = @"SYSTEM\CurrentControlSet\Services\CaihongPogo\State";

        public static bool Read(out bool attached, out int seq, out int keyboardBattery, out bool fromRegistry)
        {
            attached = false;
            seq = 0;
            keyboardBattery = -1;
            fromRegistry = false;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(StateKey, false))
                {
                    if (k != null)
                    {
                        object v = k.GetValue("PogoAttached");
                        if (v != null)
                        {
                            attached = Utils.RegToInt(v, 0) != 0;
                            seq = Utils.RegToInt(k.GetValue("AttachSeq"), 0);
                            keyboardBattery = Utils.RegToInt(k.GetValue("KeyboardBattery"), -1);
                            fromRegistry = true;
                            return true;
                        }
                    }
                }
            }
            catch { }
            try { attached = RawInput.HasPogoKeyboard(); } catch { attached = false; }
            return true;
        }
    }

    internal sealed class PogoStateSnapshot
    {
        public bool Available = false;
        public int PogoAttached = 0;
        public int SlateMode = 0;
        public int HallClosed = 0;
        public int AttachSeq = 0;
        public int KeyboardBattery = -1;
        public string KeyboardMac = "";
        public int HostMacSynced = 0;
    }

    internal static class PogoRegistry
    {
        private const string ParametersKey = @"SYSTEM\CurrentControlSet\Services\CaihongPogo\Parameters";
        private const string StateKey = @"SYSTEM\CurrentControlSet\Services\CaihongPogo\State";

        public static bool WriteHostBtMac(string macText, byte[] msbFirst, out string error)
        {
            error = null;
            if (string.IsNullOrEmpty(macText) || msbFirst == null || msbFirst.Length != 6)
            {
                error = "invalid host BT MAC";
                return false;
            }
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open CaihongPogo Parameters key";
                        return false;
                    }
                    k.SetValue("HostBtMac", macText, RegistryValueKind.String);
                    k.SetValue("HostBtMacBin", msbFirst, RegistryValueKind.Binary);
                }
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static string ReadHostBtMac()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return null;
                    object v = k.GetValue("HostBtMac");
                    if (v == null) return null;
                    return Convert.ToString(v, CultureInfo.InvariantCulture).Trim();
                }
            }
            catch { return null; }
        }

        public static byte[] ReadHostBtMacBin()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return null;
                    return k.GetValue("HostBtMacBin") as byte[];
                }
            }
            catch { return null; }
        }

        public static void ReadState(out string keyboardMac, out bool hostMacSynced)
        {
            keyboardMac = "";
            hostMacSynced = false;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(StateKey, false))
                {
                    if (k == null) return;
                    object km = k.GetValue("KeyboardMac");
                    if (km != null) keyboardMac = Convert.ToString(km, CultureInfo.InvariantCulture).Trim();
                    object hs = k.GetValue("HostMacSynced");
                    if (hs != null) hostMacSynced = Utils.RegToInt(hs, 0) != 0;
                }
            }
            catch { }
        }

        public static PogoStateSnapshot ReadFullState()
        {
            PogoStateSnapshot s = new PogoStateSnapshot();
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(StateKey, false))
                {
                    if (k == null) return s;
                    s.Available = true;
                    s.PogoAttached = Utils.RegToInt(k.GetValue("PogoAttached"), 0);
                    s.SlateMode = Utils.RegToInt(k.GetValue("SlateMode"), 0);
                    s.HallClosed = Utils.RegToInt(k.GetValue("HallClosed"), 0);
                    s.AttachSeq = Utils.RegToInt(k.GetValue("AttachSeq"), 0);
                    object kb = k.GetValue("KeyboardBattery");
                    if (kb != null) s.KeyboardBattery = Utils.RegToInt(kb, -1);
                    object km = k.GetValue("KeyboardMac");
                    if (km != null) s.KeyboardMac = Convert.ToString(km, CultureInfo.InvariantCulture).Trim();
                    s.HostMacSynced = Utils.RegToInt(k.GetValue("HostMacSynced"), 0);
                }
            }
            catch { }
            return s;
        }
    }

    internal static class RawInput
    {
        private const uint RIM_TYPEKEYBOARD = 1u;
        private const uint RIDI_DEVICENAME = 0x20000007u;

        private static DateTime s_lastCheck = DateTime.MinValue;
        private static bool s_lastResult = false;

        public static bool HasPogoKeyboard()
        {
            if ((DateTime.UtcNow - s_lastCheck).TotalMilliseconds < 900.0) return s_lastResult;
            bool found = false;
            try
            {
                uint count = 0;
                uint size = (uint)Marshal.SizeOf(typeof(RAWINPUTDEVICELIST));
                uint res = Native.GetRawInputDeviceList(IntPtr.Zero, ref count, size);
                if (res != 0xFFFFFFFFu && count > 0 && count < 4096)
                {
                    int elem = Marshal.SizeOf(typeof(RAWINPUTDEVICELIST));
                    IntPtr buf = Marshal.AllocHGlobal((int)(count * (uint)elem));
                    try
                    {
                        uint got = Native.GetRawInputDeviceList(buf, ref count, size);
                        if (got != 0xFFFFFFFFu)
                        {
                            for (int i = 0; i < (int)got; i++)
                            {
                                IntPtr p = new IntPtr(buf.ToInt64() + (long)i * elem);
                                RAWINPUTDEVICELIST dev = (RAWINPUTDEVICELIST)Marshal.PtrToStructure(p, typeof(RAWINPUTDEVICELIST));
                                if (dev.dwType != RIM_TYPEKEYBOARD) continue;
                                string name = GetDeviceName(dev.hDevice);
                                if (string.IsNullOrEmpty(name)) continue;
                                string lower = name.ToLowerInvariant();
                                if (lower.Contains("pogo") || lower.Contains("caihong") ||
                                    lower.Contains("tinno") || lower.Contains("opd2404"))
                                {
                                    found = true;
                                    break;
                                }
                            }
                        }
                    }
                    finally
                    {
                        Marshal.FreeHGlobal(buf);
                    }
                }
            }
            catch { }
            s_lastResult = found;
            s_lastCheck = DateTime.UtcNow;
            return found;
        }

        private static string GetDeviceName(IntPtr hDevice)
        {
            try
            {
                uint chars = 1024;
                int bytes = 1024 * 2 + 2;
                IntPtr buf = Marshal.AllocHGlobal(bytes);
                try
                {
                    uint n = Native.GetRawInputDeviceInfoW(hDevice, RIDI_DEVICENAME, buf, ref chars);
                    if (n == 0u || n == 0xFFFFFFFFu) return null;
                    return Marshal.PtrToStringUni(buf);
                }
                finally
                {
                    Marshal.FreeHGlobal(buf);
                }
            }
            catch { return null; }
        }
    }

    internal sealed class BtKeyboard
    {
        public BLUETOOTH_DEVICE_INFO Info;
        public string Name;
        public bool Connected;
        public bool Remembered;
        public bool Authenticated;
    }

    internal static class Bluetooth
    {
        private static readonly Guid HidServiceGuid = new Guid("00001124-0000-1000-8000-00805f9b34fb");
        private const uint BLUETOOTH_SERVICE_ENABLE = 0x00000001u;

        public static List<BtKeyboard> FindPairedKeyboards(string extraName)
        {
            List<BtKeyboard> result = new List<BtKeyboard>();
            IntPtr hFind = IntPtr.Zero;
            uint infoSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_DEVICE_INFO));
            try
            {
                BLUETOOTH_DEVICE_SEARCH_PARAMS sp = new BLUETOOTH_DEVICE_SEARCH_PARAMS();
                sp.dwSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_DEVICE_SEARCH_PARAMS));
                sp.fReturnAuthenticated = 1;
                sp.fReturnRemembered = 1;
                sp.fReturnUnknown = 0;
                sp.fReturnConnected = 1;
                sp.fIssueInquiry = 0;
                sp.timeoutMultiplier = 0;
                sp.hRadio = IntPtr.Zero;

                BLUETOOTH_DEVICE_INFO di = new BLUETOOTH_DEVICE_INFO();
                di.dwSize = infoSize;
                hFind = Native.BluetoothFindFirstDevice(ref sp, ref di);
                if (hFind == IntPtr.Zero) return result;

                int guard = 0;
                while (guard++ < 256)
                {
                    if (IsKeyboardCandidate(ref di, extraName))
                    {
                        BtKeyboard k = new BtKeyboard();
                        k.Info = di;
                        k.Name = di.szName != null ? di.szName.Trim() : "";
                        k.Connected = di.fConnected != 0;
                        k.Remembered = di.fRemembered != 0;
                        k.Authenticated = di.fAuthenticated != 0;
                        result.Add(k);
                    }
                    BLUETOOTH_DEVICE_INFO next = new BLUETOOTH_DEVICE_INFO();
                    next.dwSize = infoSize;
                    if (!Native.BluetoothFindNextDevice(hFind, ref next)) break;
                    di = next;
                    if (di.dwSize == 0u) di.dwSize = infoSize;
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("Bluetooth enumerate error: " + ex.Message);
            }
            finally
            {
                if (hFind != IntPtr.Zero)
                {
                    try { Native.BluetoothFindDeviceClose(hFind); } catch { }
                }
            }
            result.Sort(delegate(BtKeyboard a, BtKeyboard b)
            {
                if (a.Connected != b.Connected) return a.Connected ? -1 : 1;
                return string.Compare(a.Name, b.Name, StringComparison.OrdinalIgnoreCase);
            });
            return result;
        }

        public static uint ConnectHidService(BtKeyboard kb)
        {
            if (kb == null) return 0xFFFFFFFFu;
            IntPtr findRadio = IntPtr.Zero;
            IntPtr hRadio = IntPtr.Zero;
            try
            {
                try
                {
                    BLUETOOTH_FIND_RADIO_PARAMS frp = new BLUETOOTH_FIND_RADIO_PARAMS();
                    frp.dwSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_FIND_RADIO_PARAMS));
                    findRadio = Native.BluetoothFindFirstRadio(ref frp, out hRadio);
                }
                catch
                {
                    findRadio = IntPtr.Zero;
                    hRadio = IntPtr.Zero;
                }
                uint infoSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_DEVICE_INFO));
                BLUETOOTH_DEVICE_INFO di = kb.Info;
                di.dwSize = infoSize;
                Guid hid = HidServiceGuid;
                uint rc = Native.BluetoothSetServiceState(hRadio, ref di, ref hid, BLUETOOTH_SERVICE_ENABLE);
                if (rc != 0u && hRadio != IntPtr.Zero)
                {
                    di = kb.Info;
                    di.dwSize = infoSize;
                    rc = Native.BluetoothSetServiceState(IntPtr.Zero, ref di, ref hid, BLUETOOTH_SERVICE_ENABLE);
                }
                return rc;
            }
            catch (Exception ex)
            {
                AppLog.Write("BluetoothSetServiceState error: " + ex.Message);
                return 0xFFFFFFFFu;
            }
            finally
            {
                if (hRadio != IntPtr.Zero) { try { Native.CloseHandle(hRadio); } catch { } }
                if (findRadio != IntPtr.Zero) { try { Native.BluetoothFindRadioClose(findRadio); } catch { } }
            }
        }

        public static bool TryGetLocalRadioMac(out string macText, out byte[] msbFirst)
        {
            macText = null;
            msbFirst = null;
            IntPtr findRadio = IntPtr.Zero;
            IntPtr hRadio = IntPtr.Zero;
            try
            {
                BLUETOOTH_FIND_RADIO_PARAMS frp = new BLUETOOTH_FIND_RADIO_PARAMS();
                frp.dwSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_FIND_RADIO_PARAMS));
                findRadio = Native.BluetoothFindFirstRadio(ref frp, out hRadio);
                if (findRadio == IntPtr.Zero || hRadio == IntPtr.Zero) return false;

                BLUETOOTH_RADIO_INFO ri = new BLUETOOTH_RADIO_INFO();
                ri.dwSize = (uint)Marshal.SizeOf(typeof(BLUETOOTH_RADIO_INFO));
                uint rc = Native.BluetoothGetRadioInfo(hRadio, ref ri);
                if (rc != 0u)
                {
                    AppLog.Write("BluetoothGetRadioInfo failed rc=0x" + rc.ToString("X8", CultureInfo.InvariantCulture));
                    return false;
                }
                ulong a = ri.ullAddress;
                if (a == 0UL) return false;
                byte[] msb = new byte[6];
                msb[0] = (byte)((a >> 40) & 0xFFUL);
                msb[1] = (byte)((a >> 32) & 0xFFUL);
                msb[2] = (byte)((a >> 24) & 0xFFUL);
                msb[3] = (byte)((a >> 16) & 0xFFUL);
                msb[4] = (byte)((a >> 8) & 0xFFUL);
                msb[5] = (byte)(a & 0xFFUL);
                macText = string.Format(CultureInfo.InvariantCulture, "{0:X2}:{1:X2}:{2:X2}:{3:X2}:{4:X2}:{5:X2}",
                    msb[0], msb[1], msb[2], msb[3], msb[4], msb[5]);
                msbFirst = msb;
                return true;
            }
            catch (Exception ex)
            {
                AppLog.Write("TryGetLocalRadioMac error: " + ex.Message);
                return false;
            }
            finally
            {
                if (hRadio != IntPtr.Zero) { try { Native.CloseHandle(hRadio); } catch { } }
                if (findRadio != IntPtr.Zero) { try { Native.BluetoothFindRadioClose(findRadio); } catch { } }
            }
        }

        private static bool IsKeyboardCandidate(ref BLUETOOTH_DEVICE_INFO di, string extraName)
        {
            string name = di.szName;
            if (string.IsNullOrEmpty(name)) return false;
            name = name.Trim();
            if (name.Length == 0) return false;

            uint cod = di.ulClassOfDevice;
            uint major = (cod >> 8) & 0x1Fu;
            if (major == 0x02u || major == 0x04u || major == 0x07u) return false; // phone / audio / wearable

            string[] exclude = { "buds", "free", "bass", "watch", "band", "phone", "\u8033\u673a", "\u624b\u673a" };
            for (int i = 0; i < exclude.Length; i++)
            {
                if (name.IndexOf(exclude[i], StringComparison.OrdinalIgnoreCase) >= 0) return false;
            }

            bool codKeyboard = (major == 0x05u) && ((cod & 0x00000040u) != 0u);
            bool explicitKeyboard =
                name.IndexOf("keyboard", StringComparison.OrdinalIgnoreCase) >= 0 ||
                name.IndexOf("Smart Keyboard", StringComparison.OrdinalIgnoreCase) >= 0 ||
                name.IndexOf("\u952e\u76d8", StringComparison.Ordinal) >= 0;
            if (explicitKeyboard) return true;

            if (!string.IsNullOrEmpty(extraName))
            {
                string t = extraName.Trim();
                if (t.Length > 0 && name.IndexOf(t, StringComparison.OrdinalIgnoreCase) >= 0) return true;
            }

            bool vendorMatch =
                name.IndexOf("OnePlus", StringComparison.OrdinalIgnoreCase) >= 0 ||
                name.IndexOf("OPPO", StringComparison.OrdinalIgnoreCase) >= 0 ||
                name.IndexOf("Pad", StringComparison.OrdinalIgnoreCase) >= 0;
            if (vendorMatch && (codKeyboard || major == 0x05u || cod == 0u)) return true;
            return false;
        }
    }

    internal static class DisplayManager
    {
        public static DEVMODEW NewDevMode()
        {
            DEVMODEW dm = new DEVMODEW();
            dm.dmSize = (short)Marshal.SizeOf(typeof(DEVMODEW));
            return dm;
        }

        public static bool TryGetCurrent(out DEVMODEW dm)
        {
            dm = NewDevMode();
            try { return Native.EnumDisplaySettingsW(null, Native.ENUM_CURRENT_SETTINGS, ref dm); }
            catch { return false; }
        }

        public static bool TryGetOrientation(out int orientation)
        {
            orientation = 0;
            DEVMODEW dm;
            if (!TryGetCurrent(out dm)) return false;
            orientation = dm.dmDisplayOrientation;
            return true;
        }

        public static List<int> EnumSupportedHz(int w, int h, int bpp)
        {
            List<int> list = new List<int>();
            try
            {
                for (int i = 0; i < 512; i++)
                {
                    DEVMODEW dm = NewDevMode();
                    if (!Native.EnumDisplaySettingsW(null, i, ref dm)) break;
                    if (dm.dmPelsWidth == w && dm.dmPelsHeight == h && dm.dmBitsPerPel == bpp && dm.dmDisplayFrequency > 0)
                    {
                        if (!list.Contains(dm.dmDisplayFrequency)) list.Add(dm.dmDisplayFrequency);
                    }
                }
            }
            catch { }
            list.Sort();
            return list;
        }

        public static bool SetRefreshRate(int hz, out string error)
        {
            error = null;
            try
            {
                DEVMODEW cur;
                if (!TryGetCurrent(out cur))
                {
                    error = "\u65e0\u6cd5\u8bfb\u53d6\u5f53\u524d\u663e\u793a\u6a21\u5f0f";
                    return false;
                }
                if (cur.dmDisplayFrequency == hz) return true;

                DEVMODEW target = cur;
                target.dmDisplayFrequency = hz;
                target.dmFields = (int)(Native.DM_BITSPERPEL | Native.DM_PELSWIDTH | Native.DM_PELSHEIGHT | Native.DM_DISPLAYFREQUENCY);

                int test = Native.ChangeDisplaySettingsExW(null, ref target, IntPtr.Zero, Native.CDS_TEST, IntPtr.Zero);
                if (test != 0)
                {
                    bool found = false;
                    for (int i = 0; i < 512; i++)
                    {
                        DEVMODEW dm = NewDevMode();
                        if (!Native.EnumDisplaySettingsW(null, i, ref dm)) break;
                        if (dm.dmPelsWidth == cur.dmPelsWidth && dm.dmPelsHeight == cur.dmPelsHeight &&
                            dm.dmBitsPerPel == cur.dmBitsPerPel && dm.dmDisplayFrequency == hz)
                        {
                            target = dm;
                            target.dmFields = (int)(Native.DM_BITSPERPEL | Native.DM_PELSWIDTH | Native.DM_PELSHEIGHT | Native.DM_DISPLAYFREQUENCY);
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        error = "\u663e\u793a\u9a71\u52a8\u4e0d\u652f\u6301 " + hz + " Hz";
                        return false;
                    }
                    test = Native.ChangeDisplaySettingsExW(null, ref target, IntPtr.Zero, Native.CDS_TEST, IntPtr.Zero);
                    if (test != 0)
                    {
                        error = "\u6a21\u5f0f\u6d4b\u8bd5\u5931\u8d25 (" + test + ")";
                        return false;
                    }
                }

                int rc = Native.ChangeDisplaySettingsExW(null, ref target, IntPtr.Zero, Native.CDS_UPDATEREGISTRY, IntPtr.Zero);
                if (rc == 0) return true;
                rc = Native.ChangeDisplaySettingsExW(null, ref target, IntPtr.Zero, 0u, IntPtr.Zero);
                if (rc == 0) return true;
                error = "\u5207\u6362\u5237\u65b0\u7387\u5931\u8d25\uff08\u4ee3\u7801 " + rc + "\uff09";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }
    }

    internal static class GammaManager
    {
        private static readonly object Sync = new object();
        // v3.3.0.0 SE: continuous hardware DSPP gamma 3500K..7500K + colour presets
        public const int MinKelvin = 3500;
        public const int MaxKelvin = 7500;

        public static ushort[] BuildRamp(int kelvin)
        {
            return BuildRampEx(kelvin, 0);
        }

        public static ushort[] BuildRampEx(int kelvin, int contrastPct)
        {
            kelvin = Utils.ClampInt(kelvin, MinKelvin, MaxKelvin);
            contrastPct = Utils.ClampInt(contrastPct, -20, 20);
            ushort[] ramp = new ushort[768];
            if (kelvin == 6500 && contrastPct == 0)
            {
                for (int i = 0; i < 256; i++)
                {
                    ushort v = (ushort)(i * 257);
                    ramp[i] = v;
                    ramp[256 + i] = v;
                    ramp[512 + i] = v;
                }
                return ramp;
            }
            double rf, gf, bf;
            KelvinToScale(kelvin, out rf, out gf, out bf);
            double rRef, gRef, bRef;
            KelvinToScale(6500, out rRef, out gRef, out bRef);
            rf = Utils.Clamp01(rf / rRef);
            gf = Utils.Clamp01(gf / gRef);
            bf = Utils.Clamp01(bf / bRef);
            double contrast = 1.0 + (double)contrastPct / 100.0;
            for (int i = 0; i < 256; i++)
            {
                double v = (double)i / 255.0;
                ramp[i] = (ushort)Math.Round(ApplyContrast(v * rf, contrast) * 65535.0);
                ramp[256 + i] = (ushort)Math.Round(ApplyContrast(v * gf, contrast) * 65535.0);
                ramp[512 + i] = (ushort)Math.Round(ApplyContrast(v * bf, contrast) * 65535.0);
            }
            return ramp;
        }

        private static double ApplyContrast(double v, double contrast)
        {
            v = Utils.Clamp01(v);
            if (contrast <= 0.0001) return 0.0;
            return Utils.Clamp01(0.5 + (v - 0.5) * contrast);
        }

        private static void KelvinToScale(int kelvin, out double rf, out double gf, out double bf)
        {
            double t = (double)Utils.ClampInt(kelvin, 2000, 10000) / 100.0;
            double r;
            double g;
            double b;
            if (t <= 66.0)
            {
                r = 255.0;
                g = 99.4708025861 * Math.Log(t) - 161.1195681661;
                if (t <= 19.0) b = 0.0;
                else b = 138.5177312231 * Math.Log(t - 10.0) - 305.0447927307;
            }
            else
            {
                r = 329.698727446 * Math.Pow(t - 60.0, -0.1332047592);
                g = 288.1221695283 * Math.Pow(t - 60.0, -0.0755148492);
                b = 255.0;
            }
            rf = Utils.Clamp01(r / 255.0);
            gf = Utils.Clamp01(g / 255.0);
            bf = Utils.Clamp01(b / 255.0);
        }

        public static bool ApplyKelvin(int kelvin, out string error)
        {
            return ApplyKelvinEx(kelvin, 0, out error);
        }

        public static bool ApplyKelvinEx(int kelvin, int contrastPct, out string error)
        {
            error = null;
            lock (Sync)
            {
                try
                {
                    ushort[] ramp = BuildRampEx(kelvin, contrastPct);
                    IntPtr hdc = Native.GetDC(IntPtr.Zero);
                    if (hdc == IntPtr.Zero)
                    {
                        error = "\u65e0\u6cd5\u83b7\u53d6\u663e\u793a DC";
                        return false;
                    }
                    try
                    {
                        bool ok = Native.SetDeviceGammaRamp(hdc, ramp);
                        if (!ok)
                        {
                            error = "SetDeviceGammaRamp \u88ab\u9a71\u52a8\u62d2\u7edd";
                            return false;
                        }
                        return true;
                    }
                    finally
                    {
                        Native.ReleaseDC(IntPtr.Zero, hdc);
                    }
                }
                catch (Exception ex)
                {
                    error = ex.Message;
                    return false;
                }
            }
        }
    }

    internal static class Brightness
    {
        private const uint GENERIC_READ_WRITE = 0xC0000000u;
        private const uint FILE_SHARE_RW = 0x00000003u;
        private const uint OPEN_EXISTING = 3u;
        private const uint IOCTL_CAIHONG_BACKLIGHT = 0x00292404u;
        private const uint CAIHONG_BL_IPC_MAGIC = 0x4341424Cu;
        private const uint CAIHONG_BL_CMD_GET = 1u;
        private const uint CAIHONG_BL_CMD_SET_PCT = 3u;

        public static bool TryGet(out int pct, out string source)
        {
            pct = -1;
            source = "\u4e0d\u53ef\u7528";
            // Prefer Windows WMI brightness first so Control Center, Quick Settings,
            // and Pogo keyboard OSD stay 100% synced on the unified CIE L* curve.
            int wmi = WmiGet();
            if (wmi >= 0)
            {
                pct = wmi;
                source = "Windows \u4eae\u5ea6 \u00b7 CIE L*";
                return true;
            }
            int hw = HardwareGet();
            if (hw >= 0)
            {
                pct = hw;
                source = "\u786c\u4ef6\u80cc\u5149 \u00b7 CaihongBacklight";
                return true;
            }
            return false;
        }

        public static bool Set(int pct, out string via, out string error)
        {
            via = null;
            error = null;
            pct = Utils.ClampInt(pct, 0, 100);
            if (WmiSet(pct))
            {
                via = "Windows \u4eae\u5ea6 \u00b7 CIE L*";
                return true;
            }
            if (HardwareSet(pct))
            {
                via = "\u786c\u4ef6\u80cc\u5149 \u00b7 CaihongBacklight";
                return true;
            }
            error = "\u65e0\u53ef\u7528\u4eae\u5ea6\u63a5\u53e3";
            return false;
        }

        private static int HardwareGet()
        {
            IntPtr h = Native.CreateFileW(@"\\.\CaihongBacklight", GENERIC_READ_WRITE, FILE_SHARE_RW, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == new IntPtr(-1) || h == IntPtr.Zero) return -1;
            try
            {
                CaihongBlReq r = new CaihongBlReq();
                r.Magic = CAIHONG_BL_IPC_MAGIC;
                r.Cmd = CAIHONG_BL_CMD_GET;
                int sz = Marshal.SizeOf(typeof(CaihongBlReq));
                uint ret;
                if (!Native.DeviceIoControl(h, IOCTL_CAIHONG_BACKLIGHT, ref r, sz, ref r, sz, out ret, IntPtr.Zero)) return -1;
                if (r.Status != 0) return -1;
                return Utils.ClampInt((int)r.Percent, 0, 100);
            }
            catch { return -1; }
            finally { Native.CloseHandle(h); }
        }

        private static bool HardwareSet(int pct)
        {
            IntPtr h = Native.CreateFileW(@"\\.\CaihongBacklight", GENERIC_READ_WRITE, FILE_SHARE_RW, IntPtr.Zero, OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == new IntPtr(-1) || h == IntPtr.Zero) return false;
            try
            {
                CaihongBlReq r = new CaihongBlReq();
                r.Magic = CAIHONG_BL_IPC_MAGIC;
                r.Cmd = CAIHONG_BL_CMD_SET_PCT;
                r.Value = Utils.ClampInt(pct, 0, 100);
                int sz = Marshal.SizeOf(typeof(CaihongBlReq));
                uint ret;
                if (!Native.DeviceIoControl(h, IOCTL_CAIHONG_BACKLIGHT, ref r, sz, ref r, sz, out ret, IntPtr.Zero)) return false;
                return r.Status == 0;
            }
            catch { return false; }
            finally { Native.CloseHandle(h); }
        }

        private static int WmiGet()
        {
            try
            {
                ManagementScope scope = new ManagementScope(@"root\WMI");
                scope.Connect();
                using (ManagementObjectSearcher searcher = new ManagementObjectSearcher(scope, new ObjectQuery("SELECT CurrentBrightness FROM WmiMonitorBrightness")))
                using (ManagementObjectCollection results = searcher.Get())
                {
                    foreach (ManagementObject mo in results)
                    {
                        using (mo)
                        {
                            object v = mo["CurrentBrightness"];
                            if (v != null) return Utils.ClampInt(Convert.ToInt32(v, CultureInfo.InvariantCulture), 0, 100);
                        }
                    }
                }
            }
            catch { }
            return -1;
        }

        private static bool WmiSet(int pct)
        {
            try
            {
                ManagementScope scope = new ManagementScope(@"root\WMI");
                scope.Connect();
                using (ManagementObjectSearcher searcher = new ManagementObjectSearcher(scope, new ObjectQuery("SELECT * FROM WmiMonitorBrightnessMethods")))
                using (ManagementObjectCollection results = searcher.Get())
                {
                    foreach (ManagementObject mo in results)
                    {
                        using (mo)
                        {
                            object[] args = new object[] { (uint)0, (byte)Utils.ClampInt(pct, 0, 100) };
                            mo.InvokeMethod("WmiSetBrightness", args);
                            return true;
                        }
                    }
                }
            }
            catch { }
            return false;
        }
    }

    internal static class BatteryReader
    {
        public static bool QueryWmi(out double chargeMw, out double dischargeMw)
        {
            chargeMw = 0.0;
            dischargeMw = 0.0;
            bool ok = false;
            try
            {
                ManagementScope scope = new ManagementScope(@"root\WMI");
                scope.Connect();
                using (ManagementObjectSearcher searcher = new ManagementObjectSearcher(scope, new ObjectQuery("SELECT * FROM BatteryStatus")))
                using (ManagementObjectCollection results = searcher.Get())
                {
                    foreach (ManagementObject mo in results)
                    {
                        using (mo)
                        {
                            ok = true;
                            chargeMw += WmiDouble(mo, "ChargeRate");
                            dischargeMw += WmiDouble(mo, "DischargeRate");
                        }
                    }
                }
            }
            catch { }
            if (chargeMw < 0.0) chargeMw = 0.0;
            if (dischargeMw < 0.0) dischargeMw = 0.0;
            return ok;
        }

        private static double WmiDouble(ManagementBaseObject mo, string prop)
        {
            try
            {
                object v = mo[prop];
                if (v == null) return 0.0;
                return Convert.ToDouble(v, CultureInfo.InvariantCulture);
            }
            catch { return 0.0; }
        }
    }

    // =========================================================================
    // QcomPower live fast-charge telemetry
    // HKLM\SYSTEM\CurrentControlSet\Services\QcomPower\State (optional; the
    // key may be absent on older QcomPower builds, callers degrade cleanly).
    // =========================================================================

    internal sealed class QcomPowerTelemetry
    {
        public bool Available = false;
        public uint UsbVoltMv = 0;
        public uint UsbCurrMa = 0;
        public uint UsbPowerMw = 0;
        public uint FastChargeMode = 0;
        public uint PowerMaxW = 0;
        public uint Sc8547Ready = 0;
        public uint BattVoltMv = 0;
        public int BattCurrMa = 0;
        public int BattPowerMw = 0;
        public int BattTempDeciC = 0;
        public uint PdRequestedMv = 0;
        public uint QcRequestedMv = 0;
        public uint ThermalSuspended = 0;
        public uint AppliedIclMa = 0;
        public uint TargetIclMa = 0;
        public uint AppliedFccMa = 0;
        public uint TargetFccMa = 0;
        public uint AppliedFvMv = 0;
        public uint LastSetRc = 0;
        public uint Seq = 0;
        // v3.2.0.0 SE: 80% battery health protection / bypass live state
        public uint ChargeLimitActive = 0;
        public uint ChargeLimitBypassOnce = 0;
        public uint ChargeLimitPct = 80;
    }

    internal static class QcomPowerState
    {
        private const string StateKey = @"SYSTEM\CurrentControlSet\Services\QcomPower\State";

        public static bool Read(out QcomPowerTelemetry t)
        {
            t = new QcomPowerTelemetry();
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(StateKey, false))
                {
                    if (k == null) return false;
                    object v = k.GetValue("UsbVoltMv");
                    if (v == null) return false;
                    t.UsbVoltMv = ReadU32(k, "UsbVoltMv");
                    t.UsbCurrMa = ReadU32(k, "UsbCurrMa");
                    t.UsbPowerMw = ReadU32(k, "UsbPowerMw");
                    t.FastChargeMode = ReadU32(k, "FastChargeMode");
                    t.PowerMaxW = ReadU32(k, "PowerMaxW");
                    t.Sc8547Ready = ReadU32(k, "Sc8547Ready");
                    t.BattVoltMv = ReadU32(k, "BattVoltMv");
                    t.BattCurrMa = ReadS32(k, "BattCurrMa");
                    t.BattPowerMw = ReadS32(k, "BattPowerMw");
                    t.BattTempDeciC = ReadS32(k, "BattTempDeciC");
                    t.PdRequestedMv = ReadU32(k, "PdRequestedMv");
                    t.QcRequestedMv = ReadU32(k, "QcRequestedMv");
                    t.ThermalSuspended = ReadU32(k, "ThermalSuspended");
                    t.AppliedIclMa = ReadU32(k, "AppliedIclMa");
                    t.TargetIclMa = ReadU32(k, "TargetIclMa");
                    t.AppliedFccMa = ReadU32(k, "AppliedFccMa");
                    t.TargetFccMa = ReadU32(k, "TargetFccMa");
                    t.AppliedFvMv = ReadU32(k, "AppliedFvMv");
                    t.LastSetRc = ReadU32(k, "LastSetRc");
                    t.Seq = ReadU32(k, "Seq");
                    t.ChargeLimitActive = ReadU32(k, "ChargeLimitActive");
                    t.ChargeLimitBypassOnce = ReadU32(k, "ChargeLimitBypassOnce");
                    t.ChargeLimitPct = ReadU32(k, "ChargeLimitPct");
                    if (t.UsbPowerMw == 0u && t.UsbVoltMv > 0u && t.UsbCurrMa > 0u)
                    {
                        ulong mw = ((ulong)t.UsbVoltMv * (ulong)t.UsbCurrMa + 500ul) / 1000ul;
                        if (mw > 0x7FFFFFFFul) mw = 0x7FFFFFFFul;
                        t.UsbPowerMw = (uint)mw;
                    }
                    t.Available = true;
                    return true;
                }
            }
            catch { return false; }
        }

        private static uint ReadU32(RegistryKey k, string name)
        {
            int raw = Utils.RegToInt(k.GetValue(name), 0);
            if (raw < 0) return 0u;
            return (uint)raw;
        }

        private static int ReadS32(RegistryKey k, string name)
        {
            return Utils.RegToInt(k.GetValue(name), 0);
        }

        public static string FastChargeModeLabel(uint mode)
        {
            if (mode == 2u) return "PD-9V";
            if (mode == 3u) return "QC-9V";
            if (mode == 1u) return "5V-HC";
            return "5V";
        }

        // v3.1.0.0 SE: canonical live USB power line, e.g.
        //   "9.0V \u00b7 2.8A \u00b7 25.2W (PD 9V)" or "4.6V \u00b7 2.0A \u00b7 9.4W"
        public static string FormatUsbPowerSummary(uint usbVoltMv, uint usbCurrMa, uint usbPowerMw, uint fastChargeMode)
        {
            double volts = usbVoltMv / 1000.0;
            double amps = usbCurrMa / 1000.0;
            double watts = usbPowerMw / 1000.0;
            string s = volts.ToString("0.0", CultureInfo.InvariantCulture) + "V \u00b7 "
                + amps.ToString("0.0", CultureInfo.InvariantCulture) + "A \u00b7 "
                + watts.ToString("0.0", CultureInfo.InvariantCulture) + "W";
            if (fastChargeMode >= 2u)
            {
                string tag = FastChargeModeLabel(fastChargeMode).Replace("-", " ");
                s += " (" + tag + ")";
            }
            return s;
        }
    }

    internal static class QcomPowerPolicy
    {
        private const string ParametersKey = @"SYSTEM\CurrentControlSet\Services\QcomPower\Parameters";
        private const string ValueName = "EnableFastCharge";
        public const int ModeConservative = 0;
        public const int ModeAuto = 1;
        public const int ModeBalanced = 2;

        public static int Read()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return ModeAuto;
                    object v = k.GetValue(ValueName);
                    if (v == null) return ModeAuto;
                    int raw = Utils.RegToInt(v, ModeAuto);
                    if (raw == ModeConservative || raw == ModeBalanced) return raw;
                    return ModeAuto;
                }
            }
            catch { return ModeAuto; }
        }

        public static bool Write(int mode, out string error)
        {
            error = null;
            if (mode != ModeAuto && mode != ModeBalanced && mode != ModeConservative) mode = ModeAuto;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open QcomPower Parameters key";
                        return false;
                    }
                    k.SetValue(ValueName, mode, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (UnauthorizedAccessException)
            {
                error = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static string PolicyLabel(int mode)
        {
            if (mode == ModeBalanced) return "\u5747\u8861 18W (9V/2A \u4e0a\u9650)";
            if (mode == ModeConservative) return "\u4fdd\u5b88 5V \u6162\u5145 (\u5173\u95ed\u5347\u538b)";
            return "\u81ea\u52a8\u5feb\u5145 (9V PD/QC \u00b7 \u63a8\u8350)";
        }

        public static string ShortLabel(int mode)
        {
            if (mode == ModeBalanced) return "\u5747\u8861 18W";
            if (mode == ModeConservative) return "\u4fdd\u5b88 5V \u6162\u5145";
            return "\u81ea\u52a8\u5feb\u5145";
        }
    }

    // =========================================================================
    // v3.2.0.0 SE: 80% Battery Health Protection / Bypass Charging
    // Registry contract with QcomPower (PM8550B system bypass power):
    //   HKLM\...\Services\QcomPower\Parameters
    //     ChargeLimitEnable      DWORD 0=off, 1=80% limit + bypass power
    //     ChargeLimitPercent     DWORD default 80, clamped 60..95
    //     ChargeLimitBypassOnce  DWORD 0=normal, 1=one-time charge to 100%
    //                            for the current plug session (kernel resets
    //                            it to 0 on USB unplug)
    //   HKLM\...\Services\QcomPower\State
    //     ChargeLimitActive      DWORD 0/1 (1 = >=80% hardware bypass mode)
    //     ChargeLimitBypassOnce  DWORD 0/1 (live one-time override state)
    //     ChargeLimitPct         DWORD active target % (default 80)
    // =========================================================================

    internal static class QcomPowerChargeLimit
    {
        private const string ParametersKey = @"SYSTEM\CurrentControlSet\Services\QcomPower\Parameters";
        private const string StateKey = @"SYSTEM\CurrentControlSet\Services\QcomPower\State";
        public const int DefaultPercent = 80;
        public const int MinPercent = 60;
        public const int MaxPercent = 95;
        private const string ValEnable = "ChargeLimitEnable";
        private const string ValPercent = "ChargeLimitPercent";
        private const string ValBypassOnce = "ChargeLimitBypassOnce";
        private const string ValStateActive = "ChargeLimitActive";
        private const string ValStateBypassOnce = "ChargeLimitBypassOnce";
        private const string ValStatePct = "ChargeLimitPct";

        public static int ClampPercent(int pct)
        {
            return Utils.ClampInt(pct, MinPercent, MaxPercent);
        }

        public static bool ReadEnable()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return false;
                    return Utils.RegToInt(k.GetValue(ValEnable), 0) != 0;
                }
            }
            catch { return false; }
        }

        public static int ReadPercent()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return DefaultPercent;
                    object v = k.GetValue(ValPercent);
                    if (v == null) return DefaultPercent;
                    return ClampPercent(Utils.RegToInt(v, DefaultPercent));
                }
            }
            catch { return DefaultPercent; }
        }

        public static bool ReadBypassOnce()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return false;
                    return Utils.RegToInt(k.GetValue(ValBypassOnce), 0) != 0;
                }
            }
            catch { return false; }
        }

        // ON  : ChargeLimitEnable=1 + ChargeLimitPercent=80
        // OFF : ChargeLimitEnable=0 + clears ChargeLimitBypassOnce=0
        public static bool WriteEnable(bool enable, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open QcomPower Parameters key";
                        return false;
                    }
                    k.SetValue(ValEnable, enable ? 1 : 0, RegistryValueKind.DWord);
                    k.SetValue(ValPercent, DefaultPercent, RegistryValueKind.DWord);
                    if (!enable) k.SetValue(ValBypassOnce, 0, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (UnauthorizedAccessException)
            {
                error = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static bool WritePercent(int pct, out string error)
        {
            error = null;
            pct = ClampPercent(pct);
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open QcomPower Parameters key";
                        return false;
                    }
                    k.SetValue(ValPercent, pct, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (UnauthorizedAccessException)
            {
                error = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static bool WriteBypassOnce(int value, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open QcomPower Parameters key";
                        return false;
                    }
                    k.SetValue(ValBypassOnce, value != 0 ? 1 : 0, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (UnauthorizedAccessException)
            {
                error = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static bool ReadState(out uint active, out uint bypassOnce, out uint pct)
        {
            active = 0u;
            bypassOnce = 0u;
            pct = (uint)DefaultPercent;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(StateKey, false))
                {
                    if (k == null) return false;
                    int a = Utils.RegToInt(k.GetValue(ValStateActive), 0);
                    active = a != 0 ? 1u : 0u;
                    int b = Utils.RegToInt(k.GetValue(ValStateBypassOnce), 0);
                    bypassOnce = b != 0 ? 1u : 0u;
                    int p = Utils.RegToInt(k.GetValue(ValStatePct), DefaultPercent);
                    pct = (uint)ClampPercent(p);
                    return true;
                }
            }
            catch { return false; }
        }

        // Shared live badge (Dashboard battery card, HUD, tray, overlay):
        //   1. ChargeLimitActive == 1                  -> "旁路供电中 (80%)"
        //   2. Enable == 1 && ChargeLimitBypassOnce==1 -> "单次直充 100%"
        //   3. Enable == 1 && charging below limit     -> "80% 保护已启用"
        public static string StatusBadge(bool enable, bool paramBypassOnce, uint stateActive, uint stateBypassOnce, uint statePct)
        {
            uint pct = statePct;
            if (pct < (uint)MinPercent || pct > (uint)MaxPercent) pct = (uint)DefaultPercent;
            if (stateActive != 0u) return "\u65c1\u8def\u4f9b\u7535\u4e2d (" + pct + "%)";
            if (enable && (stateBypassOnce != 0u || paramBypassOnce)) return "\u5355\u6b21\u76f4\u5145 100%";
            if (enable) return pct + "% \u4fdd\u62a4\u5df2\u542f\u7528";
            return "\u672a\u542f\u7528";
        }
    }

    // =========================================================================
    // v3.7.6.0 SE: QcomPower control-device IOCTL_SHENG_CHARGE_MODE (0x0029A400)
    //   DeviceType 0x29 (FILE_DEVICE_BATTERY), required access FILE_WRITE_ACCESS,
    //   function 0x900, METHOD_BUFFERED. Input: 4-byte ULONG mode
    //   (0 = AUTO / 1 = BYPASS). The QcomPower FDO (ACPI\CAIH0003) is a battery
    //   class device reached through the standard GUID_DEVINTERFACE_BATTERY
    //   interface path (\\?\ACPI#CAIH0003#...). The registry ChargeLimit* values
    //   remain the persistent contract; this IOCTL is the immediate hardware hint.
    // =========================================================================

    internal static class QcomPowerChargeMode
    {
        public const uint IoctlShengChargeMode = 0x0029A400u;
        public const uint ModeAuto = 0u;
        public const uint ModeBypass = 1u;
        private const uint DigcfPresent = 0x00000002u;
        private const uint DigcfDeviceInterface = 0x00000010u;
        private static readonly Guid BatteryInterfaceGuid = new Guid("72631e54-78a4-11d0-bcf7-00aa00b7b32a");

        private static string ReadInterfacePath(IntPtr set, ref SP_DEVICE_INTERFACE_DATA did)
        {
            const int cap = 2048;
            IntPtr buf = Marshal.AllocHGlobal(cap);
            try
            {
                for (int i = 0; i + 8 <= cap; i += 8) Marshal.WriteInt64(buf, i, 0L);
                int cb = IntPtr.Size == 8 ? 8 : 6;
                Marshal.WriteInt32(buf, cb);
                int needed;
                if (!Native.SetupDiGetDeviceInterfaceDetailW(set, ref did, buf, cap, out needed, IntPtr.Zero)) return null;
                return Marshal.PtrToStringUni(new IntPtr(buf.ToInt64() + 4));
            }
            catch { return null; }
            finally { Marshal.FreeHGlobal(buf); }
        }

        private static bool TrySendWithAccess(string path, uint mode, uint access, out int win32Error)
        {
            win32Error = 0;
            IntPtr h = Native.CreateFileW(path, access, Native.FILE_SHARE_READ_WRITE, IntPtr.Zero, Native.OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == IntPtr.Zero || h == new IntPtr(-1))
            {
                win32Error = Marshal.GetLastWin32Error();
                return false;
            }
            try
            {
                byte[] inBuf = BitConverter.GetBytes(mode);
                uint returned;
                bool ok = Native.DeviceIoControlRaw(h, IoctlShengChargeMode, inBuf, inBuf.Length, null, 0, out returned, IntPtr.Zero);
                if (!ok) win32Error = Marshal.GetLastWin32Error();
                return ok;
            }
            catch (Exception)
            {
                win32Error = 0;
                return false;
            }
            finally { Native.CloseHandle(h); }
        }

        private static bool TrySend(string path, uint mode, out int win32Error)
        {
            if (TrySendWithAccess(path, mode, Native.GENERIC_WRITE, out win32Error)) return true;
            // Some battery class stacks require read+write access on the same handle.
            int err2;
            if (TrySendWithAccess(path, mode, Native.GENERIC_READ | Native.GENERIC_WRITE, out err2)) return true;
            win32Error = err2 != 0 ? err2 : win32Error;
            return false;
        }

        // Sends IOCTL_SHENG_CHARGE_MODE to the QcomPower (ACPI\CAIH0003) battery
        // control interface trail; falls back to any other present battery interface.
        // Returns true when the driver accepted the request.
        public static bool Send(uint mode, out string detail)
        {
            detail = "";
            IntPtr set = IntPtr.Zero;
            try
            {
                Guid guid = BatteryInterfaceGuid;
                set = Native.SetupDiGetClassDevsW(ref guid, IntPtr.Zero, IntPtr.Zero, DigcfPresent | DigcfDeviceInterface);
                if (set == IntPtr.Zero || set == new IntPtr(-1))
                {
                    detail = "no battery interface set err=" + Marshal.GetLastWin32Error();
                    return false;
                }
                string preferred = null;
                List<string> others = new List<string>();
                for (uint i = 0u; i < 32u; i++)
                {
                    SP_DEVICE_INTERFACE_DATA did = new SP_DEVICE_INTERFACE_DATA();
                    did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVICE_INTERFACE_DATA));
                    if (!Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref did)) break;
                    string path = ReadInterfacePath(set, ref did);
                    if (string.IsNullOrEmpty(path)) continue;
                    string up = path.ToUpperInvariant();
                    if (up.IndexOf("CAIH0003", StringComparison.Ordinal) >= 0 || up.IndexOf("QCOMPOWER", StringComparison.Ordinal) >= 0)
                    {
                        preferred = path;
                        break;
                    }
                    others.Add(path);
                }
                int lastErr = 0;
                if (preferred != null)
                {
                    int perr;
                    if (TrySend(preferred, mode, out perr))
                    {
                        detail = "QcomPower CAIH0003 mode=" + mode;
                        return true;
                    }
                    lastErr = perr;
                    detail = "QcomPower CAIH0003 IOCTL err=" + perr;
                }
                for (int i = 0; i < others.Count; i++)
                {
                    int err;
                    if (TrySend(others[i], mode, out err))
                    {
                        detail = "battery-iface mode=" + mode;
                        return true;
                    }
                    lastErr = err;
                }
                if (detail.Length == 0)
                    detail = others.Count == 0 ? "no battery interface found" : "IOCTL_SHENG_CHARGE_MODE err=" + lastErr;
                return false;
            }
            catch (Exception ex)
            {
                detail = "IOCTL exception: " + ex.Message;
                return false;
            }
            finally
            {
                if (set != IntPtr.Zero && set != new IntPtr(-1)) { try { Native.SetupDiDestroyDeviceInfoList(set); } catch { } }
            }
        }
    }

    // =========================================================================
    // v3.2.0.0 SE: Option B one-click triple-boot switcher (ColorOS / macOS)
    // Zero-GPT hardware SDAM2 direct reboot (single-slot 3-in-1 UEFI):
    //   --to-android : direct reboot into ColorOS (no GPT writes)
    //   --to-macos   : direct reboot into macOS  (no GPT writes, NO boot_b image)
    // When CaihongBootSwitch.exe is missing or exits non-zero the caller falls
    // back to `shutdown.exe /r /t 0` (Sharky Boot Menu).
    // =========================================================================

    internal static class CaihongBootSwitch
    {
        public const string ExePath = @"C:\WinCaihong\CaihongBootSwitch.exe";
        public const string ArgToAndroid = "--to-android";
        public const string ArgToMacos = "--to-macos";

        public static bool HasExe()
        {
            try { return File.Exists(ExePath); } catch { return false; }
        }
    }

    // =========================================================================
    // v3.1.0.0 SE P1 Pure-Userspace Scenario Auto-Refresh Rate ("smart refresh / DRR-like")
    // Persisted in %APPDATA%\CaihongControlCenter\config.ini:
    //   [ScenarioRefresh]
    //   Mode=0|1|2
    //   GameWhitelist=genshin,starrail,steam,retroarch,...
    //     0 = off (manual refresh)
    //     1 = power-save: AC 144Hz / battery 60Hz / fullscreen game 144Hz
    //     2 = smooth:     AC 144Hz / battery 90Hz / fullscreen game 144Hz
    // Zero kernel risk: reuses the proven ChangeDisplaySettingsEx path only when
    // the debounced target differs from the current refresh rate.
    // =========================================================================

    internal static class ScenarioRefresh
    {
        public const int ModeOff = 0;
        public const int ModePowerSave = 1;
        public const int ModeSmooth = 2;
        public const int DebounceMs = 3000;
        private const string IniSection = "ScenarioRefresh";
        private const string KeyMode = "Mode";
        private const string KeyGameWhitelist = "GameWhitelist";

        public static readonly string[] DefaultGameWhitelist = new string[]
        {
            "genshin", "starrail", "steam", "retroarch", "ppsspp", "dolphin",
            "yuzu", "ryujinx", "pcsx2", "minecraft", "valorant", "cs2",
            "eldenring", "cyberpunk2077", "dota2", "forza", "gta5", "rdr2"
        };

        private static readonly string[] ExcludedProcesses = new string[]
        {
            "explorer", "dwm", "sihost", "shellexperiencehost", "startmenuexperiencehost",
            "searchapp", "searchhost", "textinputhost", "applicationframehost", "lockapp",
            "desktop", "shell", "caihongcontrolcenter", "caihongbblehandoff",
            "msedge", "chrome", "firefox", "brave", "opera", "vivaldi",
            "taskmgr", "systemsettings", "windowsterminal", "cmd", "powershell",
            "pwsh", "notepad", "regedit", "code", "devenv"
        };

        public static string DefaultGameWhitelistCsv
        {
            get { return string.Join(",", DefaultGameWhitelist); }
        }

        public static string ConfigIniPath
        {
            get { return Path.Combine(AppConfig.ConfigDir, "config.ini"); }
        }

        public static int ClampMode(int mode)
        {
            if (mode == ModePowerSave || mode == ModeSmooth) return mode;
            return ModeOff;
        }

        public static int TargetHz(int mode, bool acOnline, bool fullscreenGame)
        {
            if (mode == ModePowerSave) return (acOnline || fullscreenGame) ? 144 : 60;
            if (mode == ModeSmooth) return (acOnline || fullscreenGame) ? 144 : 90;
            return 0;
        }

        public static string ModeLabel(int mode)
        {
            if (mode == ModePowerSave) return "\u7701\u7535\u53d8\u9891";
            if (mode == ModeSmooth) return "\u6d41\u7545\u53d8\u9891";
            return "\u5173\u95ed (\u624b\u52a8\u5237\u65b0\u7387)";
        }

        public static string ModeShortLabel(int mode)
        {
            if (mode == ModePowerSave) return "\u7701\u7535\u53d8\u9891";
            if (mode == ModeSmooth) return "\u6d41\u7545\u53d8\u9891";
            return "\u5173\u95ed";
        }

        public static string ModeDescription(int mode)
        {
            if (mode == ModePowerSave) return "\u7701\u7535\u53d8\u9891 (\u63d2\u7535 144Hz / \u7535\u6c60 60Hz / \u5168\u5c4f\u6e38\u620f 144Hz)";
            if (mode == ModeSmooth) return "\u6d41\u7545\u53d8\u9891 (\u63d2\u7535 144Hz / \u7535\u6c60 90Hz / \u5168\u5c4f\u6e38\u620f 144Hz)";
            return "\u5173\u95ed (\u624b\u52a8\u5237\u65b0\u7387)";
        }

        public static int ReadMode()
        {
            string raw = ReadIniValue(IniSection, KeyMode);
            int v;
            if (!string.IsNullOrEmpty(raw) &&
                int.TryParse(raw.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out v))
            {
                return ClampMode(v);
            }
            return ModeOff;
        }

        public static void WriteMode(int mode)
        {
            mode = ClampMode(mode);
            List<string> lines = ReadIniLines();
            SetIniValue(lines, IniSection, KeyMode, mode.ToString(CultureInfo.InvariantCulture));
            WriteIniLinesAtomic(lines);
        }

        public static string ReadGameWhitelist()
        {
            string raw = ReadIniValue(IniSection, KeyGameWhitelist);
            string normalized = NormalizeWhitelist(raw);
            if (normalized.Length == 0) return DefaultGameWhitelistCsv;
            return normalized;
        }

        public static void WriteGameWhitelist(string csv)
        {
            string normalized = NormalizeWhitelist(csv);
            List<string> lines = ReadIniLines();
            SetIniValue(lines, IniSection, KeyGameWhitelist, normalized);
            WriteIniLinesAtomic(lines);
        }

        public static string NormalizeWhitelist(string csv)
        {
            if (csv == null) return "";
            string[] parts = csv.Split(new char[] { ',', ';', '|', ' ', '\t', '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries);
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < parts.Length; i++)
            {
                string e = parts[i].Trim().ToLowerInvariant();
                if (e.EndsWith(".exe", StringComparison.Ordinal)) e = e.Substring(0, e.Length - 4);
                if (e.Length == 0) continue;
                if (sb.Length > 0) sb.Append(',');
                sb.Append(e);
            }
            return sb.ToString();
        }

        public static bool MatchesGameWhitelist(string processName, string whitelistCsv)
        {
            if (string.IsNullOrEmpty(processName)) return false;
            string p = processName.Trim().ToLowerInvariant();
            if (p.EndsWith(".exe", StringComparison.Ordinal)) p = p.Substring(0, p.Length - 4);
            string csv = NormalizeWhitelist(whitelistCsv);
            if (csv.Length == 0) csv = DefaultGameWhitelistCsv;
            string[] parts = csv.Split(new char[] { ',' }, StringSplitOptions.RemoveEmptyEntries);
            for (int i = 0; i < parts.Length; i++)
            {
                string e = parts[i].Trim();
                if (e.Length == 0) continue;
                if (p.Equals(e, StringComparison.Ordinal)) return true;
                if (p.IndexOf(e, StringComparison.Ordinal) >= 0) return true;
            }
            return false;
        }

        public static bool IsExcludedProcess(string processName)
        {
            if (string.IsNullOrEmpty(processName)) return false;
            string p = processName.Trim().ToLowerInvariant();
            if (p.EndsWith(".exe", StringComparison.Ordinal)) p = p.Substring(0, p.Length - 4);
            for (int i = 0; i < ExcludedProcesses.Length; i++)
            {
                string x = ExcludedProcesses[i];
                if (p.Equals(x, StringComparison.Ordinal)) return true;
                if (p.IndexOf(x, StringComparison.Ordinal) >= 0) return true;
            }
            return false;
        }

        public static bool CoversPrimaryMonitor(RECT wr, Rectangle bounds)
        {
            if (wr.Right <= wr.Left || wr.Bottom <= wr.Top) return false;
            int tol = 4;
            return wr.Left <= bounds.Left + tol && wr.Top <= bounds.Top + tol &&
                   wr.Right >= bounds.Right - tol && wr.Bottom >= bounds.Bottom - tol;
        }

        public static bool DetectForegroundFullscreenGame(string whitelistCsv, out string processName, out string reason)
        {
            processName = "";
            reason = "";
            try
            {
                IntPtr hwnd = Native.GetForegroundWindow();
                if (hwnd == IntPtr.Zero)
                {
                    reason = "no-foreground";
                    return false;
                }
                uint pid = 0u;
                Native.GetWindowThreadProcessId(hwnd, out pid);
                if (pid == 0u)
                {
                    reason = "no-pid";
                    return false;
                }
                string pname = "";
                try
                {
                    using (System.Diagnostics.Process pr = System.Diagnostics.Process.GetProcessById((int)pid))
                    {
                        pname = pr.ProcessName == null ? "" : pr.ProcessName;
                    }
                }
                catch
                {
                    reason = "process-exited";
                    return false;
                }
                if (pname.Length == 0)
                {
                    reason = "no-process-name";
                    return false;
                }
                processName = pname.ToLowerInvariant();
                if (MatchesGameWhitelist(pname, whitelistCsv))
                {
                    reason = "whitelist:" + processName;
                    return true;
                }
                if (IsExcludedProcess(pname))
                {
                    reason = "excluded:" + processName;
                    return false;
                }
                RECT wr;
                if (!Native.GetWindowRect(hwnd, out wr))
                {
                    reason = "no-window-rect";
                    return false;
                }
                Rectangle bounds = Screen.PrimaryScreen.Bounds;
                if (CoversPrimaryMonitor(wr, bounds))
                {
                    reason = "fullscreen:" + processName;
                    return true;
                }
                reason = "windowed:" + processName;
                return false;
            }
            catch (Exception ex)
            {
                reason = "error:" + ex.Message;
                return false;
            }
        }

        public static string ReadIniValue(string section, string key)
        {
            try
            {
                string path = ConfigIniPath;
                if (!File.Exists(path)) return "";
                string[] lines = File.ReadAllLines(path, Encoding.UTF8);
                bool inSec = false;
                for (int i = 0; i < lines.Length; i++)
                {
                    string t = lines[i].Trim();
                    if (t.Length == 0 || t.StartsWith(";") || t.StartsWith("#")) continue;
                    if (t.StartsWith("[") && t.EndsWith("]"))
                    {
                        string s = t.Substring(1, t.Length - 2).Trim();
                        inSec = s.Equals(section, StringComparison.OrdinalIgnoreCase);
                        continue;
                    }
                    if (!inSec) continue;
                    int eq = t.IndexOf('=');
                    if (eq <= 0) continue;
                    string k = t.Substring(0, eq).Trim();
                    if (k.Equals(key, StringComparison.OrdinalIgnoreCase))
                    {
                        return t.Substring(eq + 1).Trim();
                    }
                }
            }
            catch { }
            return "";
        }

        public static List<string> ReadIniLines()
        {
            List<string> lines = new List<string>();
            try
            {
                string path = ConfigIniPath;
                if (File.Exists(path))
                {
                    string[] raw = File.ReadAllLines(path, Encoding.UTF8);
                    for (int i = 0; i < raw.Length; i++) lines.Add(raw[i]);
                }
            }
            catch { }
            return lines;
        }

        public static void SetIniValue(List<string> lines, string section, string key, string value)
        {
            int secStart = -1;
            int secEnd = -1;
            for (int i = 0; i < lines.Count; i++)
            {
                string t = lines[i].Trim();
                if (t.StartsWith("[") && t.EndsWith("]"))
                {
                    string s = t.Substring(1, t.Length - 2).Trim();
                    if (secStart < 0 && s.Equals(section, StringComparison.OrdinalIgnoreCase))
                    {
                        secStart = i;
                    }
                    else if (secStart >= 0)
                    {
                        secEnd = i;
                        break;
                    }
                }
            }
            if (secStart >= 0)
            {
                if (secEnd < 0) secEnd = lines.Count;
                for (int i = secStart + 1; i < secEnd; i++)
                {
                    string t = lines[i].Trim();
                    int eq = t.IndexOf('=');
                    if (eq > 0)
                    {
                        string k = t.Substring(0, eq).Trim();
                        if (k.Equals(key, StringComparison.OrdinalIgnoreCase))
                        {
                            lines[i] = key + "=" + value;
                            return;
                        }
                    }
                }
                lines.Insert(secEnd, key + "=" + value);
                return;
            }
            if (lines.Count > 0 && lines[lines.Count - 1].Trim().Length != 0) lines.Add("");
            lines.Add("[" + section + "]");
            lines.Add(key + "=" + value);
        }

        public static void WriteIniLinesAtomic(List<string> lines)
        {
            try
            {
                Directory.CreateDirectory(AppConfig.ConfigDir);
                string path = ConfigIniPath;
                string tmp = path + ".tmp";
                File.WriteAllText(tmp, string.Join("\r\n", lines.ToArray()) + "\r\n", new UTF8Encoding(false));
                if (File.Exists(path)) File.Delete(path);
                File.Move(tmp, path);
            }
            catch (Exception ex)
            {
                AppLog.Write("ScenarioRefresh config.ini write error: " + ex.Message);
            }
        }
    }

    // =========================================================================
    // v3.3.0.0 SE: Per-App Auto Profile engine (config.ini [AppAutoProfile])
    //   Office/Browser -> Silent (ThermalProfile=0)
    //   Game/Emulator  -> Turbo (ThermalProfile=2) + 144Hz + optional 80% bypass
    // =========================================================================
    internal static class PerAppProfileEngine
    {
        private const string IniSection = "AppAutoProfile";
        private const string KeyEnabled = "Enabled";
        private const string KeyGameAutoBypass = "GameAutoBypass";

        public static readonly string[] OfficeProcesses = new string[]
        {
            "msedge", "chrome", "winword", "excel", "powerpnt", "wps", "onenote", "bilibili", "potplayer"
        };

        public static readonly string[] GameProcesses = new string[]
        {
            "genshin", "starrail", "steam", "retroarch", "ppsspp", "dolphin", "yuzu", "ryujinx",
            "pcsx2", "minecraft", "valorant", "cs2"
        };

        public static bool ReadEnabled()
        {
            return ReadIniBool(KeyEnabled);
        }

        public static void WriteEnabled(bool enabled)
        {
            WriteIniBool(KeyEnabled, enabled);
        }

        public static bool ReadGameAutoBypass()
        {
            return ReadIniBool(KeyGameAutoBypass);
        }

        public static void WriteGameAutoBypass(bool enabled)
        {
            WriteIniBool(KeyGameAutoBypass, enabled);
        }

        private static bool ReadIniBool(string key)
        {
            string raw = ScenarioRefresh.ReadIniValue(IniSection, key);
            if (string.IsNullOrEmpty(raw)) return false;
            string t = raw.Trim();
            return t == "1" || t.Equals("true", StringComparison.OrdinalIgnoreCase) || t.Equals("on", StringComparison.OrdinalIgnoreCase);
        }

        private static void WriteIniBool(string key, bool value)
        {
            List<string> lines = ScenarioRefresh.ReadIniLines();
            ScenarioRefresh.SetIniValue(lines, IniSection, key, value ? "1" : "0");
            ScenarioRefresh.WriteIniLinesAtomic(lines);
        }

        // 0 = not classified, 1 = office/browser (Silent), 2 = game/emulator (Turbo)
        public static int Classify(string processName)
        {
            if (string.IsNullOrEmpty(processName)) return 0;
            string p = processName.Trim().ToLowerInvariant();
            if (p.EndsWith(".exe", StringComparison.Ordinal)) p = p.Substring(0, p.Length - 4);
            for (int i = 0; i < GameProcesses.Length; i++)
            {
                if (p.Equals(GameProcesses[i], StringComparison.Ordinal) || p.IndexOf(GameProcesses[i], StringComparison.Ordinal) >= 0) return 2;
            }
            for (int i = 0; i < OfficeProcesses.Length; i++)
            {
                if (p.Equals(OfficeProcesses[i], StringComparison.Ordinal) || p.IndexOf(OfficeProcesses[i], StringComparison.Ordinal) >= 0) return 1;
            }
            return 0;
        }
    }

    // =========================================================================
    // v3.3.0.0 SE: DPI presets (HKCU\Control Panel\Desktop\LogPixels + Win8DpiScaling)
    // =========================================================================
    internal static class DpiPresetManager
    {
        private const string DesktopKey = @"Control Panel\Desktop";

        public static int PctToLogPixels(int pct)
        {
            if (pct <= 150) return 144;
            if (pct <= 175) return 168;
            if (pct <= 200) return 192;
            if (pct <= 225) return 216;
            return 240;
        }

        public static int LogPixelsToPct(int logPixels)
        {
            if (logPixels <= 0) return 0;
            return (int)Math.Round(logPixels * 100.0 / 96.0);
        }

        public static int ReadCurrentPct()
        {
            try
            {
                using (RegistryKey k = Registry.CurrentUser.OpenSubKey(DesktopKey, false))
                {
                    if (k == null) return 0;
                    return LogPixelsToPct(Utils.RegToInt(k.GetValue("LogPixels"), 0));
                }
            }
            catch { return 0; }
        }

        public static bool ApplyPreset(int pct, out string error)
        {
            error = null;
            if (pct != 175 && pct != 200 && pct != 225)
            {
                error = "\u4ec5\u652f\u6301 175 / 200 / 225%";
                return false;
            }
            try
            {
                int logPixels = PctToLogPixels(pct);
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(DesktopKey))
                {
                    if (k == null)
                    {
                        error = "\u65e0\u6cd5\u6253\u5f00 HKCU\\Control Panel\\Desktop";
                        return false;
                    }
                    k.SetValue("LogPixels", logPixels, RegistryValueKind.DWord);
                    k.SetValue("Win8DpiScaling", 1, RegistryValueKind.DWord);
                }
                Native.BroadcastSettingChangeTimeout("WindowMetrics", 120u);
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }
    }

    internal static class AutoRotationPref
    {
        private const string KeyPath = @"SOFTWARE\Microsoft\Windows\CurrentVersion\AutoRotation";

        public static bool ReadEnabled()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(KeyPath, false))
                {
                    if (k == null) return true;
                    object v = k.GetValue("Enable");
                    if (v == null) return true;
                    return Utils.RegToInt(v, 1) != 0;
                }
            }
            catch { return true; }
        }

        public static bool WriteEnabled(bool enabled, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(KeyPath))
                {
                    if (k == null)
                    {
                        error = "\u65e0\u6cd5\u6253\u5f00\u6ce8\u518c\u8868\u952e";
                        return false;
                    }
                    k.SetValue("Enable", enabled ? 1 : 0, RegistryValueKind.DWord);
                }
                Native.BroadcastSettingChange("ShellState");
                return true;
            }
            catch (UnauthorizedAccessException)
            {
                error = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650";
                return false;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }
    }

    internal static class AudioTuning
    {
        private const string ParametersKey = @"SYSTEM\CurrentControlSet\Services\CaihongAudio\Parameters";

        public static string EqLabel(int preset)
        {
            if (preset == 1) return "\u4eba\u58f0";
            if (preset == 2) return "\u5f71\u97f3";
            if (preset == 3) return "\u591c\u95f4";
            return "\u5e73\u8861";
        }

        public static int ReadSwapLR()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(ParametersKey, false))
                {
                    if (k == null) return 0;
                    return Utils.RegToInt(k.GetValue("SwapLR"), 0) != 0 ? 1 : 0;
                }
            }
            catch { return 0; }
        }

        public static bool WriteSwapLR(int value, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open CaihongAudio Parameters key";
                        return false;
                    }
                    k.SetValue("SwapLR", value != 0 ? 1 : 0, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static bool WriteEqPreset(int preset, out string error)
        {
            error = null;
            preset = Utils.ClampInt(preset, 0, 3);
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(ParametersKey))
                {
                    if (k == null)
                    {
                        error = "cannot open CaihongAudio Parameters key";
                        return false;
                    }
                    k.SetValue("EqPreset", preset, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }
    }

    internal static class TabletTaskbar
    {
        private const string ExplorerAdvancedKey = @"Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced";
        private const string TabletTipKey = @"Software\Microsoft\TabletTip\1.7";
        private const string PriorityControlKey = @"SYSTEM\CurrentControlSet\Control\PriorityControl";

        private static readonly object Sync = new object();
        private static bool s_fallbackHidByUs = false;
        private static uint s_savedTaskbarState = Native.ABS_ALWAYSONTOP;

        public static bool FallbackHidByUs
        {
            get { lock (Sync) { return s_fallbackHidByUs; } }
        }

        public static void WriteTabletAutoHidePrefs(bool enabled, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(ExplorerAdvancedKey))
                {
                    if (k == null)
                    {
                        error = "cannot open HKCU Explorer\\Advanced";
                        return;
                    }
                    k.SetValue("TaskbarAutoHideInTabletMode", enabled ? 1 : 0, RegistryValueKind.DWord);
                    // 0 = collapsed sleek slim status bar (ROG Ally / Surface Pro style), 1 = expanded tall touch taskbar
                    k.SetValue("TaskbarStateWhenTabletModeOn", 0, RegistryValueKind.DWord);
                }
            }
            catch (Exception ex)
            {
                error = ex.Message;
            }
        }

        public static void WriteTouchKeyboardAutoInvoke(bool enabled, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(TabletTipKey))
                {
                    if (k == null)
                    {
                        error = "cannot open HKCU TabletTip\\1.7";
                        return;
                    }
                    k.SetValue("EnableDesktopModeAutoInvoke", enabled ? 1 : 0, RegistryValueKind.DWord);
                }
            }
            catch (Exception ex)
            {
                error = ex.Message;
            }
        }

        public static bool WriteConvertibleSlateMode(int value, out string error)
        {
            error = null;
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(PriorityControlKey, true))
                {
                    if (k == null)
                    {
                        error = "cannot open HKLM PriorityControl";
                        return false;
                    }
                    k.SetValue("ConvertibleSlateMode", value != 0 ? 1 : 0, RegistryValueKind.DWord);
                }
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        public static uint GetTaskbarState()
        {
            try
            {
                APPBARDATA abd = NewAppBarData(0u);
                UIntPtr r = Native.SHAppBarMessage(Native.ABM_GETSTATE, ref abd);
                return unchecked((uint)r.ToUInt64());
            }
            catch { return 0u; }
        }

        public static bool SetTaskbarState(uint state)
        {
            try
            {
                APPBARDATA abd = NewAppBarData(state);
                Native.SHAppBarMessage(Native.ABM_SETSTATE, ref abd);
                return true;
            }
            catch { return false; }
        }

        public static bool RestoreIfOwned()
        {
            bool restore = false;
            uint restoreState = Native.ABS_ALWAYSONTOP;
            lock (Sync)
            {
                if (s_fallbackHidByUs)
                {
                    restore = true;
                    restoreState = s_savedTaskbarState;
                    s_fallbackHidByUs = false;
                }
            }
            if (!restore) return false;
            return SetTaskbarState(restoreState);
        }

        public static void DisableAutoHidePrefs(out string error)
        {
            WriteTabletAutoHidePrefs(false, out error);
            Native.BroadcastSettingChangeTimeout("TraySettings", 1000u);
        }

        public static string Apply(bool tablet, bool manageTaskbar)
        {
            StringBuilder log = new StringBuilder();
            string err = null;
            if (manageTaskbar)
            {
                WriteTabletAutoHidePrefs(true, out err);
                log.Append(" hkcuAutohide=1");
                if (!string.IsNullOrEmpty(err)) log.Append(" hkcuErr=" + err);

                WriteTouchKeyboardAutoInvoke(tablet, out err);
                log.Append(" touchKbdAuto=" + (tablet ? 1 : 0));
                if (!string.IsNullOrEmpty(err)) log.Append(" touchErr=" + err);

                bool slateOk = WriteConvertibleSlateMode(tablet ? 0 : 1, out err);
                log.Append(" slateReg=" + (tablet ? 0 : 1) + " ok=" + slateOk);
                if (!string.IsNullOrEmpty(err)) log.Append(" slateErr=" + err);

                int wnf = Native.SignalWnfPoScenarioChange();
                log.Append(" wnf=0x" + wnf.ToString("X8", CultureInfo.InvariantCulture));
                Native.BroadcastSettingChangeTimeout("ConvertibleSlateMode", 1000u);
                Native.BroadcastSettingChangeTimeout("TraySettings", 1000u);
                Thread.Sleep(400);
            }

            int slate = Native.GetSystemMetrics(Native.SM_CONVERTIBLESLATEMODE);
            log.Append(" SM_SLATEMODE=" + slate);

            if (tablet)
            {
                if (!manageTaskbar)
                {
                    log.Append(" collapse=skipped");
                    return log.ToString();
                }
                uint st = GetTaskbarState();
                log.Append(" abmState=0x" + st.ToString("X", CultureInfo.InvariantCulture));
                // When SM_CONVERTIBLESLATEMODE == 0 (via native buttonconverter.sys), Windows 11 natively
                // collapses the taskbar into the sleek ROG Ally / Surface Pro slim status bar when
                // TaskbarAutoHideInTabletMode=1 and TaskbarStateWhenTabletModeOn=0. Do NOT set desktop
                // ABS_AUTOHIDE in that case, as ABS_AUTOHIDE conflicts with the native tablet slim bar!
                bool nativeTabletMode = (slate == 0);
                if (nativeTabletMode)
                {
                    if ((st & Native.ABS_AUTOHIDE) != 0u)
                    {
                        RestoreIfOwned();
                    }
                    log.Append(" collapse=nativeSlimBar");
                }
                else if ((st & Native.ABS_AUTOHIDE) == 0u)
                {
                    lock (Sync)
                    {
                        if (!s_fallbackHidByUs) s_savedTaskbarState = st;
                        s_fallbackHidByUs = true;
                    }
                    bool ok = SetTaskbarState(Native.ABS_AUTOHIDE);
                    log.Append(" collapse=fallbackAutohide ok=" + ok);
                }
                else
                {
                    log.Append(" collapse=alreadyAutohide");
                }
            }
            else
            {
                bool restore = false;
                uint restoreState = Native.ABS_ALWAYSONTOP;
                lock (Sync)
                {
                    if (s_fallbackHidByUs)
                    {
                        restore = true;
                        restoreState = s_savedTaskbarState;
                        s_fallbackHidByUs = false;
                    }
                }
                if (restore)
                {
                    bool ok = SetTaskbarState(restoreState);
                    log.Append(" taskbarRestore=0x" + restoreState.ToString("X", CultureInfo.InvariantCulture) + " ok=" + ok);
                }
                else
                {
                    log.Append(" taskbarUntouched=1");
                }
            }
            return log.ToString();
        }

        private static APPBARDATA NewAppBarData(uint state)
        {
            APPBARDATA abd = new APPBARDATA();
            abd.cbSize = (uint)Marshal.SizeOf(typeof(APPBARDATA));
            try { abd.hWnd = Native.FindWindowW("Shell_TrayWnd", null); }
            catch { abd.hWnd = IntPtr.Zero; }
            abd.uCallbackMessage = 0u;
            abd.uEdge = 0u;
            abd.lParam = new IntPtr((long)state);
            return abd;
        }
    }

    internal sealed class BleHelperResult
    {
        public bool Connected = false;
        public bool TimedOut = false;
        public int ExitCode = -1;
        public string DeviceName = "";
        public string PairInfo = "";
        public string RawOutput = "";
        public string RawError = "";
        public string Error = "";
    }

    internal static class BleHelper
    {
        private const string ScriptTemplate =
@"$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
function Write-Line([string]$s) { [Console]::WriteLine($s) }
Write-Line 'BLE_BEGIN=1'
$kbMac = '__KB_MAC__'
$keywords = @('OnePlus','OPPO','Pad','Keyboard','Smart','Tinno'__EXTRA_KEYWORD__)
$script:lastAwaitError = ''
$script:scanResultAddr = [uint64]0
$script:scanResultName = ''
$script:scanBestScore = 0
try {
    Add-Type -AssemblyName System.Runtime.WindowsRuntime | Out-Null
    $null = [Windows.Devices.Bluetooth.BluetoothLEDevice, Windows.Devices.Bluetooth, ContentType = WindowsRuntime]
    $null = [Windows.Devices.Enumeration.DevicePairingResult, Windows.Devices.Enumeration, ContentType = WindowsRuntime]
    $null = [Windows.Devices.Bluetooth.GenericAttributeProfile.GattDeviceServicesResult, Windows.Devices.Bluetooth, ContentType = WindowsRuntime]
    $null = [Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher, Windows.Devices.Bluetooth.Advertisement, ContentType = WindowsRuntime]
} catch {
    Write-Line ('BLE_ERROR=winrt_load:' + $_.Exception.Message)
    exit 2
}
$asTaskOp = $null
try {
    $cand = @([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })
    if ($cand.Count -gt 0) { $asTaskOp = $cand[0] }
} catch {}
if ($null -eq $asTaskOp) {
    Write-Line 'BLE_ERROR=asTask_op_not_found'
    exit 3
}
function Await-Op($op, [Type]$type, [int]$timeoutMs) {
    if ($null -eq $op) { $script:lastAwaitError = 'null-op'; return $null }
    try {
        $m = $asTaskOp.MakeGenericMethod($type)
        $t = $m.Invoke($null, @($op))
        if (-not $t.Wait($timeoutMs)) { $script:lastAwaitError = 'timeout'; return $null }
        return $t.Result
    } catch {
        $script:lastAwaitError = $_.Exception.Message
        return $null
    }
}
function Convert-MacToHex([string]$m) {
    if ($null -eq $m) { return '' }
    $h = ($m -replace '[^0-9A-Fa-f]', '')
    if ($h.Length -ne 12) { return '' }
    return $h.ToUpperInvariant()
}
function Connect-BleAddress([uint64]$addr, [string]$fallbackName) {
    $script:lastAwaitError = ''
    $dev = $null
    try {
        $op = [Windows.Devices.Bluetooth.BluetoothLEDevice]::FromBluetoothAddressAsync($addr)
        $dev = Await-Op $op ([Windows.Devices.Bluetooth.BluetoothLEDevice]) 2500
    } catch {
        Write-Line ('BLE_INFO=from_address_error:' + $_.Exception.Message)
        return $false
    }
    if ($null -eq $dev) {
        Write-Line ('BLE_INFO=device_not_found:' + $script:lastAwaitError)
        return $false
    }
    $name = ''
    try { $name = [string]$dev.Name } catch {}
    if ([string]::IsNullOrEmpty($name)) { $name = [string]$fallbackName }
    $pairState = 'Unknown'
    try {
        $pairing = $dev.DeviceInformation.Pairing
        if ($pairing.IsPaired) {
            $pairState = 'AlreadyPaired'
        } elseif ($pairing.CanPair) {
            $script:lastAwaitError = ''
            $pairOp = $pairing.PairAsync()
            $pairRes = Await-Op $pairOp ([Windows.Devices.Enumeration.DevicePairingResult]) 3000
            if ($null -ne $pairRes) {
                $pairState = [string]$pairRes.Status
            } else {
                $pairState = 'PairAwaitFailed:' + $script:lastAwaitError
            }
            if ($pairState -eq 'Paired' -or $pairState -eq 'AlreadyPaired') {
                try {
                    $op2 = [Windows.Devices.Bluetooth.BluetoothLEDevice]::FromBluetoothAddressAsync($addr)
                    $dev2 = Await-Op $op2 ([Windows.Devices.Bluetooth.BluetoothLEDevice]) 1500
                    if ($null -ne $dev2) { $dev = $dev2 }
                } catch {}
            }
        } else {
            $pairState = 'CannotPair'
        }
    } catch {
        $pairState = 'PairException:' + $_.Exception.Message
    }
    Write-Line ('BLE_PAIR=' + $pairState + ' name=' + $name + ' addr=' + ('{0:X12}' -f $addr))
    $gattStatus = 'None'
    $svcCount = 0
    try {
        $script:lastAwaitError = ''
        $uuid = [Guid]'00001812-0000-1000-8000-00805f9b34fb'
        $cache = [Windows.Devices.Bluetooth.BluetoothCacheMode]::Uncached
        $gattOp = $dev.GetGattServicesForUuidAsync($uuid, $cache)
        $gattRes = Await-Op $gattOp ([Windows.Devices.Bluetooth.GenericAttributeProfile.GattDeviceServicesResult]) 3000
        if ($null -ne $gattRes) {
            $gattStatus = [string]$gattRes.Status
            if ($null -ne $gattRes.Services) { $svcCount = $gattRes.Services.Count }
        } else {
            $gattStatus = 'AwaitFailed:' + $script:lastAwaitError
        }
    } catch {
        $gattStatus = 'GattException:' + $_.Exception.Message
    }
    $conn = ''
    try { $conn = [string]$dev.ConnectionStatus } catch {}
    Write-Line ('BLE_GATT=' + $gattStatus + ' services=' + $svcCount + ' conn=' + $conn)
    $ok = $false
    if ($gattStatus -eq 'Success' -and $svcCount -gt 0) { $ok = $true }
    if ($conn -eq 'Connected' -and $gattStatus -ne 'Unreachable') { $ok = $true }
    if ($ok) {
        Start-Sleep -Milliseconds 1000
        Write-Line 'BLE_CONNECTED=1'
        Write-Line ('BLE_DEVICE_NAME=' + $name)
        return $true
    }
    Write-Line 'BLE_CONNECTED=0'
    Write-Line ('BLE_DEVICE_NAME=' + $name)
    return $false
}
function Reverse-MacHex([string]$h) {
    if ($null -eq $h -or $h.Length -ne 12) { return '' }
    return ($h.Substring(10,2) + $h.Substring(8,2) + $h.Substring(6,2) + $h.Substring(4,2) + $h.Substring(2,2) + $h.Substring(0,2))
}
function Scan-BleByAdvertisement([string]$macHex, [int]$scanMs) {
    $revHex = Reverse-MacHex $macHex
    try {
        [void][Windows.Devices.Enumeration.DeviceInformation, Windows.Devices.Enumeration, ContentType=WindowsRuntime]
        $selectors = @(
            ([Windows.Devices.Bluetooth.BluetoothLEDevice]::GetDeviceSelectorFromPairingState($true)),
            ([Windows.Devices.Bluetooth.BluetoothLEDevice]::GetDeviceSelectorFromPairingState($false))
        )
        $seen = @{}
        $bestId = ''
        $bestName = ''
        $bestScore = 0
        foreach ($sel in $selectors) {
            if ([string]::IsNullOrEmpty($sel)) { continue }
            $op = [Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync($sel)
            $list = Await-WinRt $op 5000 ([Windows.Devices.Enumeration.DeviceInformationCollection])
            if ($null -eq $list) { continue }
            foreach ($di in $list) {
                if ($null -eq $di) { continue }
                $id = [string]$di.Id
                if ($seen.ContainsKey($id)) { continue }
                $seen[$id] = $true
                $nm = [string]$di.Name
                $idHex = ($id -replace '[^0-9A-Fa-f]', '').ToUpperInvariant()
                $score = 0
                if ($macHex.Length -eq 12 -and $idHex.IndexOf($macHex) -ge 0) { $score = 100 }
                if ($revHex.Length -eq 12 -and $idHex.IndexOf($revHex) -ge 0) { if ($score -lt 100) { $score = 100 } }
                if ($nm.Length -gt 0) {
                    $low = $nm.ToLowerInvariant()
                    if ($low.IndexOf('keyboard') -ge 0) { if ($score -lt 90) { $score = 90 } }
                    if ($low.IndexOf('tinno') -ge 0) { if ($score -lt 90) { $score = 90 } }
                    if ($low.IndexOf('smart') -ge 0) { if ($score -lt 80) { $score = 80 } }
                    if ($low.IndexOf('pad') -ge 0) { if ($score -lt 70) { $score = 70 } }
                    if ($low.IndexOf('oneplus') -ge 0 -or $low.IndexOf('oppo') -ge 0) { if ($score -lt 60) { $score = 60 } }
                    foreach ($kw in $keywords) {
                        if ($kw.Length -gt 0 -and $low.IndexOf($kw.ToLowerInvariant()) -ge 0) { if ($score -lt 65) { $score = 65 } }
                    }
                }
                Write-Line ('BLE_FOUND id=' + $id + ' name=' + $nm + ' score=' + $score)
                if ($score -gt $bestScore) {
                    $bestScore = $score
                    $bestId = $id
                    $bestName = $nm
                }
            }
        }
        if ($bestScore -gt 0 -and $bestId.Length -gt 0) {
            $script:scanBestScore = $bestScore
            $script:scanResultName = $bestName
            $script:scanResultId = $bestId
            Write-Line ('BLE_ADV_MATCH=' + $bestId + ' name=' + $bestName + ' score=' + $bestScore)
            return $true
        }
        Write-Line ('BLE_ADV_MATCH=none total=' + $seen.Count)
        return $false
    } catch {
        Write-Line ('BLE_ADV_ERROR=' + $_.Exception.Message)
        return $false
    }
}
$macHex = Convert-MacToHex $kbMac
$revHex = Reverse-MacHex $macHex
$connected = $false
$script:scanResultId = ''
$macTry = @()
if ($macHex.Length -eq 12) { $macTry += $macHex }
if ($revHex.Length -eq 12 -and $revHex -ne $macHex) { $macTry += $revHex }
for ($attempt = 1; $attempt -le 2 -and (-not $connected); $attempt++) {
    foreach ($cand in $macTry) {
        if ($connected) { break }
        Write-Line ('BLE_STEP=known_mac try=' + $attempt + ' addr=' + $cand)
        $addrKnown = [Convert]::ToUInt64($cand, 16)
        $connected = Connect-BleAddress $addrKnown ''
    }
    if (-not $connected -and $attempt -lt 2) { Start-Sleep -Milliseconds 800 }
}
if (-not $connected) {
    Write-Line 'BLE_STEP=scan_winrt_ble'
    $found = Scan-BleByAdvertisement $macHex 4000
    if ($found -and $script:scanResultId.Length -gt 0) {
        try {
            $opId = [Windows.Devices.Bluetooth.BluetoothLEDevice]::FromIdAsync($script:scanResultId)
            $devId = Await-WinRt $opId 5000 ([Windows.Devices.Bluetooth.BluetoothLEDevice])
            if ($null -ne $devId) {
                $connected = Connect-BleAddress ([uint64]$devId.BluetoothAddress) $script:scanResultName
            }
        } catch {
            Write-Line ('BLE_FROMID_ERR=' + $_.Exception.Message)
        }
    }
}
if (-not $connected) {
    Write-Line 'BLE_CONNECTED=0'
} else {
    Write-Line 'BLE_CONNECTED=1'
}
Write-Line 'BLE_DONE=1'
exit 0
";

        private static string SanitizeMac(string s)
        {
            if (string.IsNullOrEmpty(s)) return "";
            string clean = Regex.Replace(s.Trim(), @"[^0-9A-Fa-f:]", "");
            if (!Regex.IsMatch(clean, @"^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$")) return "";
            return clean.ToUpperInvariant();
        }

        private static string SanitizeKeyword(string s)
        {
            if (string.IsNullOrEmpty(s)) return "";
            string clean = Regex.Replace(s.Trim(), @"[^\p{L}\p{N} _\-]", "");
            if (clean.Length > 32) clean = clean.Substring(0, 32);
            return clean;
        }

        private static string BuildScript(string keyboardMac, string extraKeyword)
        {
            string mac = SanitizeMac(keyboardMac);
            string extra = SanitizeKeyword(extraKeyword);
            string extraPart = extra.Length > 0 ? ",'" + extra + "'" : "";
            return ScriptTemplate.Replace("__KB_MAC__", mac).Replace("__EXTRA_KEYWORD__", extraPart);
        }

        private static string ResolvePowerShellExe()
        {
            try
            {
                string sys = Environment.GetFolderPath(Environment.SpecialFolder.System);
                string p = Path.Combine(sys, @"WindowsPowerShell\v1.0\powershell.exe");
                if (File.Exists(p)) return p;
            }
            catch { }
            return "powershell.exe";
        }

        private static void ParseResult(BleHelperResult res)
        {
            string[] lines = res.RawOutput.Split(new char[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries);
            for (int i = 0; i < lines.Length; i++)
            {
                string ln = lines[i].Trim();
                if (ln.Length == 0) continue;
                if (ln.StartsWith("BLE_CONNECTED=", StringComparison.Ordinal))
                {
                    res.Connected = ln.Substring("BLE_CONNECTED=".Length).Trim() == "1";
                }
                else if (ln.StartsWith("BLE_DEVICE_NAME=", StringComparison.Ordinal))
                {
                    res.DeviceName = ln.Substring("BLE_DEVICE_NAME=".Length).Trim();
                }
                else if (ln.StartsWith("BLE_PAIR=", StringComparison.Ordinal))
                {
                    res.PairInfo = ln.Substring("BLE_PAIR=".Length).Trim();
                }
                else if (ln.StartsWith("BLE_ERROR=", StringComparison.Ordinal))
                {
                    res.Error = ln.Substring("BLE_ERROR=".Length).Trim();
                }
            }
        }

        public static BleHelperResult Run(string keyboardMac, string extraKeyword, int timeoutMs)
        {
            BleHelperResult res = new BleHelperResult();
            try
            {
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo();
                string exeDir = AppDomain.CurrentDomain.BaseDirectory;
                string nativeExe = Path.Combine(exeDir, "CaihongBleHandoff.exe");
                if (File.Exists(nativeExe))
                {
                    string macClean = SanitizeMac(keyboardMac);
                    string kwClean = SanitizeKeyword(extraKeyword);
                    psi.FileName = nativeExe;
                    psi.Arguments = "\"" + macClean + "\" \"" + kwClean + "\" 5500";
                }
                else
                {
                    Directory.CreateDirectory(AppConfig.ConfigDir);
                    string scriptPath = Path.Combine(AppConfig.ConfigDir, "ble_handoff.ps1");
                    File.WriteAllText(scriptPath, BuildScript(keyboardMac, extraKeyword), new UTF8Encoding(true));
                    psi.FileName = ResolvePowerShellExe();
                    psi.Arguments = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" + scriptPath + "\"";
                }
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.StandardOutputEncoding = Encoding.UTF8;
                psi.StandardErrorEncoding = Encoding.UTF8;

                System.Diagnostics.Process proc = new System.Diagnostics.Process();
                proc.StartInfo = psi;
                StringBuilder outSb = new StringBuilder();
                StringBuilder errSb = new StringBuilder();
                try
                {
                    proc.Start();
                    Thread tOut = new Thread(delegate()
                    {
                        try { outSb.Append(proc.StandardOutput.ReadToEnd()); } catch { }
                    });
                    Thread tErr = new Thread(delegate()
                    {
                        try { errSb.Append(proc.StandardError.ReadToEnd()); } catch { }
                    });
                    tOut.IsBackground = true;
                    tErr.IsBackground = true;
                    tOut.Start();
                    tErr.Start();
                    if (!proc.WaitForExit(timeoutMs))
                    {
                        res.TimedOut = true;
                        try { proc.Kill(); } catch { }
                        try { proc.WaitForExit(1500); } catch { }
                    }
                    tOut.Join(1000);
                    tErr.Join(1000);
                    if (!res.TimedOut)
                    {
                        try { res.ExitCode = proc.ExitCode; } catch { }
                    }
                    res.RawOutput = outSb.ToString();
                    res.RawError = errSb.ToString();
                    ParseResult(res);
                }
                finally
                {
                    try { proc.Dispose(); } catch { }
                }
            }
            catch (Exception ex)
            {
                res.Error = ex.Message;
            }
            return res;
        }
    }

    internal static class AdrenoLog
    {
        public sealed class Telemetry
        {
            public bool Valid;
            public bool HasTemp;
            public bool HasFreq;
            public int TempC;
            public int FreqMhz;
            // v3.3.0.0 SE: GPU busy % from "busy=Z%" (latest line wins), ThrottleCount from throttle lines
            public int BusyPct = -1;
            public long ThrottleCount = 0;
        }

        private const string PrimaryPath = @"C:\Users\Public\adreno750.log";
        private const string FallbackPath = @"C:\Windows\Temp\adreno750.log";

        // v3.3.0.0 SE: tail-read ONLY the last 8192 bytes (<0.2ms, bounded IO).
        // Kernel formats (drivers/Adreno750):
        //   hw: devfreq ondemand opp 1(310MHz)->11(903MHz) busy=72% sub=5/50ms Tgpu=47C ...
        //   hw: devfreq simple_ondemand busy=15% Tgpu=41C cool=0 -> opp=11 (903MHz)
        //   hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=45C ...
        private static readonly Regex TempRx = new Regex(@"Tgpu\s*=\s*(-?\d+)\s*C", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex TempMilliRx = new Regex(@"Tgpu\s*=\s*(-?\d+)\s*mC", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex BusyRx = new Regex(@"busy\s*=\s*(\d+)\s*%", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex FreqArrowParenRx = new Regex(@"->\s*\d+\s*\((\d+)\s*MHz\)", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex FreqThrottleRx = new Regex(@"->\s*opp=\d+\s*\((\d+)\s*MHz\)", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex FreqInactiveRx = new Regex(@"->\s*(\d+)\s*MHz", RegexOptions.Compiled | RegexOptions.IgnoreCase);
        private static readonly Regex FreqAnyRx = new Regex(@"(\d{3,4})\s*MHz", RegexOptions.Compiled | RegexOptions.IgnoreCase);

        private static long s_lastLen = -1;
        private static long s_lastTicks = 0;
        private static Telemetry s_cached = new Telemetry();

        public static Telemetry ReadTail()
        {
            try
            {
                string path = PrimaryPath;
                if (!File.Exists(path))
                {
                    path = FallbackPath;
                    if (!File.Exists(path))
                    {
                        s_lastLen = -1;
                        return new Telemetry();
                    }
                }
                FileInfo fi = new FileInfo(path);
                long len = fi.Length;
                long ticks = fi.LastWriteTimeUtc.Ticks;
                if (len == s_lastLen && ticks == s_lastTicks && s_cached != null && s_cached.Valid) return s_cached;

                int take = (int)Math.Min(len, 8192L);
                byte[] buf = new byte[take];
                int read = 0;
                using (FileStream fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                {
                    if (take > 0) fs.Seek(len - take, SeekOrigin.Begin);
                    while (read < take)
                    {
                        int n = fs.Read(buf, read, take - read);
                        if (n <= 0) break;
                        read += n;
                    }
                }
                if (read <= 0) return new Telemetry();

                string text = Encoding.ASCII.GetString(buf, 0, read);
                if (take < len)
                {
                    int nl = text.IndexOf('\n');
                    if (nl >= 0) text = text.Substring(nl + 1);
                }

                Telemetry t = new Telemetry();
                bool hasBusy = false;
                string[] lines = text.Split('\n');
                for (int i = 0; i < lines.Length; i++)
                {
                    string line = lines[i].Trim();
                    if (line.Length == 0) continue;

                    Match tmm = TempMilliRx.Match(line);
                    if (tmm.Success)
                    {
                        int mc;
                        if (int.TryParse(tmm.Groups[1].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out mc))
                        {
                            t.HasTemp = true;
                            t.TempC = mc / 1000;
                        }
                    }
                    else
                    {
                        Match tm = TempRx.Match(line);
                        if (tm.Success)
                        {
                            int temp;
                            if (int.TryParse(tm.Groups[1].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out temp))
                            {
                                t.HasTemp = true;
                                t.TempC = temp;
                            }
                        }
                    }

                    Match bm = BusyRx.Match(line);
                    if (bm.Success)
                    {
                        int busy;
                        if (int.TryParse(bm.Groups[1].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out busy))
                        {
                            if (busy < 0) busy = 0;
                            if (busy > 100) busy = 100;
                            t.BusyPct = busy;
                            hasBusy = true;
                        }
                    }
                    if (line.IndexOf("GPU inactive", StringComparison.OrdinalIgnoreCase) >= 0)
                    {
                        t.BusyPct = 0;
                        hasBusy = true;
                    }
                    if (line.IndexOf("throttle", StringComparison.OrdinalIgnoreCase) >= 0)
                    {
                        t.ThrottleCount++;
                    }

                    if (line.IndexOf("devfreq", StringComparison.OrdinalIgnoreCase) >= 0 ||
                        line.IndexOf("inactive", StringComparison.OrdinalIgnoreCase) >= 0 ||
                        line.IndexOf("thermal throttle", StringComparison.OrdinalIgnoreCase) >= 0)
                    {
                        Match fm = FreqArrowParenRx.Match(line);
                        if (!fm.Success) fm = FreqThrottleRx.Match(line);
                        if (!fm.Success) fm = FreqInactiveRx.Match(line);
                        if (!fm.Success) fm = FreqAnyRx.Match(line);
                        if (fm.Success)
                        {
                            int mhz;
                            if (int.TryParse(fm.Groups[1].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out mhz))
                            {
                                t.HasFreq = true;
                                t.FreqMhz = mhz;
                            }
                        }
                    }
                }
                if (!hasBusy) t.BusyPct = -1;
                t.Valid = t.HasTemp || t.HasFreq || t.BusyPct >= 0;
                s_lastLen = len;
                s_lastTicks = ticks;
                s_cached = t;
                return t;
            }
            catch
            {
                if (s_cached != null && s_cached.Valid) return s_cached;
                return new Telemetry();
            }
        }
    }

    internal static class SensorHub
    {
        private const ushort AlsVendorId = 0x2717;
        private const ushort AlsProductId = 0x5854;
        private const string SensorLogPath = @"C:\Users\Public\caihong_sensors.log";
        private const string SensorStateKey = @"SYSTEM\CurrentControlSet\Services\QcomSensors\State";

        private static readonly object Sync = new object();
        private static readonly Regex AlsLogRx = new Regex(@"ALS_IPC_LIVE:\s*lux=(\d+)", RegexOptions.Compiled);
        private static string s_hidPath;
        private static DateTime s_lastSearch = DateTime.MinValue;
        private static long s_logLastLen = -1;
        private static long s_logLastTicks = 0;
        private static int s_logLastLux = -1;

        public static int ReadLux(out string source)
        {
            source = "\u4e0d\u53ef\u7528";
            int hid = ReadFromHid();
            if (hid >= 0)
            {
                source = "QcomSensors HID";
                return hid;
            }
            int reg = ReadFromRegistry();
            if (reg >= 0)
            {
                source = "QcomSensors State";
                return reg;
            }
            int log = ReadFromLog();
            if (log >= 0)
            {
                source = "QcomSensors \u65e5\u5fd7";
                return log;
            }
            return -1;
        }

        private static int ReadFromHid()
        {
            lock (Sync)
            {
                if (s_hidPath == null)
                {
                    if ((DateTime.UtcNow - s_lastSearch).TotalMilliseconds < 8000.0) return -1;
                    s_lastSearch = DateTime.UtcNow;
                    s_hidPath = FindAlsDevicePath();
                    if (s_hidPath == null) return -1;
                }
                int lux = TryReadPath(s_hidPath);
                if (lux >= 0) return lux;

                // Stale path: rediscover once, then back off for 8 seconds.
                s_hidPath = null;
                s_lastSearch = DateTime.UtcNow;
                string p = FindAlsDevicePath();
                if (p != null)
                {
                    int lux2 = TryReadPath(p);
                    if (lux2 >= 0)
                    {
                        s_hidPath = p;
                        return lux2;
                    }
                }
                s_lastSearch = DateTime.UtcNow;
                return -1;
            }
        }

        private static int TryReadPath(string path)
        {
            IntPtr h = Native.CreateFileW(path, 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
            if (h == new IntPtr(-1) || h == IntPtr.Zero) return -1;
            try { return TryReadHandle(h); }
            finally { Native.CloseHandle(h); }
        }

        private static int TryReadHandle(IntPtr h)
        {
            try
            {
                // QcomSensors ALS_INPUT (packed, 7 bytes):
                //   report_id (1), sensor_state (2=Ready), sensor_event (4=DataUpdated),
                //   uint32 illuminance_lux (little-endian)
                byte[] buf = new byte[7];
                buf[0] = 1;
                if (!Native.HidD_GetInputReport(h, buf, buf.Length)) return -1;
                if (buf[0] != 1) return -1;
                int lux = (int)buf[3] | ((int)buf[4] << 8) | ((int)buf[5] << 16) | ((int)buf[6] << 24);
                if (lux < 0 || lux > 200000) return -1;
                return lux;
            }
            catch { return -1; }
        }

        private static string FindAlsDevicePath()
        {
            IntPtr set = IntPtr.Zero;
            try
            {
                Guid hidGuid;
                Native.HidD_GetHidGuid(out hidGuid);
                set = Native.SetupDiGetClassDevsW(ref hidGuid, IntPtr.Zero, IntPtr.Zero, 0x12u);
                if (set == IntPtr.Zero || set == new IntPtr(-1)) return null;
                for (uint i = 0; i < 64u; i++)
                {
                    SP_DEVICE_INTERFACE_DATA did = new SP_DEVICE_INTERFACE_DATA();
                    did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVICE_INTERFACE_DATA));
                    if (!Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref hidGuid, i, ref did)) break;
                    string path = GetInterfacePath(set, ref did);
                    if (path == null) continue;
                    IntPtr h = Native.CreateFileW(path, 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
                    if (h == new IntPtr(-1) || h == IntPtr.Zero) continue;
                    try
                    {
                        HIDD_ATTRIBUTES attr = new HIDD_ATTRIBUTES();
                        attr.Size = (uint)Marshal.SizeOf(typeof(HIDD_ATTRIBUTES));
                        if (!Native.HidD_GetAttributes(h, ref attr)) continue;
                        if (attr.VendorID != AlsVendorId || attr.ProductID != AlsProductId) continue;
                        if (TryReadHandle(h) >= 0) return path;
                    }
                    finally
                    {
                        Native.CloseHandle(h);
                    }
                }
            }
            catch { }
            finally
            {
                if (set != IntPtr.Zero && set != new IntPtr(-1)) { try { Native.SetupDiDestroyDeviceInfoList(set); } catch { } }
            }
            return null;
        }

        private static string GetInterfacePath(IntPtr set, ref SP_DEVICE_INTERFACE_DATA did)
        {
            const int cap = 2048;
            IntPtr buf = Marshal.AllocHGlobal(cap);
            try
            {
                for (int i = 0; i + 8 <= cap; i += 8) Marshal.WriteInt64(buf, i, 0L);
                int cb = IntPtr.Size == 8 ? 8 : 6;
                Marshal.WriteInt32(buf, cb);
                int needed;
                if (!Native.SetupDiGetDeviceInterfaceDetailW(set, ref did, buf, cap, out needed, IntPtr.Zero)) return null;
                return Marshal.PtrToStringUni(new IntPtr(buf.ToInt64() + 4));
            }
            catch { return null; }
            finally { Marshal.FreeHGlobal(buf); }
        }

        private static int ReadFromRegistry()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(SensorStateKey, false))
                {
                    if (k == null) return -1;
                    string[] names = { "AlsLux", "AmbientLux", "Illuminance", "Lux" };
                    for (int i = 0; i < names.Length; i++)
                    {
                        object v = k.GetValue(names[i]);
                        if (v != null)
                        {
                            int lux = Utils.RegToInt(v, -1);
                            if (lux >= 0) return lux;
                        }
                    }
                }
            }
            catch { }
            return -1;
        }

        private static int ReadFromLog()
        {
            try
            {
                if (!File.Exists(SensorLogPath)) return -1;
                FileInfo fi = new FileInfo(SensorLogPath);
                long len = fi.Length;
                long ticks = fi.LastWriteTimeUtc.Ticks;
                if (len == s_logLastLen && ticks == s_logLastTicks) return s_logLastLux;

                int take = (int)Math.Min(len, 16384L);
                byte[] buf = new byte[take];
                int read = 0;
                using (FileStream fs = new FileStream(SensorLogPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                {
                    if (take > 0) fs.Seek(len - take, SeekOrigin.Begin);
                    while (read < take)
                    {
                        int n = fs.Read(buf, read, take - read);
                        if (n <= 0) break;
                        read += n;
                    }
                }
                int last = -1;
                if (read > 0)
                {
                    string text = Encoding.ASCII.GetString(buf, 0, read);
                    MatchCollection mc = AlsLogRx.Matches(text);
                    if (mc.Count > 0)
                    {
                        Match m = mc[mc.Count - 1];
                        int.TryParse(m.Groups[1].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out last);
                    }
                }
                s_logLastLen = len;
                s_logLastTicks = ticks;
                s_logLastLux = last;
                return last;
            }
            catch { return -1; }
        }
    }

    // =========================================================================
    // Zero-latency BLE Touchpad -> CaihongPogo Certified Win11 PTP Bridge
    // -------------------------------------------------------------------------
    // Detached OnePlus Pad Pro keyboard touchpad (BLE HID collection COL03,
    // VID_22D9&PID_3869 / 7c6cf0aed8eb, UsagePage 0x000D Usage 0x0005,
    // InLen 28) is parsed with HidP_GetUsages / HidP_GetUsageValue and
    // injected into CaihongPogo v1.2.4.0's certified Win11 PTP output
    // collection COL08 (CAIH0004, UsagePage 0xFF00 Usage 0x01, OutLen 34,
    // Report ID 11). Runs as a dedicated AboveNormal background thread and
    // stays idle (handles closed, 350 ms sleep) while PogoAttached != 0.
    // =========================================================================

    internal static class BleTouchpadBridge
    {
        public const string BridgeLogPath = @"C:\WinCaihong\CaihongControlCenter.log";
        private const string PogoStateKey = @"SYSTEM\CurrentControlSet\Services\CaihongPogo\State";

        private const uint DIGCF_PRESENT = 0x00000002u;
        private const uint DIGCF_DEVICEINTERFACE = 0x00000010u;
        private const uint HID_ENUM_FLAGS = DIGCF_PRESENT | DIGCF_DEVICEINTERFACE;

        private const int HIDP_REPORT_TYPE_INPUT = 0;
        private const int HIDP_STATUS_SUCCESS = 0x00110000;
        private const int RID_BLE_PTP_INJECT = 11;
        private const int BLE_PTP_INJECT_LEN = 34;

        private const ushort USAGE_PAGE_GENERIC_DESKTOP = 0x0001;
        private const ushort USAGE_PAGE_BUTTON = 0x0009;
        private const ushort USAGE_PAGE_DIGITIZER = 0x000D;
        private const ushort USAGE_PAGE_VENDOR = 0xFF00;

        private const ushort USAGE_TOUCHPAD = 0x0005;
        private const ushort USAGE_X = 0x0030;
        private const ushort USAGE_Y = 0x0031;
        private const ushort USAGE_TIP_SWITCH = 0x0042;
        private const ushort USAGE_CONFIDENCE = 0x0047;
        private const ushort USAGE_CONTACT_ID = 0x0051;
        private const ushort USAGE_CONTACT_COUNT = 0x0054;

        private const int MAX_TOUCH_SLOTS = 5;
        private const int MAX_RAW_X = 2764;
        private const int MAX_RAW_Y = 1630;
        private const int MAX_PACKET_LOGS = 5;
        private const long BRIDGE_LOG_MAX_BYTES = 524288L;

        private static readonly object ThreadSync = new object();
        private static readonly object LogSync = new object();

        private static volatile bool s_stopRequested = false;
        private static Thread s_thread = null;

        // Read-only status snapshot (diagnostics)
        private static volatile bool s_active = false;
        private static volatile bool s_sourceOpen = false;
        private static volatile bool s_sinkOpen = false;
        private static volatile int s_inLen = 0;
        private static long s_packetCount = 0;
        private static long s_injectCount = 0;
        private static string s_sourcePath = "";
        private static string s_sinkPath = "";
        private static string s_writeMethod = "";

        // Thread-safe live telemetry (tray menu + diagnostics export)
        private static volatile bool s_isBridging = false;
        private static long s_forwardedFrames = 0;
        private static long s_lastPacketTick = 0;
        private static string s_lastError = "";

        public static bool Running { get { return s_thread != null && !s_stopRequested; } }
        public static bool Active { get { return s_active; } }
        public static bool SourceOpen { get { return s_sourceOpen; } }
        public static bool SinkOpen { get { return s_sinkOpen; } }
        public static int SourceInLen { get { return s_inLen; } }
        public static long PacketCount { get { return s_packetCount; } }
        public static long InjectCount { get { return s_injectCount; } }
        public static string WriteMethod { get { return s_writeMethod; } }
        public static bool IsBridging { get { return s_isBridging; } }
        public static long ForwardedFrames { get { return Interlocked.Read(ref s_forwardedFrames); } }
        public static long LastPacketTick { get { return Interlocked.Read(ref s_lastPacketTick); } }
        public static string LastError { get { return Interlocked.CompareExchange(ref s_lastError, null, null) ?? ""; } }
        public static string LastErrorText { get { return LastError; } }
        public static string SourcePath { get { return s_sourcePath; } }
        public static string SinkPath { get { return s_sinkPath; } }

        private static void SetLastError(string msg)
        {
            Interlocked.Exchange(ref s_lastError, msg ?? "");
        }

        public static void Start()
        {
            lock (ThreadSync)
            {
                if (s_thread != null) return;
                s_stopRequested = false;
                s_isBridging = false;
                Thread t = new Thread(BridgeThreadProc);
                t.IsBackground = true;
                t.Priority = ThreadPriority.AboveNormal;
                t.Name = "CaihongBleTouchpadBridge";
                s_thread = t;
                try { t.Start(); }
                catch (Exception ex) { s_thread = null; Log("BLE_TP: Start failed: " + ex.Message); }
            }
        }

        public static void Stop()
        {
            s_stopRequested = true;
            Thread t;
            lock (ThreadSync) { t = s_thread; }
            if (t != null)
            {
                try
                {
                    if (!t.Join(1800)) Log("BLE_TP: Stop join timeout (background thread will exit at process teardown)");
                }
                catch { }
            }
            lock (ThreadSync)
            {
                if (s_thread != null && !s_thread.IsAlive) s_thread = null;
            }
            s_active = false;
            s_isBridging = false;
        }

        private static void Log(string msg)
        {
            try
            {
                string line = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture) + " " + msg + Environment.NewLine;
                lock (LogSync)
                {
                    try
                    {
                        string dir = Path.GetDirectoryName(BridgeLogPath);
                        if (!string.IsNullOrEmpty(dir) && !Directory.Exists(dir)) Directory.CreateDirectory(dir);
                        FileInfo fi = new FileInfo(BridgeLogPath);
                        if (fi.Exists && fi.Length > BRIDGE_LOG_MAX_BYTES)
                        {
                            try { File.Delete(BridgeLogPath); } catch { }
                        }
                        File.AppendAllText(BridgeLogPath, line, Encoding.UTF8);
                    }
                    catch { }
                }
            }
            catch { }
        }

        private static bool IsPogoAttached()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(PogoStateKey, false))
                {
                    if (k == null) return false;
                    object v = k.GetValue("PogoAttached");
                    if (v == null) return false;
                    return Utils.RegToInt(v, 0) != 0;
                }
            }
            catch { return false; }
        }

        // ------------------------------------------------------------------ HID discovery

        private static void DiscoverDevices(out string srcPath, out int srcInLen, out string sinkPath)
        {
            srcPath = null;
            srcInLen = 0;
            sinkPath = null;
            List<string> paths = EnumerateHidPaths();
            for (int i = 0; i < paths.Count; i++)
            {
                string p = paths[i];
                if (string.IsNullOrEmpty(p)) continue;
                string low = p.ToLowerInvariant();
                bool maybeSrc = low.Contains("22d9") && (low.Contains("3869") || low.Contains("7c6cf0aed8eb"));
                bool maybeSink = low.Contains("caih0004");
                if (!maybeSrc && !maybeSink) continue;
                ushort up;
                ushort us;
                ushort il;
                ushort ol;
                if (!ProbeCaps(p, out up, out us, out il, out ol)) continue;
                if (srcPath == null && maybeSrc && up == USAGE_PAGE_DIGITIZER && us == USAGE_TOUCHPAD && il >= 20)
                {
                    srcPath = p;
                    srcInLen = (int)il;
                }
                if (sinkPath == null && maybeSink && up == USAGE_PAGE_VENDOR && us == 0x0001 && ol >= BLE_PTP_INJECT_LEN)
                {
                    sinkPath = p;
                }
                if (srcPath != null && sinkPath != null) break;
            }
        }

        private static List<string> EnumerateHidPaths()
        {
            List<string> list = new List<string>();
            IntPtr set = IntPtr.Zero;
            try
            {
                Guid hidGuid;
                Native.HidD_GetHidGuid(out hidGuid);
                set = Native.SetupDiGetClassDevsW(ref hidGuid, IntPtr.Zero, IntPtr.Zero, HID_ENUM_FLAGS);
                if (set == IntPtr.Zero || set == new IntPtr(-1)) return list;
                for (uint i = 0; i < 128u; i++)
                {
                    SP_DEVICE_INTERFACE_DATA did = new SP_DEVICE_INTERFACE_DATA();
                    did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVICE_INTERFACE_DATA));
                    if (!Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref hidGuid, i, ref did)) break;
                    string path = GetInterfacePath(set, ref did);
                    if (!string.IsNullOrEmpty(path)) list.Add(path);
                }
            }
            catch { }
            finally
            {
                if (set != IntPtr.Zero && set != new IntPtr(-1))
                {
                    try { Native.SetupDiDestroyDeviceInfoList(set); } catch { }
                }
            }
            return list;
        }

        private static string GetInterfacePath(IntPtr set, ref SP_DEVICE_INTERFACE_DATA did)
        {
            const int cap = 2048;
            IntPtr buf = Marshal.AllocHGlobal(cap);
            try
            {
                for (int i = 0; i + 8 <= cap; i += 8) Marshal.WriteInt64(buf, i, 0L);
                int cb = IntPtr.Size == 8 ? 8 : 6;
                Marshal.WriteInt32(buf, cb);
                int needed;
                if (!Native.SetupDiGetDeviceInterfaceDetailW(set, ref did, buf, cap, out needed, IntPtr.Zero)) return null;
                return Marshal.PtrToStringUni(new IntPtr(buf.ToInt64() + 4));
            }
            catch { return null; }
            finally { Marshal.FreeHGlobal(buf); }
        }

        private static bool ProbeCaps(string path, out ushort usagePage, out ushort usage, out ushort inLen, out ushort outLen)
        {
            usagePage = 0;
            usage = 0;
            inLen = 0;
            outLen = 0;
            IntPtr h = Native.CreateFileW(path, 0u, Native.FILE_SHARE_READ_WRITE, IntPtr.Zero, Native.OPEN_EXISTING, 0u, IntPtr.Zero);
            if (h == IntPtr.Zero || h == new IntPtr(-1)) return false;
            IntPtr prep = IntPtr.Zero;
            try
            {
                if (!Native.HidD_GetPreparsedData(h, out prep) || prep == IntPtr.Zero) return false;
                HIDP_CAPS caps;
                if (Native.HidP_GetCaps(prep, out caps) != HIDP_STATUS_SUCCESS) return false;
                usagePage = caps.UsagePage;
                usage = caps.Usage;
                inLen = caps.InputReportByteLength;
                outLen = caps.OutputReportByteLength;
                return true;
            }
            catch { return false; }
            finally
            {
                if (prep != IntPtr.Zero) { try { Native.HidD_FreePreparsedData(prep); } catch { } }
                try { Native.CloseHandle(h); } catch { }
            }
        }

        // ------------------------------------------------------------------ bridge thread

        private static void BridgeThreadProc()
        {
            Log("BLE_TP: bridge thread started (priority=AboveNormal)");
            IntPtr srcHandle = IntPtr.Zero;
            IntPtr sinkHandle = IntPtr.Zero;
            IntPtr prep = IntPtr.Zero;
            IntPtr readEvent = IntPtr.Zero;
            IntPtr inPtr = IntPtr.Zero;
            int inBufCap = 0;
            int inLen = 0;
            byte[] outBuf = new byte[BLE_PTP_INJECT_LEN];
            byte[] logCopy = new byte[256];
            ushort[] usageList = new ushort[16];
            OVERLAPPED ov = new OVERLAPPED();
            bool readPending = false;
            long packetSeq = 0;
            long injectSeq = 0;
            int loggedPackets = 0;
            int lastSendVia = 0;
            int consecutiveSendFails = 0;
            DateTime lastDiscoverUtc = DateTime.MinValue;
            bool loggedMissing = false;
            bool loggedPaused = false;

            try
            {
                readEvent = Native.CreateEventW(IntPtr.Zero, true, false, null);
                if (readEvent == IntPtr.Zero)
                {
                    Log("BLE_TP: CreateEventW failed err=" + Marshal.GetLastWin32Error());
                    return;
                }

                while (!s_stopRequested)
                {
                    if (IsPogoAttached())
                    {
                        if (srcHandle != IntPtr.Zero || sinkHandle != IntPtr.Zero)
                        {
                            if (!loggedPaused)
                            {
                                Log("BLE_TP: PogoAttached=1 -> pausing bridge, closing handles");
                                loggedPaused = true;
                            }
                            CloseAllDevices(ref srcHandle, ref sinkHandle, ref prep, readEvent, ref ov, ref readPending, outBuf);
                            ClearStatus();
                        }
                        loggedMissing = false;
                        s_active = false;
                        s_isBridging = false;
                        Thread.Sleep(350);
                        continue;
                    }
                    loggedPaused = false;

                    if (srcHandle == IntPtr.Zero || sinkHandle == IntPtr.Zero || prep == IntPtr.Zero)
                    {
                        s_active = false;
                        s_isBridging = false;
                        double sinceDiscoverMs = (DateTime.UtcNow - lastDiscoverUtc).TotalMilliseconds;
                        if (sinceDiscoverMs < 800.0)
                        {
                            Thread.Sleep(150);
                            continue;
                        }
                        lastDiscoverUtc = DateTime.UtcNow;

                        string foundSrc;
                        int foundInLen;
                        string foundSink;
                        DiscoverDevices(out foundSrc, out foundInLen, out foundSink);

                        if (srcHandle == IntPtr.Zero && foundSrc != null)
                        {
                            IntPtr h = Native.CreateFileW(foundSrc, Native.GENERIC_READ, Native.FILE_SHARE_READ_WRITE, IntPtr.Zero, Native.OPEN_EXISTING, Native.FILE_FLAG_OVERLAPPED, IntPtr.Zero);
                            if (h != IntPtr.Zero && h != new IntPtr(-1))
                            {
                                IntPtr p = IntPtr.Zero;
                                if (Native.HidD_GetPreparsedData(h, out p) && p != IntPtr.Zero)
                                {
                                    if (foundInLen < 8) foundInLen = 8;
                                    if (foundInLen > 4096) foundInLen = 4096;
                                    if (inPtr == IntPtr.Zero || inBufCap < foundInLen)
                                    {
                                        if (inPtr != IntPtr.Zero) { try { Marshal.FreeHGlobal(inPtr); } catch { } inPtr = IntPtr.Zero; inBufCap = 0; }
                                        inPtr = Marshal.AllocHGlobal(foundInLen);
                                        inBufCap = foundInLen;
                                    }
                                    inLen = foundInLen;
                                    prep = p;
                                    srcHandle = h;
                                    bool nb = Native.HidD_SetNumInputBuffers(srcHandle, 64u);
                                    int nbErr = nb ? 0 : Marshal.GetLastWin32Error();
                                    HIDP_CAPS oc;
                                    int ocRc = Native.HidP_GetCaps(prep, out oc);
                                    string capText = (ocRc == HIDP_STATUS_SUCCESS)
                                        ? ("UP=0x" + oc.UsagePage.ToString("X4", CultureInfo.InvariantCulture) + " U=0x" + oc.Usage.ToString("X4", CultureInfo.InvariantCulture) + " InLen=" + oc.InputReportByteLength + " LC=" + oc.NumberLinkCollectionNodes)
                                        : ("rc=0x" + ocRc.ToString("X8", CultureInfo.InvariantCulture));
                                    s_sourcePath = foundSrc;
                                    s_sourceOpen = true;
                                    s_inLen = inLen;
                                    SetLastError("");
                                    loggedMissing = false;
                                    Log("BLE_TP: source opened: " + foundSrc + " (InLen=" + inLen + ", HidD_SetNumInputBuffers(64)=" + (nb ? "ok" : "fail:" + nbErr) + ", caps " + capText + ")");
                                }
                                else
                                {
                                    int perr = Marshal.GetLastWin32Error();
                                    SetLastError("src preparsed err=" + perr);
                                    Log("BLE_TP: HidD_GetPreparsedData failed on " + foundSrc + " err=" + perr);
                                    Native.CloseHandle(h);
                                }
                            }
                            else
                            {
                                int cerr = Marshal.GetLastWin32Error();
                                SetLastError("src open err=" + cerr);
                                Log("BLE_TP: source CreateFile failed on " + foundSrc + " err=" + cerr);
                            }
                        }

                        if (sinkHandle == IntPtr.Zero && foundSink != null)
                        {
                            IntPtr sh = Native.CreateFileW(foundSink, Native.GENERIC_WRITE, Native.FILE_SHARE_READ_WRITE, IntPtr.Zero, Native.OPEN_EXISTING, 0u, IntPtr.Zero);
                            if (sh != IntPtr.Zero && sh != new IntPtr(-1))
                            {
                                sinkHandle = sh;
                                s_sinkPath = foundSink;
                                s_sinkOpen = true;
                                lastSendVia = 0;
                                consecutiveSendFails = 0;
                                SetLastError("");
                                Log("BLE_TP: sink opened: " + foundSink);
                            }
                            else
                            {
                                int serr = Marshal.GetLastWin32Error();
                                SetLastError("sink open err=" + serr);
                                Log("BLE_TP: sink CreateFile failed on " + foundSink + " err=" + serr);
                            }
                        }

                        if (srcHandle == IntPtr.Zero || sinkHandle == IntPtr.Zero || prep == IntPtr.Zero)
                        {
                            if (!loggedMissing)
                            {
                                Log("BLE_TP: waiting for HID devices (source=" + (srcHandle != IntPtr.Zero ? "ok" : "waiting") + ", sink=" + (sinkHandle != IntPtr.Zero ? "ok" : "waiting") + ")");
                                loggedMissing = true;
                            }
                            s_isBridging = false;
                            Thread.Sleep(150);
                            continue;
                        }
                    }
                    if (inPtr == IntPtr.Zero) { s_isBridging = false; Thread.Sleep(150); continue; }
                    s_isBridging = true;

                    if (!readPending)
                    {
                        Native.ResetEvent(readEvent);
                        ov.Internal = IntPtr.Zero;
                        ov.InternalHigh = IntPtr.Zero;
                        ov.Offset = 0u;
                        ov.OffsetHigh = 0u;
                        ov.hEvent = readEvent;
                        bool started = Native.ReadFile(srcHandle, inPtr, (uint)inLen, IntPtr.Zero, ref ov);
                        if (started)
                        {
                            // Completed synchronously despite FILE_FLAG_OVERLAPPED (rare)
                            uint gotSync = 0u;
                            bool syncOk = Native.GetOverlappedResult(srcHandle, ref ov, out gotSync, false);
                            if (syncOk && gotSync > 0u)
                            {
                                int syncLen = (int)gotSync;
                                if (syncLen > inLen) syncLen = inLen;
                                s_active = true;
                                packetSeq++;
                                s_packetCount = packetSeq;
                                ProcessReport(sinkHandle, prep, inPtr, syncLen, outBuf, usageList, logCopy, ref loggedPackets, ref lastSendVia, ref consecutiveSendFails);
                                injectSeq++;
                                s_injectCount = injectSeq;
                                if (consecutiveSendFails >= 8)
                                {
                                    Log("BLE_TP: sink write failed " + consecutiveSendFails + "x in a row -> closing sink handle for rediscovery");
                                    CloseSinkOnly(ref sinkHandle);
                                    consecutiveSendFails = 0;
                                }
                            }
                            continue;
                        }
                        int rerr = Marshal.GetLastWin32Error();
                        if (rerr != Native.ERROR_IO_PENDING)
                        {
                            SetLastError("ReadFile err=" + rerr);
                            Log("BLE_TP: ReadFile immediate error err=" + rerr + " -> reopening source");
                            if (sinkHandle != IntPtr.Zero) SendLiftAll(sinkHandle, outBuf);
                            CloseSourceOnly(ref srcHandle, ref prep, readEvent, ref ov, ref readPending);
                            s_active = false;
                            Thread.Sleep(150);
                            continue;
                        }
                        readPending = true;
                    }

                    uint wait = Native.WaitForSingleObject(readEvent, 300u);
                    if (wait == Native.WAIT_OBJECT_0)
                    {
                        uint bytesRead = 0u;
                        bool completed = Native.GetOverlappedResult(srcHandle, ref ov, out bytesRead, false);
                        readPending = false;
                        if (!completed)
                        {
                            int gerr = Marshal.GetLastWin32Error();
                            if (s_stopRequested) break;
                            SetLastError("GetOverlappedResult err=" + gerr);
                            Log("BLE_TP: GetOverlappedResult failed err=" + gerr + " -> reopening source");
                            if (sinkHandle != IntPtr.Zero) SendLiftAll(sinkHandle, outBuf);
                            CloseSourceOnly(ref srcHandle, ref prep, readEvent, ref ov, ref readPending);
                            s_active = false;
                            Thread.Sleep(150);
                            continue;
                        }
                        if (bytesRead == 0u) continue;
                        int reportLen = (int)bytesRead;
                        if (reportLen > inLen) reportLen = inLen;
                        s_active = true;
                        packetSeq++;
                        s_packetCount = packetSeq;
                        ProcessReport(sinkHandle, prep, inPtr, reportLen, outBuf, usageList, logCopy, ref loggedPackets, ref lastSendVia, ref consecutiveSendFails);
                        injectSeq++;
                        s_injectCount = injectSeq;
                        if (consecutiveSendFails >= 8)
                        {
                            Log("BLE_TP: sink write failed " + consecutiveSendFails + "x in a row -> closing sink handle for rediscovery");
                            CloseSinkOnly(ref sinkHandle);
                            consecutiveSendFails = 0;
                        }
                    }
                    else if (wait == Native.WAIT_TIMEOUT)
                    {
                        // 300 ms wakeup: loop re-checks s_stopRequested and PogoAttached
                    }
                    else
                    {
                        int werr = Marshal.GetLastWin32Error();
                        SetLastError("WaitForSingleObject ret=" + wait + " err=" + werr);
                        Log("BLE_TP: WaitForSingleObject failed ret=" + wait + " err=" + werr + " -> reopening source");
                        if (sinkHandle != IntPtr.Zero) SendLiftAll(sinkHandle, outBuf);
                        CloseSourceOnly(ref srcHandle, ref prep, readEvent, ref ov, ref readPending);
                        s_active = false;
                        Thread.Sleep(150);
                    }
                }
            }
            catch (Exception ex)
            {
                SetLastError(ex.Message);
                Log("BLE_TP: bridge thread exception: " + ex.ToString());
            }
            finally
            {
                CloseAllDevices(ref srcHandle, ref sinkHandle, ref prep, readEvent, ref ov, ref readPending, outBuf);
                if (inPtr != IntPtr.Zero) { try { Marshal.FreeHGlobal(inPtr); } catch { } inPtr = IntPtr.Zero; }
                if (readEvent != IntPtr.Zero) { try { Native.CloseHandle(readEvent); } catch { } readEvent = IntPtr.Zero; }
                ClearStatus();
                Log("BLE_TP: bridge thread stopped (packets=" + packetSeq + ", injected=" + injectSeq + ")");
            }
        }

        // ------------------------------------------------------------------ report parser / injector

        private static void ProcessReport(IntPtr sinkHandle, IntPtr prep, IntPtr inPtr, int reportLen, byte[] outBuf, ushort[] usageList, byte[] logCopy, ref int loggedPackets, ref int lastSendVia, ref int consecutiveSendFails)
        {
            for (int bi = 0; bi < BLE_PTP_INJECT_LEN; bi++) outBuf[bi] = 0;
            outBuf[0] = (byte)RID_BLE_PTP_INJECT;

            // Mouse / touchpad buttons: UsagePage 0x0009, top-level LinkCollection 0
            int btnMask = 0;
            uint btnLen = (uint)usageList.Length;
            int btnRc = Native.HidP_GetUsages(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_BUTTON, 0, usageList, ref btnLen, prep, inPtr, (uint)reportLen);
            if (btnRc == HIDP_STATUS_SUCCESS)
            {
                int bn = (int)btnLen;
                if (bn > usageList.Length) bn = usageList.Length;
                for (int i = 0; i < bn; i++)
                {
                    if (usageList[i] == 1) btnMask |= 1;
                    else if (usageList[i] == 2) btnMask |= 2;
                }
            }

            // Diagnostic ContactCount (digitizer page, top-level LinkCollection 0)
            uint contactCount = 0u;
            bool hasCc = Native.HidP_GetUsageValue(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_DIGITIZER, 0, USAGE_CONTACT_COUNT, out contactCount, prep, inPtr, (uint)reportLen) == HIDP_STATUS_SUCCESS;

            int activeCount = 0;
            bool logThis = loggedPackets < MAX_PACKET_LOGS;
            StringBuilder slotText = logThis ? new StringBuilder() : null;
            int fingerRcFirst = 0;
            int tipUsages = 0;

            for (ushort lc = 1; lc <= (ushort)MAX_TOUCH_SLOTS; lc++)
            {
                bool tip = false;
                bool conf = false;
                uint fLen = (uint)usageList.Length;
                int frc = Native.HidP_GetUsages(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_DIGITIZER, lc, usageList, ref fLen, prep, inPtr, (uint)reportLen);
                if (fingerRcFirst == 0) fingerRcFirst = frc;
                if (frc == HIDP_STATUS_SUCCESS)
                {
                    int fn = (int)fLen;
                    if (fn > usageList.Length) fn = usageList.Length;
                    for (int fi = 0; fi < fn; fi++)
                    {
                        if (usageList[fi] == USAGE_TIP_SWITCH) { tip = true; tipUsages++; }
                        else if (usageList[fi] == USAGE_CONFIDENCE) conf = true;
                    }
                }
                if (!tip) continue;

                uint cid = 0u;
                uint xv = 0u;
                uint yv = 0u;
                Native.HidP_GetUsageValue(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_DIGITIZER, lc, USAGE_CONTACT_ID, out cid, prep, inPtr, (uint)reportLen);
                bool gotX = Native.HidP_GetUsageValue(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_GENERIC_DESKTOP, lc, USAGE_X, out xv, prep, inPtr, (uint)reportLen) == HIDP_STATUS_SUCCESS;
                bool gotY = Native.HidP_GetUsageValue(HIDP_REPORT_TYPE_INPUT, USAGE_PAGE_GENERIC_DESKTOP, lc, USAGE_Y, out yv, prep, inPtr, (uint)reportLen) == HIDP_STATUS_SUCCESS;
                int x = gotX ? (int)xv : 0;
                int y = gotY ? (int)yv : 0;
                if (x < 0) x = 0;
                if (x > MAX_RAW_X) x = MAX_RAW_X;
                if (y < 0) y = 0;
                if (y > MAX_RAW_Y) y = MAX_RAW_Y;
                byte id = (byte)(cid & 0x0Fu);
                byte flags = (byte)((conf ? 1 : 0) | (tip ? 2 : 0));
                if (activeCount >= MAX_TOUCH_SLOTS) continue;
                int off = 4 + activeCount * 6;
                outBuf[off + 0] = id;
                outBuf[off + 1] = flags;
                outBuf[off + 2] = (byte)(x & 0xFF);
                outBuf[off + 3] = (byte)((x >> 8) & 0xFF);
                outBuf[off + 4] = (byte)(y & 0xFF);
                outBuf[off + 5] = (byte)((y >> 8) & 0xFF);
                activeCount++;
                if (slotText != null)
                {
                    if (slotText.Length > 0) slotText.Append(" | ");
                    slotText.Append("lc=").Append(lc);
                    slotText.Append(" id=").Append(id);
                    slotText.Append(" fl=").Append(flags);
                    slotText.Append(" x=").Append(x);
                    slotText.Append(" y=").Append(y);
                }
            }

            outBuf[1] = (byte)activeCount;
            outBuf[2] = (byte)btnMask;
            outBuf[3] = 0;

            if (logThis)
            {
                loggedPackets++;
                int copyLen = reportLen;
                if (copyLen > logCopy.Length) copyLen = logCopy.Length;
                Marshal.Copy(inPtr, logCopy, 0, copyLen);
                StringBuilder hex = new StringBuilder(copyLen * 2);
                for (int hi = 0; hi < copyLen; hi++) hex.Append(logCopy[hi].ToString("X2", CultureInfo.InvariantCulture));
                Log("BLE_TP_PKT #" + loggedPackets + " len=" + reportLen + " hex=" + hex.ToString()
                    + " -> cnt=" + activeCount + " btn=" + btnMask
                    + " cc=" + (hasCc ? contactCount.ToString(CultureInfo.InvariantCulture) : "?")
                    + " tip=" + tipUsages
                    + " rc[btn=0x" + btnRc.ToString("X8", CultureInfo.InvariantCulture) + ",f0=0x" + fingerRcFirst.ToString("X8", CultureInfo.InvariantCulture) + "]"
                    + ((slotText != null && slotText.Length > 0) ? " [" + slotText.ToString() + "]" : ""));
            }

            if (SendOutputPacket(sinkHandle, outBuf, ref lastSendVia))
            {
                consecutiveSendFails = 0;
                Interlocked.Increment(ref s_forwardedFrames);
                Interlocked.Exchange(ref s_lastPacketTick, DateTime.UtcNow.Ticks);
            }
            else
            {
                consecutiveSendFails++;
            }
        }

        private static bool SendOutputPacket(IntPtr sinkHandle, byte[] outBuf, ref int lastSendVia)
        {
            uint written = 0u;
            bool ok = Native.WriteFile(sinkHandle, outBuf, (uint)BLE_PTP_INJECT_LEN, out written, IntPtr.Zero);
            if (ok && written == (uint)BLE_PTP_INJECT_LEN)
            {
                if (lastSendVia != 1)
                {
                    lastSendVia = 1;
                    s_writeMethod = "WriteFile";
                    Log("BLE_TP: sink send method = WriteFile (first success, bytes=" + written + ")");
                }
                return true;
            }
            int wfErr = Marshal.GetLastWin32Error();
            bool ok2 = Native.HidD_SetOutputReport(sinkHandle, outBuf, BLE_PTP_INJECT_LEN);
            if (ok2)
            {
                if (lastSendVia != 2)
                {
                    lastSendVia = 2;
                    s_writeMethod = "HidD_SetOutputReport";
                    Log("BLE_TP: sink send method = HidD_SetOutputReport (WriteFile ok=" + ok + " bytes=" + written + " err=" + wfErr + ")");
                }
                return true;
            }
            int hoErr = Marshal.GetLastWin32Error();
            if (lastSendVia != 3)
            {
                lastSendVia = 3;
                s_writeMethod = "failed";
                Log("BLE_TP: sink send failed (WriteFile ok=" + ok + " bytes=" + written + " err=" + wfErr + ", HidD_SetOutputReport err=" + hoErr + ")");
            }
            return false;
        }

        private static void SendLiftAll(IntPtr sinkHandle, byte[] outBuf)
        {
            if (sinkHandle == IntPtr.Zero || sinkHandle == new IntPtr(-1)) return;
            try
            {
                for (int i = 0; i < BLE_PTP_INJECT_LEN; i++) outBuf[i] = 0;
                outBuf[0] = (byte)RID_BLE_PTP_INJECT;
                outBuf[1] = 0;
                outBuf[2] = 0;
                outBuf[3] = 1;
                uint written = 0u;
                bool ok = Native.WriteFile(sinkHandle, outBuf, (uint)BLE_PTP_INJECT_LEN, out written, IntPtr.Zero);
                if (!ok || written != (uint)BLE_PTP_INJECT_LEN)
                {
                    ok = Native.HidD_SetOutputReport(sinkHandle, outBuf, BLE_PTP_INJECT_LEN);
                }
                Log("BLE_TP: lift-all packet sent=" + (ok ? "ok" : "fail"));
            }
            catch { }
        }

        // ------------------------------------------------------------------ cleanup helpers

        private static void CancelPendingRead(ref IntPtr srcHandle, IntPtr readEvent, ref OVERLAPPED ov, ref bool readPending)
        {
            if (readPending && srcHandle != IntPtr.Zero && srcHandle != new IntPtr(-1) && readEvent != IntPtr.Zero)
            {
                try
                {
                    Native.CancelIoEx(srcHandle, ref ov);
                    Native.WaitForSingleObject(readEvent, 500u);
                    uint dummy = 0u;
                    Native.GetOverlappedResult(srcHandle, ref ov, out dummy, false);
                }
                catch { }
            }
            readPending = false;
        }

        private static void CloseSourceOnly(ref IntPtr srcHandle, ref IntPtr prep, IntPtr readEvent, ref OVERLAPPED ov, ref bool readPending)
        {
            CancelPendingRead(ref srcHandle, readEvent, ref ov, ref readPending);
            if (prep != IntPtr.Zero)
            {
                try { Native.HidD_FreePreparsedData(prep); } catch { }
                prep = IntPtr.Zero;
            }
            if (srcHandle != IntPtr.Zero && srcHandle != new IntPtr(-1))
            {
                try { Native.CloseHandle(srcHandle); } catch { }
            }
            srcHandle = IntPtr.Zero;
            s_sourceOpen = false;
            s_isBridging = false;
        }

        private static void CloseSinkOnly(ref IntPtr sinkHandle)
        {
            if (sinkHandle != IntPtr.Zero && sinkHandle != new IntPtr(-1))
            {
                try { Native.CloseHandle(sinkHandle); } catch { }
            }
            sinkHandle = IntPtr.Zero;
            s_sinkOpen = false;
            s_isBridging = false;
        }

        private static void CloseAllDevices(ref IntPtr srcHandle, ref IntPtr sinkHandle, ref IntPtr prep, IntPtr readEvent, ref OVERLAPPED ov, ref bool readPending, byte[] outBuf)
        {
            if (sinkHandle != IntPtr.Zero && sinkHandle != new IntPtr(-1)) SendLiftAll(sinkHandle, outBuf);
            CancelPendingRead(ref srcHandle, readEvent, ref ov, ref readPending);
            if (prep != IntPtr.Zero)
            {
                try { Native.HidD_FreePreparsedData(prep); } catch { }
                prep = IntPtr.Zero;
            }
            if (srcHandle != IntPtr.Zero && srcHandle != new IntPtr(-1))
            {
                try { Native.CloseHandle(srcHandle); } catch { }
            }
            srcHandle = IntPtr.Zero;
            CloseSinkOnly(ref sinkHandle);
            s_sourceOpen = false;
            s_sinkOpen = false;
            s_isBridging = false;
            readPending = false;
        }

        private static void ClearStatus()
        {
            s_sourceOpen = false;
            s_sinkOpen = false;
            s_inLen = 0;
            s_active = false;
            s_isBridging = false;
        }
    }

    // =========================================================================
    // Tray icon generator
    // =========================================================================

    internal static class IconFactory
    {
        // v3.7.3.0 SE: 3 dynamic taskbar tray icon states (battery-health ♥ badge)
        public const int HeartNormal = 0;
        public const int HeartArmed = 1;
        public const int HeartBypass = 2;

        public static Icon Create(bool pogoAttached)
        {
            return Create(pogoAttached, HeartNormal);
        }

        public static Icon Create(bool pogoAttached, int heartState)
        {
            try
            {
                int sz = 32;
                try
                {
                    Size si = SystemInformation.SmallIconSize;
                    if (si.Width >= 16 && si.Width <= 64) sz = si.Width;
                }
                catch { sz = 32; }

                using (Bitmap bmp = new Bitmap(sz, sz, System.Drawing.Imaging.PixelFormat.Format32bppArgb))
                using (Graphics g = Graphics.FromImage(bmp))
                {
                    g.Clear(Color.Transparent);
                    g.SmoothingMode = SmoothingMode.AntiAlias;
                    g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    float u = sz / 32f;

                    // tablet body
                    using (GraphicsPath body = Ui.RoundedPath(new RectangleF(4.5f * u, 4f * u, 23f * u, 17f * u), 4.2f * u))
                    using (SolidBrush bb = new SolidBrush(Color.FromArgb(32, 32, 38)))
                    using (Pen bp = new Pen(Color.FromArgb(235, 0, 40), 2.0f * u))
                    {
                        g.FillPath(bb, body);
                        g.DrawPath(bp, body);
                    }
                    // screen highlight
                    using (GraphicsPath scr = Ui.RoundedPath(new RectangleF(8.5f * u, 8f * u, 15f * u, 9f * u), 1.5f * u))
                    using (SolidBrush sb = new SolidBrush(Color.FromArgb(250, 250, 252)))
                    {
                        g.FillPath(sb, scr);
                    }
                    // keyboard bar
                    using (GraphicsPath kb = Ui.RoundedPath(new RectangleF(7f * u, 24f * u, 18f * u, 3.6f * u), 1.6f * u))
                    using (SolidBrush kbb = new SolidBrush(Color.FromArgb(210, 210, 218)))
                    {
                        g.FillPath(kbb, kb);
                    }
                    // status dot
                    Color dot = pogoAttached ? Color.FromArgb(74, 222, 158) : Color.FromArgb(90, 180, 255);
                    using (SolidBrush db = new SolidBrush(dot))
                    using (SolidBrush dout = new SolidBrush(Color.FromArgb(24, 24, 27)))
                    {
                        float dx = 21.5f * u;
                        float dy = 1.5f * u;
                        float dd = 8f * u;
                        g.FillEllipse(dout, dx - 1f * u, dy - 1f * u, dd + 2f * u, dd + 2f * u);
                        g.FillEllipse(db, dx, dy, dd, dd);
                    }
                    // v3.7.3.0 SE: bottom-right Heart (♥) battery-health-protection badge
                    if (heartState == HeartArmed || heartState == HeartBypass)
                    {
                        DrawHeartBadge(g, u, heartState);
                    }

                    IntPtr hIcon = bmp.GetHicon();
                    try
                    {
                        using (Icon tmp = Icon.FromHandle(hIcon))
                        {
                            return (Icon)tmp.Clone();
                        }
                    }
                    finally
                    {
                        // ALWAYS release the raw HICON from Bitmap.GetHicon() (zero GDI leaks)
                        Native.DestroyIcon(hIcon);
                    }
                }
            }
            catch
            {
                return SystemIcons.Application;
            }
        }

        // Smooth bezier heart centered at (cx, cy) with nominal half-width r.
        private static GraphicsPath HeartPath(float cx, float cy, float r)
        {
            GraphicsPath p = new GraphicsPath();
            PointF tip = new PointF(cx, cy + 0.95f * r);
            PointF lShoulder = new PointF(cx - 1.0f * r, cy - 0.48f * r);
            PointF rShoulder = new PointF(cx + 1.0f * r, cy - 0.48f * r);
            PointF cleft = new PointF(cx, cy - 0.42f * r);
            p.StartFigure();
            p.AddBezier(tip, new PointF(cx - 0.55f * r, cy + 0.45f * r), new PointF(cx - 1.15f * r, cy - 0.05f * r), lShoulder);
            p.AddBezier(lShoulder, new PointF(cx - 0.88f * r, cy - 0.95f * r), new PointF(cx - 0.22f * r, cy - 0.95f * r), cleft);
            p.AddBezier(cleft, new PointF(cx + 0.22f * r, cy - 0.95f * r), new PointF(cx + 0.88f * r, cy - 0.95f * r), rShoulder);
            p.AddBezier(rShoulder, new PointF(cx + 1.15f * r, cy - 0.05f * r), new PointF(cx + 0.55f * r, cy + 0.45f * r), tip);
            p.CloseFigure();
            return p;
        }

        private static void DrawHeartBadge(Graphics g, float u, int heartState)
        {
            float r = 6.2f * u;
            float cx = 24.4f * u;
            float cy = 24.4f * u;
            // State 2 (hardware bypass active): soft crimson outer glow halo
            if (heartState == HeartBypass)
            {
                using (GraphicsPath glow = HeartPath(cx, cy, r + 3.4f * u))
                using (SolidBrush gb = new SolidBrush(Color.FromArgb(95, 255, 59, 92)))
                {
                    g.FillPath(gb, glow);
                }
            }
            // dark contrast rim so the badge pops on both dark and light taskbars
            using (GraphicsPath rim = HeartPath(cx, cy, r + 1.3f * u))
            using (SolidBrush rb = new SolidBrush(Color.FromArgb(250, 14, 15, 20)))
            {
                g.FillPath(rb, rim);
            }
            // Armed = crisp emerald-green #22E58A; Bypass active = crimson #FF3B5C
            Color heartColor = heartState == HeartBypass
                ? Color.FromArgb(255, 59, 92)
                : Color.FromArgb(34, 229, 138);
            using (GraphicsPath hp = HeartPath(cx, cy, r))
            using (SolidBrush hb = new SolidBrush(heartColor))
            {
                g.FillPath(hb, hp);
            }
            // crisp specular highlight on the upper-left lobe
            using (GraphicsPath hl = HeartPath(cx - r * 0.38f, cy - r * 0.34f, r * 0.28f))
            using (SolidBrush hlb = new SolidBrush(Color.FromArgb(170, 255, 255, 255)))
            {
                g.FillPath(hlb, hl);
            }
        }
    }

    // =========================================================================
    // v3.6.0.0 SE: Native E-Bank Mode (Chinese enterprise online banking)
    //   - Pure advapi32.dll SCM P/Invoke (ZERO System.ServiceProcess reference)
    //   - 5 x86 bank background services + SmartCard SCardSvr / CertPropSvc
    //   - USB U-Key live detection (Win32_PnPEntity WHERE Status='OK')
    // =========================================================================

    [StructLayout(LayoutKind.Sequential)]
    internal struct EBANK_SERVICE_STATUS
    {
        public uint dwServiceType;
        public uint dwCurrentState;
        public uint dwControlsAccepted;
        public uint dwWin32ExitCode;
        public uint dwServiceSpecificExitCode;
        public uint dwCheckPoint;
        public uint dwWaitHint;
    }

    internal sealed class ArmouryEBankStatus
    {
        public int InstalledCount;
        public int RunningCount;
        public bool IsActive;
        public string ServiceSummary;

        public ArmouryEBankStatus()
        {
            InstalledCount = 0;
            RunningCount = 0;
            IsActive = false;
            ServiceSummary = ArmouryEBankManager.SummarySleepText;
        }
    }

    internal static class ArmouryEBankManager
    {
        // Managed Chinese enterprise banking background services (x86 U-Key middleware).
        public static readonly string[] BankServiceNames = new string[]
        {
            "abcEBService",
            "ICBC Daemon Service",
            "OnKey Service _ICBC",
            "HDZB_Service_PSBC",
            "PSBCNetSignCNGGuardService"
        };

        // SmartCard services: started on ON, NEVER stopped on OFF.
        public static readonly string[] SmartCardServiceNames = new string[]
        {
            "SCardSvr",
            "CertPropSvc"
        };

        public const string UKeyNoneText = "\u672a\u63d2 U \u76fe";
        public const string SummarySleepText = "\u5df2\u4f11\u7720\u7701\u7535";
        public const string SummaryMissingText = "\u672a\u68c0\u6d4b\u5230\u7f51\u94f6\u670d\u52a1";
        public const string AdminRequiredText = "\u9700\u8981\u7ba1\u7406\u5458\u6743\u9650\uff1a\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c Caihong Control Center";

        // v3.7.6.0 SE: 管理员权限自检 (WindowsPrincipal.IsInRole(Administrator)).
        public static bool IsProcessElevated()
        {
            try
            {
                WindowsIdentity id = WindowsIdentity.GetCurrent();
                if (id == null) return false;
                WindowsPrincipal principal = new WindowsPrincipal(id);
                return principal.IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch { return false; }
        }

        // v3.7.6.0 SE: locate tools/DailyPolish/OptimizeBankEBank.ps1 in the
        // C:\WinCaihong deployment root or next to the Control Center binary.
        public static string FindOptimizeScript()
        {
            try
            {
                List<string> candidates = new List<string>();
                candidates.Add(@"C:\WinCaihong\tools\DailyPolish\OptimizeBankEBank.ps1");
                candidates.Add(@"C:\WinCaihong\DailyPolish\OptimizeBankEBank.ps1");
                candidates.Add(@"C:\WinCaihong\OptimizeBankEBank.ps1");
                string baseDir = "";
                try { baseDir = AppDomain.CurrentDomain.BaseDirectory; } catch { baseDir = ""; }
                if (!string.IsNullOrEmpty(baseDir))
                {
                    candidates.Add(Path.Combine(baseDir, "OptimizeBankEBank.ps1"));
                    candidates.Add(Path.Combine(baseDir, @"tools\DailyPolish\OptimizeBankEBank.ps1"));
                    candidates.Add(Path.Combine(baseDir, @"DailyPolish\OptimizeBankEBank.ps1"));
                    try
                    {
                        string dir = baseDir.TrimEnd('\\', '/');
                        for (int level = 0; level < 3; level++)
                        {
                            DirectoryInfo di = Directory.GetParent(dir);
                            if (di == null) break;
                            dir = di.FullName;
                            candidates.Add(Path.Combine(dir, @"tools\DailyPolish\OptimizeBankEBank.ps1"));
                        }
                    }
                    catch { }
                }
                for (int i = 0; i < candidates.Count; i++)
                {
                    try
                    {
                        if (File.Exists(candidates[i])) return candidates[i];
                    }
                    catch { }
                }
            }
            catch { }
            return "";
        }

        private static string LastNonEmptyLine(string text)
        {
            if (string.IsNullOrEmpty(text)) return "";
            string[] lines = text.Replace("\r", "\n").Split(new char[] { '\n' }, StringSplitOptions.RemoveEmptyEntries);
            for (int i = lines.Length - 1; i >= 0; i--)
            {
                string s = lines[i].Trim();
                if (s.Length > 0) return s;
            }
            return "";
        }

        // v3.7.6.0 SE: run OptimizeBankEBank.ps1 -Apply hidden with a 20s cap
        // (Edge IE mode, USB U-Key anti-drop, 3K DPI, SmartCard services).
        public static bool RunOptimizeScript(string scriptPath, string scriptArg, out string detail)
        {
            detail = "";
            try
            {
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo(
                    "powershell.exe",
                    "-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + scriptPath + "\" " + scriptArg);
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.WorkingDirectory = Path.GetDirectoryName(scriptPath);
                using (System.Diagnostics.Process p = System.Diagnostics.Process.Start(psi))
                {
                    if (p == null)
                    {
                        detail = "powershell start failed";
                        return false;
                    }
                    string[] outBuf = new string[1];
                    string[] errBuf = new string[1];
                    Thread readerOut = new Thread(delegate()
                    {
                        try { outBuf[0] = p.StandardOutput.ReadToEnd(); } catch { }
                    });
                    Thread readerErr = new Thread(delegate()
                    {
                        try { errBuf[0] = p.StandardError.ReadToEnd(); } catch { }
                    });
                    readerOut.IsBackground = true;
                    readerErr.IsBackground = true;
                    readerOut.Start();
                    readerErr.Start();
                    if (!p.WaitForExit(20000))
                    {
                        try { p.Kill(); } catch { }
                        detail = "OptimizeBankEBank.ps1 timeout";
                        return false;
                    }
                    try { readerOut.Join(1500); } catch { }
                    try { readerErr.Join(1500); } catch { }
                    int rc = p.ExitCode;
                    string lastOut = LastNonEmptyLine(outBuf[0]);
                    string lastErr = LastNonEmptyLine(errBuf[0]);
                    if (rc != 0)
                    {
                        detail = "OptimizeBankEBank.ps1 rc=" + rc + (lastErr.Length > 0 ? (" " + lastErr) : (lastOut.Length > 0 ? (" " + lastOut) : ""));
                        return false;
                    }
                    detail = lastOut.Length > 0 ? lastOut : "OptimizeBankEBank.ps1 applied";
                    return true;
                }
            }
            catch (Exception ex)
            {
                detail = "OptimizeBankEBank.ps1 error: " + ex.Message;
                return false;
            }
        }

        private const uint SC_MANAGER_CONNECT = 0x0001u;
        private const uint SERVICE_QUERY_STATUS = 0x0004u;
        private const uint SERVICE_START = 0x0010u;
        private const uint SERVICE_STOP = 0x0020u;
        private const uint SERVICE_CONTROL_STOP = 0x00000001u;
        private const uint SERVICE_STOPPED = 0x00000001u;
        private const uint SERVICE_RUNNING = 0x00000004u;
        private const int ERROR_SERVICE_ALREADY_RUNNING = 1056;
        private const int ERROR_SERVICE_NOT_ACTIVE = 1062;

        [DllImport("advapi32.dll", EntryPoint = "OpenSCManagerW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr OpenSCManagerW(string lpMachineName, string lpDatabaseName, uint dwDesiredAccess);

        [DllImport("advapi32.dll", EntryPoint = "OpenServiceW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr OpenServiceW(IntPtr hSCManager, string lpServiceName, uint dwDesiredAccess);

        [DllImport("advapi32.dll", EntryPoint = "QueryServiceStatus", SetLastError = true)]
        private static extern bool QueryServiceStatus(IntPtr hService, out EBANK_SERVICE_STATUS lpServiceStatus);

        [DllImport("advapi32.dll", EntryPoint = "StartServiceW", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool StartServiceW(IntPtr hService, uint dwNumServiceArgs, IntPtr lpServiceArgVectors);

        [DllImport("advapi32.dll", EntryPoint = "ControlService", SetLastError = true)]
        private static extern bool ControlService(IntPtr hService, uint dwControl, out EBANK_SERVICE_STATUS lpServiceStatus);

        [DllImport("advapi32.dll", EntryPoint = "CloseServiceHandle", SetLastError = true)]
        private static extern bool CloseServiceHandle(IntPtr hSCObject);

        private static void SafeClose(IntPtr h)
        {
            if (h != IntPtr.Zero)
            {
                try { CloseServiceHandle(h); } catch { }
            }
        }

        public static string BuildStatusLine(string serviceSummary, string ukeySummary)
        {
            return "\u4f01\u4e1a\u7f51\u94f6\u4e0e U \u76fe\uff1a\u670d\u52a1 " + (serviceSummary != null ? serviceSummary : SummarySleepText)
                + " \u00b7 U \u76fe\uff1a" + (ukeySummary != null ? ukeySummary : UKeyNoneText);
        }

        // Fast read-only SCM query: counts installed / running bank services (no writes).
        public static ArmouryEBankStatus QueryStatus()
        {
            ArmouryEBankStatus st = new ArmouryEBankStatus();
            IntPtr scm = IntPtr.Zero;
            try
            {
                scm = OpenSCManagerW(null, null, SC_MANAGER_CONNECT);
                if (scm != IntPtr.Zero)
                {
                    for (int i = 0; i < BankServiceNames.Length; i++)
                    {
                        IntPtr svc = IntPtr.Zero;
                        try
                        {
                            svc = OpenServiceW(scm, BankServiceNames[i], SERVICE_QUERY_STATUS);
                            if (svc == IntPtr.Zero) continue;
                            st.InstalledCount++;
                            EBANK_SERVICE_STATUS ss;
                            if (QueryServiceStatus(svc, out ss) && ss.dwCurrentState == SERVICE_RUNNING)
                                st.RunningCount++;
                        }
                        catch { }
                        finally { SafeClose(svc); }
                    }
                }
            }
            catch { }
            finally { SafeClose(scm); }
            st.IsActive = st.RunningCount > 0;
            if (st.InstalledCount == 0) st.ServiceSummary = SummaryMissingText;
            else if (st.RunningCount > 0) st.ServiceSummary = st.RunningCount + "/" + st.InstalledCount + " \u8fd0\u884c\u4e2d";
            else st.ServiceSummary = SummarySleepText;
            return st;
        }

        // Background ThreadPool worker: never blocks the UI thread.
        public static void SetEBankModeAsync(bool enable, Action<bool, string> onDone)
        {
            try
            {
                ThreadPool.QueueUserWorkItem(delegate(object state)
                {
                    bool ok = false;
                    string msg = "";
                    try
                    {
                        if (enable) ok = EnableInternal(out msg);
                        else ok = DisableInternal(out msg);
                    }
                    catch (Exception ex)
                    {
                        ok = false;
                        msg = ex.Message != null ? ex.Message : "error";
                    }
                    try
                    {
                        AppLog.Write("EBank mode " + (enable ? "ON" : "OFF") + " result=" + ok + (msg.Length > 0 ? " (" + msg + ")" : ""));
                    }
                    catch { }
                    if (onDone != null)
                    {
                        try { onDone(ok, msg); } catch { }
                    }
                });
            }
            catch (Exception ex)
            {
                try { AppLog.Write("EBank async queue failed: " + ex.Message); } catch { }
                if (onDone != null)
                {
                    try { onDone(false, ex.Message); } catch { }
                }
            }
        }

        private static bool EnableInternal(out string message)
        {
            message = "";
            if (!IsProcessElevated())
            {
                message = AdminRequiredText;
                return false;
            }
            IntPtr scm = OpenSCManagerW(null, null, SC_MANAGER_CONNECT);
            if (scm == IntPtr.Zero)
            {
                message = "\u65e0\u6cd5\u6253\u5f00\u670d\u52a1\u7ba1\u7406\u5668\uff08\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\uff09";
                return false;
            }
            try
            {
                // 1) Start every installed bank service + SCardSvr + CertPropSvc.
                for (int pass = 0; pass < 2; pass++)
                {
                    string[] names = pass == 0 ? BankServiceNames : SmartCardServiceNames;
                    for (int i = 0; i < names.Length; i++)
                    {
                        IntPtr svc = IntPtr.Zero;
                        try
                        {
                            svc = OpenServiceW(scm, names[i], SERVICE_QUERY_STATUS | SERVICE_START);
                            if (svc == IntPtr.Zero) continue; // not installed -> graceful skip
                            EBANK_SERVICE_STATUS ss;
                            if (QueryServiceStatus(svc, out ss) && ss.dwCurrentState == SERVICE_RUNNING) continue;
                            if (!StartServiceW(svc, 0u, IntPtr.Zero))
                            {
                                int err = Marshal.GetLastWin32Error();
                                if (err != ERROR_SERVICE_ALREADY_RUNNING)
                                {
                                    try { AppLog.Write("EBank StartService " + names[i] + " rc=" + err); } catch { }
                                }
                            }
                        }
                        catch { }
                        finally { SafeClose(svc); }
                    }
                }
            }
            finally { SafeClose(scm); }

            // 2) Poll briefly (up to ~3s) for installed bank services to reach RUNNING.
            DateTime deadline = DateTime.UtcNow.AddMilliseconds(3000.0);
            while (DateTime.UtcNow < deadline)
            {
                ArmouryEBankStatus poll = QueryStatus();
                if (poll.InstalledCount == 0) break;
                if (poll.RunningCount >= poll.InstalledCount) break;
                Thread.Sleep(120);
            }

            // 3) v3.7.6.0 SE: apply OptimizeBankEBank.ps1 -Apply when present
            //    (Edge IE compatibility, USB U-Key anti-drop, 3K DPI, SmartCard).
            string scriptNote = "";
            string scriptPath = FindOptimizeScript();
            if (scriptPath.Length > 0)
            {
                string scriptDetail = "";
                bool scriptOk = RunOptimizeScript(scriptPath, "-Apply", out scriptDetail);
                scriptNote = scriptOk
                    ? " \u00b7 Edge IE \u517c\u5bb9\u5df2\u5e94\u7528"
                    : (" \u00b7 \u811a\u672c\u8b66\u544a: " + scriptDetail);
                try { AppLog.Write("EBank OptimizeBankEBank.ps1 -Apply at " + scriptPath + " ok=" + scriptOk + " (" + scriptDetail + ")"); } catch { }
            }
            else
            {
                scriptNote = " \u00b7 \u672a\u627e\u5230 OptimizeBankEBank.ps1\uff08\u5df2\u6267\u884c\u6838\u5fc3\u7f51\u94f6\u5207\u6362\uff09";
                try { AppLog.Write("EBank OptimizeBankEBank.ps1 not found; core live toggle only"); } catch { }
            }

            // 4) Auto-enable QcomPower 80% Battery Protection for all-day PD dock + U-Key work.
            string clErr = "";
            bool clOk = false;
            try
            {
                clOk = QcomPowerChargeLimit.WriteEnable(true, out clErr);
                if (clOk)
                {
                    string bpErr = "";
                    QcomPowerChargeLimit.WriteBypassOnce(0, out bpErr);
                    Native.BroadcastSettingChange("QcomPower");
                }
            }
            catch (Exception ex)
            {
                clOk = false;
                clErr = ex.Message;
            }

            ArmouryEBankStatus after = QueryStatus();
            string suffix = clOk
                ? (" \u00b7 80% \u7535\u6c60\u4fdd\u62a4\u5df2\u5f00\u542f")
                : (" \u00b7 \u7535\u6c60\u4fdd\u62a4\u5199\u5165\u5931\u8d25: " + (clErr != null ? clErr : ""));
            message = "\u5df2\u5f00\u542f \u00b7 " + after.ServiceSummary + suffix + scriptNote;
            return true;
        }

        private static bool DisableInternal(out string message)
        {
            message = "";
            if (!IsProcessElevated())
            {
                message = AdminRequiredText;
                return false;
            }
            IntPtr scm = OpenSCManagerW(null, null, SC_MANAGER_CONNECT);
            if (scm == IntPtr.Zero)
            {
                message = "\u65e0\u6cd5\u6253\u5f00\u670d\u52a1\u7ba1\u7406\u5668\uff08\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\uff09";
                return false;
            }
            try
            {
                // ONLY the 5 bank background services are stopped here; SmartCard,
                // display enhancement, runtime IFPC and every driver are untouched.
                for (int i = 0; i < BankServiceNames.Length; i++)
                {
                    IntPtr svc = IntPtr.Zero;
                    try
                    {
                        svc = OpenServiceW(scm, BankServiceNames[i], SERVICE_QUERY_STATUS | SERVICE_STOP);
                        if (svc == IntPtr.Zero) continue;
                        EBANK_SERVICE_STATUS ss;
                        if (QueryServiceStatus(svc, out ss) && ss.dwCurrentState == SERVICE_STOPPED) continue;
                        EBANK_SERVICE_STATUS ssOut;
                        if (!ControlService(svc, SERVICE_CONTROL_STOP, out ssOut))
                        {
                            int err = Marshal.GetLastWin32Error();
                            if (err != ERROR_SERVICE_NOT_ACTIVE)
                            {
                                try { AppLog.Write("EBank stop " + BankServiceNames[i] + " rc=" + err); } catch { }
                            }
                        }
                    }
                    catch { }
                    finally { SafeClose(svc); }
                }
            }
            finally { SafeClose(scm); }

            // Brief wait (up to ~1.5s) for a clean stop before reporting the summary.
            DateTime deadline = DateTime.UtcNow.AddMilliseconds(1500.0);
            while (DateTime.UtcNow < deadline)
            {
                ArmouryEBankStatus poll = QueryStatus();
                if (poll.RunningCount == 0) break;
                Thread.Sleep(100);
            }

            ArmouryEBankStatus after = QueryStatus();
            message = "\u5df2\u5173\u95ed \u00b7 " + after.ServiceSummary;
            return true;
        }

        // Live USB U-Key detection (called ONLY from the background TelemetryWorker,
        // throttled to ~5s and cached in LiveTelemetrySnapshot -> zero UI lag).
        public static string DetectConnectedUKeys()
        {
            bool foundTendyron = false;
            bool foundFeitian = false;
            bool foundPsbc = false;
            bool foundBank = false;
            try
            {
                using (ManagementObjectSearcher searcher = new ManagementObjectSearcher("SELECT Name, PNPDeviceID FROM Win32_PnPEntity WHERE Status='OK'"))
                {
                    ManagementObjectCollection results = searcher.Get();
                    foreach (ManagementBaseObject obj in results)
                    {
                        string name = "";
                        string pnp = "";
                        try
                        {
                            object n = obj["Name"];
                            object p = obj["PNPDeviceID"];
                            name = n != null ? n.ToString() : "";
                            pnp = p != null ? p.ToString() : "";
                        }
                        catch { }
                        string s = (name + " " + pnp).ToUpperInvariant();
                        if (s.IndexOf("TENDYRON", StringComparison.Ordinal) >= 0) foundTendyron = true;
                        else if (s.IndexOf("INTERPASS", StringComparison.Ordinal) >= 0 ||
                                 s.IndexOf("FEITIAN", StringComparison.Ordinal) >= 0 ||
                                 s.IndexOf("VID_096E", StringComparison.Ordinal) >= 0) foundFeitian = true;
                        else if (s.IndexOf("CIDCPSBC", StringComparison.Ordinal) >= 0 ||
                                 s.IndexOf("HDZB", StringComparison.Ordinal) >= 0) foundPsbc = true;
                        else if (s.IndexOf("VID_1677", StringComparison.Ordinal) >= 0) foundBank = true;
                        if (foundTendyron && foundFeitian && foundPsbc && foundBank) break;
                    }
                }
            }
            catch (Exception ex)
            {
                try { AppLog.Write("EBank U-Key detect failed: " + ex.Message); } catch { }
            }
            List<string> labels = new List<string>();
            if (foundTendyron) labels.Add("\u5929\u5730\u878d U \u76fe");
            if (foundFeitian) labels.Add("\u98de\u5929\u8bda\u4fe1 U \u76fe");
            if (foundPsbc) labels.Add("\u90ae\u50a8/\u534e\u5927 U \u76fe");
            // Generic VID_1677 bank U-Key is reported only when no specific brand matched.
            if (foundBank && !foundTendyron && !foundFeitian && !foundPsbc) labels.Add("\u94f6\u884c U \u76fe");
            if (labels.Count == 0) return UKeyNoneText;
            return string.Join(" + ", labels.ToArray());
        }
    }

    internal sealed class LiveTelemetrySnapshot
    {
        // CPU (GetSystemTimes + SM8550Perf PERF_STATUS_OUT + calibrated W model)
        public int CpuPct = -1;
        public int CpuMhz = 0;
        public int X4Mhz = 0;
        public int A720HMhz = 0;
        public int A720LMhz = 0;
        public int A520Mhz = 0;
        public int CpuTempC = -1;
        public double CpuPowerW = 0.0;

        // GPU (adreno750.log 8KB tail: opp/busy/Tgpu + calibrated W model)
        public bool GpuValid = false;
        public bool GpuHasFreq = false;
        public bool GpuHasTemp = false;
        public int GpuPct = -1;
        public int GpuMhz = 0;
        public int GpuTempC = 0;
        public double GpuPowerW = 0.0;
        public long GpuThrottleCount = 0;

        // System
        public int RamPct = -1;
        public bool SystemPowerValid = false;
        public double SystemPowerW = 0.0;

        // SM8550Perf driver status
        public bool PerfValid = false;
        public int PerfThermalZone = 0;
        public int MaxTempMc = 0;

        // Battery / QcomPower\State / QcomPower Policies
        public int BattPct = -1;
        public bool BattAc = false;
        public byte BattFlag = 0;
        public bool QcomPowerOk = false;
        public uint QcomUsbVoltMv = 0u;
        public uint QcomUsbCurrMa = 0u;
        public uint QcomUsbPowerMw = 0u;
        public uint QcomFastChargeMode = 0u;
        public uint QcomPowerMaxW = 0u;
        public bool QcomSc8547Ready = false;
        public uint QcomBattVoltMv = 0u;
        public int QcomBattCurrMa = 0;
        public int QcomBattPowerMw = 0;
        public int QcomBattTempDeciC = 0;
        public uint QcomPdRequestedMv = 0u;
        public uint QcomQcRequestedMv = 0u;
        public bool QcomThermalSuspended = false;
        public uint QcomAppliedIclMa = 0u;
        public uint QcomTargetIclMa = 0u;
        public uint QcomAppliedFccMa = 0u;
        public uint QcomTargetFccMa = 0u;
        public uint QcomAppliedFvMv = 0u;
        public uint QcomLastSetRc = 0u;
        public uint QcomSeq = 0u;
        public bool ChargeLimitStateValid = false;
        public uint QcomChargeLimitActive = 0u;
        public uint QcomChargeLimitBypassOnce = 0u;
        public uint QcomChargeLimitPct = (uint)QcomPowerChargeLimit.DefaultPercent;
        public int FastChargePolicy = QcomPowerPolicy.ModeAuto;
        public int ChargeLimitEnable = 0;
        public int ChargeLimitPercent = QcomPowerChargeLimit.DefaultPercent;
        public int ChargeLimitBypassOnce = 0;

        // v3.6.0.0 SE: E-Bank Mode (SCM service status + live USB U-Key detection)
        public int EBankInstalledCount = 0;
        public int EBankRunningCount = 0;
        public bool EBankActive = false;
        public bool EBankAdminOk = false;
        public bool EBankScriptAvailable = false;
        public string EBankServiceSummary = "\u5df2\u4f11\u7720\u7701\u7535";
        public string EBankUKeySummary = "\u672a\u63d2 U \u76fe";
        public string EBankStatusLine = "\u4f01\u4e1a\u7f51\u94f6\u4e0e U \u76fe\uff1a\u670d\u52a1 \u5df2\u4f11\u7720\u7701\u7535 \u00b7 U \u76fe\uff1a\u672a\u63d2 U \u76fe";

        public long Sequence = 0;
        public DateTime CapturedUtc = DateTime.MinValue;
    }

    // =========================================================================
    // Control Center Context (tray + daemon state machine)
    // =========================================================================
    internal sealed class ControlCenterContext : ApplicationContext
    {
        public static readonly int[] HzValues = new int[] { 60, 90, 120, 144 };
        public static readonly int[] AcHzCycle = new int[] { 60, 90, 120, 144 };
        public static readonly int[] BatteryHzCycle = new int[] { 60, 90, 120 };
        public static readonly int[] PresetKelvin = new int[] { 6500, 5000, 4000, 3200 };

        private AppConfig config;
        private FlyoutForm form;
        private CommandCenterOverlayForm armouryQuick;
        private ArmouryDashboardForm armouryDashboard;
        private RealTimeMonitorHudForm hudForm;
        private ArmouryHotkeyWindow armouryHotkey;
        private NotifyIcon tray;
        private ContextMenuStrip menu;
        // v3.7.3.0 SE: lazy cached 3-state tray heart-badge icons [pogo: 0=attached, 1=detached, heart: 0..2]
        private readonly Icon[,] trayStateIcons = new Icon[2, 3];
        private int trayIconStateKey = -1;
        private DateTime lastTrayDoubleClickUtc = DateTime.MinValue;

        // menu items
        private ToolStripMenuItem miOpen;
        private ToolStripMenuItem miArmoury;
        private ToolStripMenuItem miQuick;
        private ToolStripMenuItem miOverlayCustomizer;
        private ToolStripMenuItem miPogoInfo;
        private ToolStripMenuItem miModeInfo;
        private ToolStripMenuItem miPowerInfo;
        private ToolStripMenuItem miFastCharge;
        private ToolStripMenuItem miFastChargeAuto;
        private ToolStripMenuItem miFastChargeBalance;
        private ToolStripMenuItem miFastChargeConservative;
        private ToolStripMenuItem miChargeLimit;
        private ToolStripMenuItem miChargeLimitBypassOnce;
        private ToolStripMenuItem miEBankMode;
        private ToolStripMenuItem miHz;
        private ToolStripMenuItem[] miHzItems = new ToolStripMenuItem[4];
        private ToolStripMenuItem miNight;
        private ToolStripMenuItem miNightOff;
        private ToolStripMenuItem[] miNightPresets = new ToolStripMenuItem[4];
        private ToolStripMenuItem miAutoDrr;
        private ToolStripMenuItem miAutoBright;
        private ToolStripMenuItem miAutoRotate;
        private ToolStripMenuItem miTaskbarCollapse;
        private ToolStripMenuItem miAutoSwap;
        private ToolStripMenuItem miBtPair;
        private ToolStripMenuItem miLock;
        private ToolStripMenuItem miMonitorOff;
        private ToolStripMenuItem miSleep;
        private ToolStripMenuItem miReboot;
        private ToolStripMenuItem miBootMenu;
        private ToolStripMenuItem miExportStatus;
        private ToolStripMenuItem miExit;

        // timers
        private WinTimer pollTimer;
        private WinTimer uiTimer;
        private WinTimer autoDrrTimer;
        private WinTimer autoBrightTimer;
        private WinTimer nightDebounceTimer;
        private WinTimer brightnessDebounceTimer;
        private WinTimer trayClickTimer;
        private WinTimer prewarmTimer;

        // Pogo state
        private bool hasPogoRead = false;
        private bool pogoAttached = false;
        private int pogoSeq = 0;
        private int pogoBatt = -1;
        private bool pogoFromRegistry = false;

        // power / telemetry
        private int battPct = -1;
        private bool battAc = false;
        private byte battFlag = 0;
        private bool battWmiOk = false;
        private double battChargeMw = 0.0;
        private double battDischargeMw = 0.0;
        private DateTime battWmiAt = DateTime.MinValue;
        private int battBusy = 0;

        // QcomPower\State live fast-charge telemetry (optional key)
        private bool qcomPowerOk = false;
        private uint qcomUsbVoltMv = 0;
        private uint qcomUsbCurrMa = 0;
        private uint qcomUsbPowerMw = 0;
        private uint qcomFastChargeMode = 0;
        private uint qcomPowerMaxW = 0;
        private bool qcomSc8547Ready = false;
        private uint qcomBattVoltMv = 0;
        private int qcomBattCurrMa = 0;
        private int qcomBattPowerMw = 0;
        private int qcomBattTempDeciC = 0;
        private uint qcomPdRequestedMv = 0;
        private uint qcomQcRequestedMv = 0;
        private bool qcomThermalSuspended = false;
        private uint qcomAppliedIclMa = 0;
        private uint qcomTargetIclMa = 0;
        private uint qcomAppliedFccMa = 0;
        private uint qcomTargetFccMa = 0;
        private uint qcomAppliedFvMv = 0;
        private uint qcomLastSetRc = 0;
        private uint qcomSeq = 0;
        private int fastChargePolicy = QcomPowerPolicy.ModeAuto;
        // v3.2.0.0 SE: 80% battery health protection / bypass charging
        private int chargeLimitEnable = 0;
        private int chargeLimitPercent = QcomPowerChargeLimit.DefaultPercent;
        private int chargeLimitBypassOnce = 0;
        private uint qcomChargeLimitActive = 0u;
        private uint qcomChargeLimitBypassOnce = 0u;
        private uint qcomChargeLimitPct = (uint)QcomPowerChargeLimit.DefaultPercent;
        // v3.6.0.0 SE: native E-Bank Mode async guard + US U-Key 5s scan cache (worker thread)
        private int ebankBusy = 0;
        private volatile bool ebankPendingEnable = false;
        private DateTime lastUKeyScanUtc = DateTime.MinValue;
        private string cachedUKeySummary = ArmouryEBankManager.UKeyNoneText;
        private int perfProfile = ArmouryPerfPolicy.ProfileBalanced;
        private int volumePct = 65;
        private bool volumeMuted = false;
        private int cpuPct = -1;
        private int ramPct = -1;

        private AdrenoLog.Telemetry gpu = new AdrenoLog.Telemetry();

        // v3.3.0.0 SE: background telemetry worker + atomic snapshot swap
        private volatile LiveTelemetrySnapshot telemetry = new LiveTelemetrySnapshot();
        private Thread telemetryThread;
        private volatile bool telemetryStop = false;
        private AutoResetEvent telemetryWake;
        private int telemetrySeq = 0;
        private volatile int telemetryFastCadence = 0;
        private long lastSnapshotAppliedSeq = 0;
        private DateTime lastSnapshotAppliedUtc = DateTime.MinValue;

        // v3.3.0.0 SE: night ultra-dim veil, global hotkeys, DSPP colour presets
        private UltraDimOverlayForm ultraDim;
        private bool hotkeysEnabled = true;
        private bool sunsetAutoWarmEnabled = false;
        private int nightUltraDimPct = 0;
        private int dpiScalePct = 200;
        private string dpiStatus = "\u672a\u4fee\u6539\uff08\u6ce8\u9500\u540e\u751f\u6548\uff09";
        private int colorPreset = 0;
        private int nightContrastPct = 0;
        private bool sunsetWarmActive = false;

        // v3.3.0.0 SE: Per-App Auto Profile engine runtime state
        private bool perAppEnabled = false;
        private bool perAppGameBypass = false;
        private string perAppActiveKind = "";
        private string perAppActiveProc = "";
        private int perAppPrevProfile = -1;
        private bool perAppPrevBypassOnce = false;
        private int perAppPrevChargeLimitEnable = 0;
        private int perAppPrevChargeLimitPercent = QcomPowerChargeLimit.DefaultPercent;
        private bool perAppGameBypassApplied = false;
        private DateTime perAppLastProbeUtc = DateTime.MinValue;

        private int curW = 0;
        private int curH = 0;
        private int curHz = 60;
        private int curBpp = 32;
        private HashSet<int> supportedHz = new HashSet<int>();
        private int hiddenTick = 0;

        // brightness / ALS / auto-brightness
        private int currentBrightnessPct = -1;
        private string brightnessSource = "\u68c0\u6d4b\u4e2d\u2026";
        private DateTime brightnessCheckedAt = DateTime.MinValue;
        private int brightBusy = 0;
        private int alsLux = -1;
        private string alsSource = "\u2014";
        private DateTime alsAt = DateTime.MinValue;
        private int alsBusy = 0;
        private int pendingBrightness = -1;
        private int autoCurrentPct = -1;
        private int autoTargetPct = -1;
        private double autoEmaLux = -1.0;

        // night light
        private int appliedKelvin = 6500;
        private bool nightLightOk = true;
        private string nightStatus = "\u672a\u542f\u7528\uff086500K \u6807\u51c6\uff09";
        private int pendingKelvin = -1;

        // auto rotation
        private bool autoRotateOn = true;

        // bluetooth cache / workers
        private bool btConnected = false;
        private bool btViaBle = false;
        private string btName = "";
        private int btScanBusy = 0;
        private DateTime btScanAt = DateTime.MinValue;
        private int handoffBusy = 0;

        // Pogo host BT MAC sync
        private int hostSyncBusy = 0;
        private DateTime hostSyncAt = DateTime.MinValue;
        private DateTime lastHostSyncLogAt = DateTime.MinValue;
        private string hostBtMac = "";
        private string kbMac = "";
        private bool hostMacSynced = false;

        // tablet mode / taskbar
        private bool tabletModeActive = false;

        // audio orientation / EQ
        private int curOrientation = 0;
        private int lastSwapLr = -1;

        // menu / state
        private int modalDepth = 0;
        private volatile bool exiting = false;
        private bool configDirty = false;
        private bool cleanedUp = false;

        // power state for auto-DRR
        private bool hasPowerState = false;
        private bool lastAcState = true;

        // v3.1.0.0 SE P1 scenario auto-refresh (pure userspace, config.ini persisted)
        private int scenarioMode = ScenarioRefresh.ModeOff;
        private string scenarioGameWhitelist = "";
        private bool scenarioAcOnline = true;
        private bool scenarioFullscreenGame = false;
        private string scenarioForegroundProc = "";
        private string scenarioMatchReason = "";
        private int scenarioPendingHz = 0;
        private DateTime scenarioPendingSinceUtc = DateTime.MinValue;
        private DateTime scenarioLastProbeUtc = DateTime.MinValue;
        private DateTime scenarioRetryAfterUtc = DateTime.MinValue;
        private int scenarioBusy = 0;

        public ControlCenterContext()
        {
            AppLog.Write("=== Caihong Control Center v" + Program.AppVersion + " starting (DPI scale=" + Ui.Scale.ToString("0.##", CultureInfo.InvariantCulture) + ", font=" + Ui.FontFamilyName + ") ===");
            config = AppConfig.Load();
            scenarioMode = ScenarioRefresh.ReadMode();
            scenarioGameWhitelist = ScenarioRefresh.ReadGameWhitelist();
            hotkeysEnabled = config.HotkeysEnabled;
            sunsetAutoWarmEnabled = config.SunsetAutoWarmEnabled;
            nightUltraDimPct = Utils.ClampInt(config.NightUltraDimPct, 0, 65);
            dpiScalePct = AppConfig.ClampDpiPreset(config.DpiScalePct);
            colorPreset = Utils.ClampInt(config.ColorPreset, 0, 3);
            nightContrastPct = ColorPresetContrast(colorPreset);
            perAppEnabled = PerAppProfileEngine.ReadEnabled();
            perAppGameBypass = PerAppProfileEngine.ReadGameAutoBypass();
            AppLog.Write("ScenarioRefresh config: mode=" + scenarioMode + " (" + ScenarioRefresh.ModeLabel(scenarioMode) + ") ini=" + ScenarioRefresh.ConfigIniPath);
            AppLog.Write("v3.3 config: Hotkeys=" + hotkeysEnabled + " PerApp=" + perAppEnabled + " GameBypass=" + perAppGameBypass + " SunsetWarm=" + sunsetAutoWarmEnabled + " UltraDim=" + nightUltraDimPct + "% Dpi=" + dpiScalePct + "% ColorPreset=" + colorPreset);

            RefreshDisplayInfo();
            RefreshPowerStatus();
            RefreshQcomPowerState();
            RefreshFastChargePolicy();
            RefreshChargeLimitPolicy();
            perfProfile = ArmouryPerfPolicy.ReadProfile(config.PerfProfile);
            volumePct = Utils.ClampInt(config.VolumePct, 0, 100);
            volumeMuted = config.VolumeMuted;
            autoRotateOn = AutoRotationPref.ReadEnabled();
            int initOrient;
            if (DisplayManager.TryGetOrientation(out initOrient)) curOrientation = initOrient;

            // Initial brightness synchronization / restore saved manual level.
            if (!config.AutoBrightnessEnabled)
            {
                if (config.LoadedFromDisk)
                {
                    string via, err;
                    if (Brightness.Set(config.ManualBrightness, out via, out err))
                    {
                        currentBrightnessPct = config.ManualBrightness;
                        if (via != null) brightnessSource = via;
                    }
                    else
                    {
                        brightnessSource = "\u4e0d\u53ef\u7528";
                    }
                }
                else
                {
                    int pct;
                    string src;
                    if (Brightness.TryGet(out pct, out src))
                    {
                        currentBrightnessPct = pct;
                        brightnessSource = src;
                        config.ManualBrightness = Utils.ClampInt(pct, 5, 100);
                        config.LoadedFromDisk = true;
                        configDirty = true;
                    }
                    else
                    {
                        brightnessSource = "\u4e0d\u53ef\u7528";
                    }
                }
            }
            brightnessCheckedAt = DateTime.UtcNow;

            PollPogo(true);
            PogoRegistry.ReadState(out kbMac, out hostMacSynced);
            ScheduleHostBtMacSync(true, "startup");
            ApplyAudioSettingsStartup();

            tabletModeActive = !pogoAttached;
            if (config.AutoCollapseTaskbarInTabletMode)
            {
                if (!pogoAttached)
                {
                    ApplyTouchKeyboardPreference(true);
                }
                BeginApplyTabletMode(!pogoAttached, "startup");
            }

            BuildMenu();

            trayClickTimer = new WinTimer();
            trayClickTimer.Interval = 210;
            trayClickTimer.Tick += delegate
            {
                trayClickTimer.Stop();
                try { ToggleQuickCommandCenterFromTray(); } catch (Exception ex) { AppLog.Write("tray single-click error: " + ex.Message); }
            };

            tray = new NotifyIcon();
            int initHeartState = CurrentTrayHeartState();
            trayIconStateKey = (pogoAttached ? 0 : 3) + initHeartState;
            tray.Icon = GetTrayStateIcon(pogoAttached, initHeartState);
            tray.Text = Utils.Truncate(BuildTrayTip(), 62);
            tray.ContextMenuStrip = menu;
            tray.Visible = true;
            tray.MouseUp += delegate(object s, MouseEventArgs e)
            {
                if (e.Button == MouseButtons.Left)
                {
                    try
                    {
                        if ((DateTime.UtcNow - lastTrayDoubleClickUtc).TotalMilliseconds < 350.0) return;
                        trayClickTimer.Stop();
                        trayClickTimer.Start();
                    }
                    catch (Exception ex) { AppLog.Write("tray click error: " + ex.Message); }
                }
            };
            tray.DoubleClick += delegate
            {
                try
                {
                    lastTrayDoubleClickUtc = DateTime.UtcNow;
                    trayClickTimer.Stop();
                    ShowArmouryDashboard();
                }
                catch (Exception ex) { AppLog.Write("tray double-click error: " + ex.Message); }
            };
            tray.BalloonTipClicked += delegate { ShowQuickCommandCenter(); };

            form = new FlyoutForm(this);
            IntPtr forceHandle = form.Handle; // create hidden window handle for BeginInvoke

            try { armouryQuick = new CommandCenterOverlayForm(this); } catch (Exception ex) { AppLog.Write("ArmouryQuick init error: " + ex.Message); }
            // v3.3.0.0 SE: Dashboard is pre-warmed asynchronously 1.5s after startup and
            // kept cached (closed -> Hide, never disposed/rebuilt) for instant <50ms opens.
            prewarmTimer = new WinTimer();
            prewarmTimer.Interval = 1500;
            prewarmTimer.Tick += delegate
            {
                prewarmTimer.Stop();
                try { EnsureArmouryDashboard(); } catch (Exception ex) { AppLog.Write("ArmouryDashboard prewarm error: " + ex.Message); }
            };
            prewarmTimer.Start();
            try { hudForm = new RealTimeMonitorHudForm(this); } catch (Exception ex) { AppLog.Write("ArmouryHUD init error: " + ex.Message); }
            try
            {
                armouryHotkey = new ArmouryHotkeyWindow(delegate
                {
                    PostUi(new Action(ToggleQuickCommandCenterFromTray));
                });
                armouryHotkey.OnToggleAutoRotate = delegate { PostUi(new Action(ToggleAutoRotate)); };
                armouryHotkey.OnToggleBatteryBypass = delegate { PostUi(new Action(ToggleChargeLimitEnabled)); };
                armouryHotkey.RegisterCtrlAltSpace();
                armouryHotkey.SetWinAltHotkeys(hotkeysEnabled);
            }
            catch (Exception ex) { AppLog.Write("Armoury hotkey init error: " + ex.Message); }

            // Timers
            pollTimer = new WinTimer();
            pollTimer.Interval = 500;
            pollTimer.Tick += delegate
            {
                try { PollPogo(false); } catch (Exception ex) { AppLog.Write("PollPogo error: " + ex.Message); }
                try { CheckScenarioRefresh(); } catch (Exception ex) { AppLog.Write("ScenarioRefresh error: " + ex.Message); }
                try { CheckPerAppProfile(); } catch (Exception ex) { AppLog.Write("PerAppProfile error: " + ex.Message); }
            };
            pollTimer.Start();

            uiTimer = new WinTimer();
            uiTimer.Interval = 1000;
            uiTimer.Tick += delegate
            {
                try { UiTick(); } catch (Exception ex) { AppLog.Write("UiTick error: " + ex.Message); }
            };
            uiTimer.Start();

            autoDrrTimer = new WinTimer();
            autoDrrTimer.Interval = 1500;
            autoDrrTimer.Tick += delegate
            {
                try { CheckAutoDrr(false); } catch (Exception ex) { AppLog.Write("AutoDrr error: " + ex.Message); }
            };
            autoDrrTimer.Enabled = config.AutoDrrEnabled;

            autoBrightTimer = new WinTimer();
            autoBrightTimer.Interval = 1400;
            autoBrightTimer.Tick += delegate
            {
                try { AutoBrightTick(); } catch (Exception ex) { AppLog.Write("AutoBright error: " + ex.Message); }
            };
            autoBrightTimer.Enabled = config.AutoBrightnessEnabled;

            nightDebounceTimer = new WinTimer();
            nightDebounceTimer.Interval = 140;
            nightDebounceTimer.Tick += delegate
            {
                nightDebounceTimer.Stop();
                int k = pendingKelvin;
                pendingKelvin = -1;
                if (k > 0 && config.NightLightEnabled)
                {
                    ApplyNightLight(k, true);
                    SyncUi();
                }
            };

            brightnessDebounceTimer = new WinTimer();
            brightnessDebounceTimer.Interval = 80;
            brightnessDebounceTimer.Tick += delegate
            {
                brightnessDebounceTimer.Stop();
                ApplyPendingBrightness();
            };

            // Night light startup restore
            if (config.NightLightEnabled)
            {
                ApplyNightLight(config.NightLightKelvin, true);
            }
            else
            {
                appliedKelvin = 6500;
                nightLightOk = true;
                nightStatus = "\u672a\u542f\u7528\uff086500K \u6807\u51c6\uff09";
            }

            // v3.3.0.0 SE: sunset auto-warm, night ultra-dim veil,
            // and the dedicated background telemetry worker (atomic snapshot producer)
            if (config.SunsetAutoWarmEnabled) CheckSunsetAutoWarm();
            try { ApplyUltraDimOverlay(); } catch (Exception ex) { AppLog.Write("UltraDim init error: " + ex.Message); }
            StartTelemetryWorker();

            // Startup auto modes
            if (config.AutoDrrEnabled)
            {
                hasPowerState = false;
                CheckAutoDrr(true);
            }
            if (scenarioMode != ScenarioRefresh.ModeOff)
            {
                scenarioLastProbeUtc = DateTime.MinValue;
                scenarioPendingHz = 0;
                scenarioPendingSinceUtc = DateTime.MinValue;
                CheckScenarioRefresh();
            }
            if (config.AutoBrightnessEnabled)
            {
                RequestAlsRefresh();
            }

            try
            {
                SystemEvents.PowerModeChanged += delegate(object s, PowerModeChangedEventArgs e)
                {
                    PostUi(delegate
                    {
                        if (exiting) return;
                        PokeTelemetryWorker();
                        if (config.AutoDrrEnabled) CheckAutoDrr(false);
                        if (scenarioMode != ScenarioRefresh.ModeOff)
                        {
                            scenarioLastProbeUtc = DateTime.MinValue;
                            scenarioPendingHz = 0;
                            scenarioPendingSinceUtc = DateTime.MinValue;
                            CheckScenarioRefresh();
                        }
                        if (form.Visible)
                        {
                            RequestBatteryWmi();
                            form.RefreshTelemetry();
                        }
                        UpdateTrayPresentation();
                    });
                };
                SystemEvents.SessionEnding += delegate(object s, SessionEndingEventArgs e)
                {
                    try
                    {
                        string restoreErr;
                        GammaManager.ApplyKelvin(6500, out restoreErr);
                    }
                    catch { }
                };
            }
            catch { }

            Application.ApplicationExit += delegate { Cleanup(); };

            // Detached-BLE touchpad -> CaihongPogo certified Win11 PTP bridge.
            try { BleTouchpadBridge.Start(); } catch (Exception ex) { AppLog.Write("BLE_TP start error: " + ex.Message); }

            UpdateTrayPresentation();
            SyncUi();
            try { UpdateHudSnapshot(); } catch { }
        }

        public AppConfig Config { get { return config; } }
        public bool PogoAttached { get { return pogoAttached; } }
        public int CurrentHz { get { return curHz; } }
        public int AutoCurrentPct { get { return autoCurrentPct; } }
        public bool AutoRotateOn { get { return autoRotateOn; } }
        public string NightStatus { get { return nightStatus; } }
        public bool NightLightOk { get { return nightLightOk; } }
        public int ModalDepth { get { return modalDepth; } }
        public string BrightnessSourceText { get { return brightnessSource; } }
        public bool BtHandoffBusy { get { return handoffBusy != 0; } }

        // ---------------------------------------------------------------- ROG Armoury Crate SE v3.0.0.0 bridge

        public AdrenoLog.Telemetry GpuTelemetry { get { return gpu; } }
        public int BattPctValue { get { return battPct; } }
        public bool BattAcOnline { get { return battAc; } }
        public bool BattWmiOk { get { return battWmiOk; } }
        public double BattChargeMwValue { get { return battChargeMw; } }
        public double BattDischargeMwValue { get { return battDischargeMw; } }
        public bool QcomPowerOk { get { return qcomPowerOk; } }
        public uint QcomUsbVoltMv { get { return qcomUsbVoltMv; } }
        public uint QcomUsbCurrMa { get { return qcomUsbCurrMa; } }
        public uint QcomUsbPowerMw { get { return qcomUsbPowerMw; } }
        public uint QcomFastChargeMode { get { return qcomFastChargeMode; } }
        public uint QcomPowerMaxW { get { return qcomPowerMaxW; } }
        public bool QcomSc8547Ready { get { return qcomSc8547Ready; } }
        public uint QcomBattVoltMv { get { return qcomBattVoltMv; } }
        public int QcomBattCurrMa { get { return qcomBattCurrMa; } }
        public int QcomBattPowerMw { get { return qcomBattPowerMw; } }
        public int QcomBattTempDeciC { get { return qcomBattTempDeciC; } }
        public uint QcomPdRequestedMv { get { return qcomPdRequestedMv; } }
        public uint QcomQcRequestedMv { get { return qcomQcRequestedMv; } }
        public bool QcomThermalSuspended { get { return qcomThermalSuspended; } }
        public uint QcomAppliedIclMa { get { return qcomAppliedIclMa; } }
        public uint QcomTargetIclMa { get { return qcomTargetIclMa; } }
        public uint QcomAppliedFccMa { get { return qcomAppliedFccMa; } }
        public uint QcomTargetFccMa { get { return qcomTargetFccMa; } }
        public uint QcomAppliedFvMv { get { return qcomAppliedFvMv; } }
        public uint QcomLastSetRc { get { return qcomLastSetRc; } }
        public uint QcomSeqValue { get { return qcomSeq; } }
        public int FastChargePolicyValue { get { return fastChargePolicy; } }
        // v3.2.0.0 SE: 80% battery health protection / bypass charging bridge
        public bool ChargeLimitEnabledValue { get { return chargeLimitEnable != 0; } }
        public int ChargeLimitPercentValue { get { return chargeLimitPercent; } }
        public bool ChargeLimitBypassOnceParamValue { get { return chargeLimitBypassOnce != 0; } }
        public bool QcomChargeLimitActiveValue { get { return qcomChargeLimitActive != 0u; } }
        public bool QcomChargeLimitBypassOnceValue { get { return qcomChargeLimitBypassOnce != 0u; } }
        public uint QcomChargeLimitPctValue { get { return qcomChargeLimitPct; } }
        public bool ChargeLimitBypassOnceActive
        {
            get
            {
                return chargeLimitEnable != 0 && ((chargeLimitBypassOnce != 0) || (qcomChargeLimitBypassOnce != 0u));
            }
        }
        public string ChargeLimitBadgeText
        {
            get
            {
                return QcomPowerChargeLimit.StatusBadge(
                    chargeLimitEnable != 0,
                    chargeLimitBypassOnce != 0,
                    qcomChargeLimitActive,
                    qcomChargeLimitBypassOnce,
                    qcomChargeLimitPct);
            }
        }
        // v3.6.0.0 SE: E-Bank Mode live snapshot bridge (zero UI-thread SCM / WMI IO)
        public bool EBankModeActiveValue
        {
            get { LiveTelemetrySnapshot s = telemetry; return s != null && s.EBankActive; }
        }
        public string EBankServiceSummaryValue
        {
            get { LiveTelemetrySnapshot s = telemetry; return s != null && s.EBankServiceSummary != null ? s.EBankServiceSummary : ArmouryEBankManager.SummarySleepText; }
        }
        public string EBankUKeySummaryValue
        {
            get { LiveTelemetrySnapshot s = telemetry; return s != null && s.EBankUKeySummary != null ? s.EBankUKeySummary : ArmouryEBankManager.UKeyNoneText; }
        }
        public string EBankStatusLineValue
        {
            get
            {
                LiveTelemetrySnapshot s = telemetry;
                if (s != null && s.EBankStatusLine != null) return s.EBankStatusLine;
                return ArmouryEBankManager.BuildStatusLine(ArmouryEBankManager.SummarySleepText, ArmouryEBankManager.UKeyNoneText);
            }
        }
        public string EBankSummaryValue
        {
            get
            {
                return EBankServiceSummaryValue + " \u00b7 U \u76fe\uff1a" + EBankUKeySummaryValue;
            }
        }
        // v3.7.6.0 SE: E-Bank busy lock + admin/script self-check state
        public bool EBankBusyValue
        {
            get { return Thread.VolatileRead(ref ebankBusy) != 0; }
        }
        public bool EBankAdminOkValue
        {
            get { LiveTelemetrySnapshot s = telemetry; return s != null && s.EBankAdminOk; }
        }
        public bool EBankScriptAvailableValue
        {
            get { LiveTelemetrySnapshot s = telemetry; return s != null && s.EBankScriptAvailable; }
        }
        public int PerfProfileValue { get { return perfProfile; } }
        public int ScenarioRefreshModeValue { get { return scenarioMode; } }
        public string ScenarioGameWhitelistValue { get { return scenarioGameWhitelist; } }
        public bool ScenarioAcOnlineValue { get { return scenarioAcOnline; } }
        public bool ScenarioFullscreenGameValue { get { return scenarioFullscreenGame; } }
        public string ScenarioForegroundProcValue { get { return scenarioForegroundProc; } }
        public string ScenarioMatchReasonValue { get { return scenarioMatchReason; } }
        public int ScenarioTargetHzValue { get { return ScenarioRefresh.TargetHz(scenarioMode, scenarioAcOnline, scenarioFullscreenGame); } }
        public int VolumePctValue { get { return volumePct; } }
        public bool VolumeMutedValue { get { return volumeMuted; } }
        public int CurWidth { get { return curW; } }
        public int CurHeight { get { return curH; } }
        public int AppliedKelvinValue { get { return appliedKelvin; } }
        public int CurrentBrightnessPctValue { get { return currentBrightnessPct; } }
        public int PogoBattRaw { get { return pogoBatt; } }
        public bool BtConnectedValue { get { return btConnected; } }
        public string BtNameText { get { return btName; } }
        public bool BtViaBleValue { get { return btViaBle; } }
        public int CpuPctValue { get { return cpuPct; } }
        public int RamPctValue { get { return ramPct; } }
        public bool HotkeyRegistered { get { return armouryHotkey != null && armouryHotkey.Registered; } }
        public bool QuickVisible { get { return armouryQuick != null && armouryQuick.Visible; } }
        public bool DashboardVisible { get { return armouryDashboard != null && armouryDashboard.Visible; } }

        // v3.3.0.0 SE: in-memory telemetry snapshot (zero blocking I/O for UI readers)
        public LiveTelemetrySnapshot Telemetry { get { return telemetry; } }
        public bool HotkeysEnabledValue { get { return hotkeysEnabled; } }
        public bool HotkeysWinAltRegistered { get { return armouryHotkey != null && armouryHotkey.WinAltRegistered; } }
        public bool SunsetAutoWarmEnabledValue { get { return sunsetAutoWarmEnabled; } }
        public bool SunsetWarmActive { get { return sunsetWarmActive; } }
        public int NightUltraDimPctValue { get { return nightUltraDimPct; } }
        public int DpiScalePctValue { get { return dpiScalePct; } }
        public string DpiStatusText { get { return dpiStatus; } }
        public int ColorPresetValue { get { return colorPreset; } }
        public int NightContrastPctValue { get { return nightContrastPct; } }
        public bool PerAppAutoProfileEnabledValue { get { return perAppEnabled; } }
        public bool PerAppGameAutoBypassValue { get { return perAppGameBypass; } }
        public string PerAppStatusText
        {
            get
            {
                if (!perAppEnabled) return "\u672a\u542f\u7528";
                if (perAppActiveKind.Length == 0) return "\u5c31\u7eea \u00b7 \u7b49\u5f85\u524d\u53f0\u5e94\u7528";
                return (perAppActiveKind == "game" ? "\u6e38\u620f\u6a21\u5f0f \u00b7 " : "\u529e\u516c\u6a21\u5f0f \u00b7 ") + perAppActiveProc;
            }
        }

        public void SaveConfigPublic()
        {
            configDirty = true;
            SaveConfigNow();
        }

        private void EnsureArmouryQuick()
        {
            if (armouryQuick != null || exiting) return;
            try { armouryQuick = new CommandCenterOverlayForm(this); } catch (Exception ex) { AppLog.Write("ArmouryQuick init error: " + ex.Message); }
        }

        private void EnsureArmouryDashboard()
        {
            if (armouryDashboard != null || exiting) return;
            try { armouryDashboard = new ArmouryDashboardForm(this); } catch (Exception ex) { AppLog.Write("ArmouryDashboard init error: " + ex.Message); }
        }

        public void ShowQuickCommandCenter()
        {
            if (exiting) return;
            EnsureArmouryQuick();
            if (form != null && form.Visible) form.HideFlyout();
            PokeTelemetryWorker();
            if (armouryQuick != null) armouryQuick.ShowOverlay();
        }

        public void HideQuickCommandCenter()
        {
            if (armouryQuick != null) armouryQuick.HideOverlay();
        }

        public void ToggleQuickCommandCenterFromTray()
        {
            if (exiting) return;
            EnsureArmouryQuick();
            if (armouryQuick == null) return;
            if (armouryQuick.Visible)
            {
                armouryQuick.HideOverlay();
                return;
            }
            if (armouryQuick.LastDeactivateHideUtc > DateTime.MinValue &&
                (DateTime.UtcNow - armouryQuick.LastDeactivateHideUtc).TotalMilliseconds < 260.0)
            {
                return;
            }
            if (form != null && form.Visible) form.HideFlyout();
            PokeTelemetryWorker();
            armouryQuick.ShowOverlay();
        }

        // ---------------------------------------------------------------- v3.7.0.0 SE 3x4 overlay tile layout

        public string[] GetOverlayTileIds()
        {
            return OverlayTileCatalog.ParseLayout(config.OverlayTileIds);
        }

        public void SetOverlayTileIds(string[] ids)
        {
            config.OverlayTileIds = OverlayTileCatalog.NormalizeLayoutArray(ids);
            configDirty = true;
            SaveConfigNow();
            AppLog.Write("OverlayTileIds=" + config.OverlayTileIds);
            SyncUi();
            if (armouryQuick != null && !armouryQuick.Visible) armouryQuick.RefreshLive();
        }

        public void SetOverlayTileSlot(int slotIndex, string tileId)
        {
            if (slotIndex < 0 || slotIndex >= OverlayTileCatalog.SlotCount) return;
            tileId = OverlayTileCatalog.NormalizeId(tileId);
            if (tileId.Length == 0) return;
            string[] ids = GetOverlayTileIds();
            int existing = -1;
            for (int i = 0; i < ids.Length; i++)
            {
                if (ids[i] == tileId) { existing = i; break; }
            }
            if (existing == slotIndex) return;
            if (existing >= 0)
            {
                // Never allow duplicate tiles: swap the two slots.
                string tmp = ids[slotIndex];
                ids[slotIndex] = tileId;
                ids[existing] = tmp;
            }
            else
            {
                ids[slotIndex] = tileId;
            }
            SetOverlayTileIds(ids);
        }

        public void ResetOverlayTileIds()
        {
            config.OverlayTileIds = OverlayTileCatalog.DefaultCsv;
            configDirty = true;
            SaveConfigNow();
            AppLog.Write("OverlayTileIds reset to default");
            SyncUi();
            if (armouryQuick != null && !armouryQuick.Visible) armouryQuick.RefreshLive();
        }

        public void ShowOverlayCustomizer()
        {
            if (exiting) return;
            try
            {
                modalDepth++;
                try
                {
                    using (ArmouryOverlayCustomizerForm dlg = new ArmouryOverlayCustomizerForm(this))
                    {
                        if (armouryQuick != null && armouryQuick.Visible) dlg.ShowDialog(armouryQuick);
                        else dlg.ShowDialog();
                    }
                }
                finally
                {
                    modalDepth--;
                }
                if (armouryQuick != null)
                {
                    armouryQuick.RefreshLive();
                    if (armouryQuick.Visible) { try { armouryQuick.Activate(); } catch { } }
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("ShowOverlayCustomizer error: " + ex.Message);
            }
        }

        public void ShowArmouryDashboard()
        {
            if (exiting) return;
            EnsureArmouryDashboard();
            if (armouryQuick != null && armouryQuick.Visible) armouryQuick.HideOverlay();
            if (form != null && form.Visible) form.HideFlyout();
            PokeTelemetryWorker();
            if (armouryDashboard != null) armouryDashboard.ShowDashboard();
        }

        public void SetPerfProfile(int profile)
        {
            SetPerfProfileInternal(profile, true);
        }

        private void SetPerfProfileInternal(int profile, bool persist)
        {
            profile = Utils.ClampInt(profile, 0, 2);
            string err;
            bool ok = ArmouryPerfPolicy.WriteProfile(profile, out err);
            string hwErr;
            bool hwOk = ArmouryPerfPolicy.ApplyHardwareProfile(profile, out hwErr);
            if (ok || hwOk)
            {
                perfProfile = profile;
                if (persist)
                {
                    config.PerfProfile = profile;
                    configDirty = true;
                }
                AppLog.Write("SM8550Perf ThermalProfile=" + profile + " PrimeCapKhz=" + ArmouryPerfPolicy.PrimeCapKhz(profile)
                    + " (" + ArmouryPerfPolicy.ShortLabel(profile) + ") registry=" + (ok ? "ok" : "fail:" + err)
                    + " hwIoctl=" + (hwOk ? "ok" : "fail:" + hwErr));
                if (ok) Native.BroadcastSettingChangeTimeout("SM8550Perf", 120u);
                ArmouryPerfPolicy.ApplyWindowsPowerPlan(profile);
            }
            else
            {
                AppLog.Write("SM8550Perf ThermalProfile=" + profile + " write failed: " + err + " hw=" + hwErr);
                if (config.ShowNotifications) Notify("\u6027\u80fd\u6a21\u5f0f", "\u5199\u5165\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
            }
            perfProfile = persist ? ArmouryPerfPolicy.ReadProfile(perfProfile) : profile;
            if (persist) SaveConfigNow();
            PokeTelemetryWorker();
            SyncUi();
        }

        public void CyclePerfProfile()
        {
            int next = (perfProfile + 1) % 3;
            SetPerfProfile(next);
        }

        public void CycleRefreshRateSmart()
        {
            if (config.AutoDrrEnabled)
            {
                SetAutoDrr(false);
                SetScenarioRefreshMode(ScenarioRefresh.ModeOff);
                ApplyHz(60);
                return;
            }
            if (scenarioMode == ScenarioRefresh.ModePowerSave)
            {
                SetScenarioRefreshMode(ScenarioRefresh.ModeSmooth);
                return;
            }
            if (scenarioMode == ScenarioRefresh.ModeSmooth)
            {
                SetScenarioRefreshMode(ScenarioRefresh.ModeOff);
                ApplyHz(60);
                return;
            }
            int idx = Array.IndexOf(HzValues, curHz);
            if (idx >= 0 && idx < HzValues.Length - 1)
            {
                ApplyHz(HzValues[idx + 1]);
            }
            else
            {
                SetScenarioRefreshMode(ScenarioRefresh.ModePowerSave);
            }
        }

        public void CycleScenarioRefreshMode()
        {
            int next;
            if (scenarioMode == ScenarioRefresh.ModeOff) next = ScenarioRefresh.ModePowerSave;
            else if (scenarioMode == ScenarioRefresh.ModePowerSave) next = ScenarioRefresh.ModeSmooth;
            else next = ScenarioRefresh.ModeOff;
            SetScenarioRefreshMode(next);
        }

        public void CycleFastChargePolicy()
        {
            int next;
            if (fastChargePolicy == QcomPowerPolicy.ModeAuto) next = QcomPowerPolicy.ModeBalanced;
            else if (fastChargePolicy == QcomPowerPolicy.ModeBalanced) next = QcomPowerPolicy.ModeConservative;
            else next = QcomPowerPolicy.ModeAuto;
            SetFastChargePolicy(next);
        }

        public void CycleNightLightPreset()
        {
            if (!config.NightLightEnabled)
            {
                SetPresetKelvin(5000);
                return;
            }
            int k = config.NightLightKelvin;
            if (k > 5000) SetPresetKelvin(5000);
            else if (k > 4000) SetPresetKelvin(4000);
            else if (k > 3200) SetPresetKelvin(3200);
            else DisableNightLight();
        }

        public void CycleEqPreset()
        {
            SetEqPreset((config.EqPreset + 1) % 4);
        }

        public void CycleMonitorHudMode()
        {
            int next = (config.MonitorHudMode + 1) % 3;
            SetMonitorHudMode(next);
        }

        public void SetMonitorHudMode(int mode)
        {
            mode = Utils.ClampInt(mode, 0, 2);
            config.MonitorHudMode = mode;
            configDirty = true;
            SaveConfigNow();
            UpdateHudSnapshot();
            SyncUi();
        }

        public void SetMonitorHudCorner(int corner)
        {
            config.MonitorHudCorner = Utils.ClampInt(corner, 0, 3);
            configDirty = true;
            SaveConfigNow();
            UpdateHudSnapshot();
            SyncUi();
        }

        public void SetMonitorHudOpacity(int pct)
        {
            config.MonitorHudOpacity = Utils.ClampInt(pct, 35, 100);
            configDirty = true;
            SaveConfigNow();
            UpdateHudSnapshot();
        }

        public void SetMonitorHudInsetPx(int px)
        {
            config.MonitorHudInsetPx = Utils.ClampInt(px, 24, 140);
            configDirty = true;
            SaveConfigNow();
            UpdateHudSnapshot();
        }

        private static void SendVkTap(byte vk)
        {
            try
            {
                Native.keybd_event(vk, 0, 0u, UIntPtr.Zero);
                Native.keybd_event(vk, 0, Native.KEYEVENTF_KEYUP, UIntPtr.Zero);
            }
            catch { }
        }

        public void SetVolumePct(int pct)
        {
            pct = Utils.ClampInt(pct, 0, 100);
            int diff = pct - volumePct;
            if (Math.Abs(diff) >= 2)
            {
                int steps = Math.Abs(diff) / 5;
                if (steps < 1) steps = 1;
                if (steps > 12) steps = 12;
                byte vk = diff > 0 ? Native.VK_VOLUME_UP : Native.VK_VOLUME_DOWN;
                for (int i = 0; i < steps; i++) SendVkTap(vk);
            }
            volumePct = pct;
            config.VolumePct = pct;
            if (pct > 0 && volumeMuted)
            {
                volumeMuted = false;
                config.VolumeMuted = false;
            }
            configDirty = true;
        }

        public void ToggleVolumeMute()
        {
            SendVkTap(Native.VK_VOLUME_MUTE);
            volumeMuted = !volumeMuted;
            config.VolumeMuted = volumeMuted;
            configDirty = true;
            SyncUi();
        }

        // =====================================================================
        // v3.3.0.0 SE: background telemetry worker + atomic snapshot swap
        // =====================================================================
        public void PokeTelemetryWorker()
        {
            try
            {
                AutoResetEvent ev = telemetryWake;
                if (ev != null) ev.Set();
            }
            catch { }
        }

        private void StartTelemetryWorker()
        {
            try
            {
                telemetryStop = false;
                telemetryWake = new AutoResetEvent(false);
                telemetryThread = new Thread(TelemetryWorkerLoop);
                telemetryThread.IsBackground = true;
                telemetryThread.Name = "CaihongTelemetry";
                telemetryThread.Priority = ThreadPriority.BelowNormal;
                telemetryThread.Start();
                AppLog.Write("Telemetry worker started (1000ms when UI/HUD visible, 3000ms hidden)");
            }
            catch (Exception ex)
            {
                AppLog.Write("Telemetry worker start error: " + ex.Message);
            }
        }

        private void StopTelemetryWorker()
        {
            telemetryStop = true;
            try { PokeTelemetryWorker(); } catch { }
            try
            {
                Thread t = telemetryThread;
                if (t != null && t.IsAlive) t.Join(400);
            }
            catch { }
            telemetryThread = null;
        }

        private void TelemetryWorkerLoop()
        {
            while (!telemetryStop)
            {
                try
                {
                    LiveTelemetrySnapshot snap = CaptureTelemetry();
                    telemetry = snap; // atomic reference swap; a published snapshot is never mutated
                }
                catch (Exception ex)
                {
                    AppLog.Write("Telemetry capture error: " + ex.Message);
                }
                int waitMs = telemetryFastCadence != 0 ? 1000 : 3000;
                try
                {
                    AutoResetEvent ev = telemetryWake;
                    if (ev != null) ev.WaitOne(waitMs);
                    else Thread.Sleep(waitMs);
                }
                catch { Thread.Sleep(waitMs); }
            }
        }

        private static double Clamp01D(double v)
        {
            if (v < 0.0) return 0.0;
            if (v > 1.0) return 1.0;
            return v;
        }

        // Runs ONLY on the CaihongTelemetry background thread: all blocking IO lives here.
        private LiveTelemetrySnapshot CaptureTelemetry()
        {
            LiveTelemetrySnapshot s = new LiveTelemetrySnapshot();
            s.Sequence = (long)Interlocked.Increment(ref telemetrySeq);
            s.CapturedUtc = DateTime.UtcNow;

            // 1) CPU %: Win32 GetSystemTimes delta (sub-millisecond, no process spawn)
            try { s.CpuPct = ArmourySystemMonitor.ReadCpuPercent(); } catch { s.CpuPct = -1; }
            try { s.RamPct = ArmourySystemMonitor.ReadRamPercent(); } catch { s.RamPct = -1; }

            // 2) CPU MHz / temp: SM8550Perf IOCTL_PERF_GET_STATUS -> PERF_STATUS_OUT (68 bytes)
            try
            {
                Sm8550PerfStatus perf = Sm8550PerfDevice.GetStatus();
                if (perf != null && perf.Valid)
                {
                    s.PerfValid = true;
                    s.PerfThermalZone = (int)perf.ThermalZone;
                    s.MaxTempMc = perf.MaxTempMc;
                    s.X4Mhz = (int)(perf.X4Khz / 1000u);
                    s.A720HMhz = (int)(perf.A720HKhz / 1000u);
                    s.A720LMhz = (int)(perf.A720LKhz / 1000u);
                    s.A520Mhz = (int)(perf.A520Khz / 1000u);
                    uint peak = perf.X4Khz;
                    if (perf.A720HKhz > peak) peak = perf.A720HKhz;
                    if (perf.A720LKhz > peak) peak = perf.A720LKhz;
                    if (perf.A520Khz > peak) peak = perf.A520Khz;
                    s.CpuMhz = (int)(peak / 1000u);
                    if (perf.MaxTempMc > -40000 && perf.MaxTempMc < 150000) s.CpuTempC = perf.MaxTempMc / 1000;
                }
            }
            catch { }

            // 3) GPU % / MHz / temp: tail-read ONLY last 8192 bytes of adreno750.log
            try
            {
                AdrenoLog.Telemetry g = AdrenoLog.ReadTail();
                if (g != null)
                {
                    s.GpuValid = g.Valid;
                    s.GpuHasFreq = g.HasFreq;
                    s.GpuHasTemp = g.HasTemp;
                    s.GpuMhz = g.HasFreq ? g.FreqMhz : 0;
                    s.GpuTempC = g.TempC;
                    s.GpuPct = g.BusyPct;
                    s.GpuThrottleCount = g.ThrottleCount;
                }
            }
            catch { }

            // 4) Battery + QcomPower\State + policy parameters (registry reads, worker only)
            try
            {
                SYSTEM_POWER_STATUS sps;
                if (Native.GetSystemPowerStatus(out sps))
                {
                    s.BattFlag = sps.BatteryFlag;
                    s.BattAc = sps.ACLineStatus == 1;
                    s.BattPct = sps.BatteryLifePercent <= 100 ? (int)sps.BatteryLifePercent : -1;
                }
            }
            catch { }
            try
            {
                QcomPowerTelemetry t;
                bool ok = QcomPowerState.Read(out t);
                s.QcomPowerOk = ok;
                if (ok)
                {
                    s.QcomUsbVoltMv = t.UsbVoltMv;
                    s.QcomUsbCurrMa = t.UsbCurrMa;
                    s.QcomUsbPowerMw = t.UsbPowerMw;
                    s.QcomFastChargeMode = t.FastChargeMode;
                    s.QcomPowerMaxW = t.PowerMaxW;
                    s.QcomSc8547Ready = t.Sc8547Ready != 0u;
                    s.QcomBattVoltMv = t.BattVoltMv;
                    s.QcomBattCurrMa = t.BattCurrMa;
                    s.QcomBattPowerMw = t.BattPowerMw;
                    s.QcomBattTempDeciC = t.BattTempDeciC;
                    s.QcomPdRequestedMv = t.PdRequestedMv;
                    s.QcomQcRequestedMv = t.QcRequestedMv;
                    s.QcomThermalSuspended = t.ThermalSuspended != 0u;
                    s.QcomAppliedIclMa = t.AppliedIclMa;
                    s.QcomTargetIclMa = t.TargetIclMa;
                    s.QcomAppliedFccMa = t.AppliedFccMa;
                    s.QcomTargetFccMa = t.TargetFccMa;
                    s.QcomAppliedFvMv = t.AppliedFvMv;
                    s.QcomLastSetRc = t.LastSetRc;
                    s.QcomSeq = t.Seq;
                    s.ChargeLimitStateValid = true;
                    s.QcomChargeLimitActive = t.ChargeLimitActive != 0u ? 1u : 0u;
                    s.QcomChargeLimitBypassOnce = t.ChargeLimitBypassOnce != 0u ? 1u : 0u;
                    s.QcomChargeLimitPct = (t.ChargeLimitPct >= (uint)QcomPowerChargeLimit.MinPercent && t.ChargeLimitPct <= (uint)QcomPowerChargeLimit.MaxPercent)
                        ? t.ChargeLimitPct : (uint)QcomPowerChargeLimit.DefaultPercent;
                }
                // 80% charge-limit live state read independently (works even if State key is absent)
                uint clActive;
                uint clBypass;
                uint clPct;
                if (QcomPowerChargeLimit.ReadState(out clActive, out clBypass, out clPct))
                {
                    s.ChargeLimitStateValid = true;
                    s.QcomChargeLimitActive = clActive;
                    s.QcomChargeLimitBypassOnce = clBypass;
                    s.QcomChargeLimitPct = clPct;
                }
                s.FastChargePolicy = QcomPowerPolicy.Read();
                s.ChargeLimitEnable = QcomPowerChargeLimit.ReadEnable() ? 1 : 0;
                s.ChargeLimitPercent = QcomPowerChargeLimit.ReadPercent();
                s.ChargeLimitBypassOnce = QcomPowerChargeLimit.ReadBypassOnce() ? 1 : 0;
            }
            catch { }

            // 5) Whole-system power (W) from real PMIC QcomPower\State values
            //    On battery: |BattPowerMw|. Plugged in: UsbPowerMw - max(0, BattPowerMw).
            double sysW = 0.0;
            bool sysValid = false;
            if (s.QcomPowerOk)
            {
                if (s.QcomUsbPowerMw == 0u)
                {
                    if (s.QcomBattPowerMw != 0)
                    {
                        sysW = Math.Abs((double)s.QcomBattPowerMw) / 1000.0;
                        sysValid = true;
                    }
                    else if (s.QcomBattVoltMv > 0u && s.QcomBattCurrMa != 0)
                    {
                        sysW = Math.Abs((double)s.QcomBattVoltMv * (double)s.QcomBattCurrMa) / 1000000.0;
                        sysValid = true;
                    }
                }
                else
                {
                    sysW = Math.Max(1.0, ((double)s.QcomUsbPowerMw - Math.Max(0, s.QcomBattPowerMw)) / 1000.0);
                    sysValid = true;
                }
            }
            s.SystemPowerValid = sysValid && sysW > 0.0;
            s.SystemPowerW = s.SystemPowerValid ? sysW : 0.0;

            // 6) SM8650 physics-calibrated CPU dynamic power model (0.3W idle .. 9.5W full)
            double util = s.CpuPct >= 0 ? (double)s.CpuPct / 100.0 : 0.0;
            double freqLoad;
            if (s.PerfValid)
            {
                double x4 = Clamp01D((double)s.X4Mhz / 3300.0);
                double a720h = Clamp01D((double)s.A720HMhz / 3200.0);
                double a720l = Clamp01D((double)s.A720LMhz / 3000.0);
                double a520 = Clamp01D((double)s.A520Mhz / 2270.0);
                freqLoad = Clamp01D((x4 * 1.0 + a720h * 0.9 + a720l * 0.8 + a520 * 0.5) / 3.2);
            }
            else
            {
                freqLoad = util;
            }
            s.CpuPowerW = 0.30 + 9.20 * util * (0.15 + 0.85 * freqLoad);

            // 7) Adreno 750 dynamic GPU power model (0.15W idle .. 7.5W at 903MHz full load)
            double gf = Clamp01D(((double)s.GpuMhz - 231.0) / (903.0 - 231.0));
            double gu = s.GpuPct >= 0 ? (double)s.GpuPct / 100.0 : gf;
            s.GpuPowerW = 0.15 + 7.35 * gu * (0.25 + 0.75 * gf);

            // 8) Bound the CPU/GPU models by the real whole-system draw
            if (s.SystemPowerValid)
            {
                if (s.CpuPowerW > s.SystemPowerW * 0.85) s.CpuPowerW = s.SystemPowerW * 0.85;
                if (s.CpuPowerW + s.GpuPowerW > s.SystemPowerW * 0.92)
                {
                    double room = s.SystemPowerW * 0.92 - s.CpuPowerW;
                    if (room < 0.0) room = 0.0;
                    if (s.GpuPowerW > room) s.GpuPowerW = room;
                }
            }

            // 9) v3.6.0.0 SE: E-Bank Mode (SCM query every capture + USB U-Key scan cached ~5s)
            try
            {
                ArmouryEBankStatus ebs = ArmouryEBankManager.QueryStatus();
                s.EBankInstalledCount = ebs.InstalledCount;
                s.EBankRunningCount = ebs.RunningCount;
                s.EBankActive = ebs.IsActive;
                s.EBankServiceSummary = ebs.ServiceSummary;
            }
            catch
            {
                s.EBankServiceSummary = ArmouryEBankManager.SummarySleepText;
            }
            try
            {
                if (lastUKeyScanUtc == DateTime.MinValue || (DateTime.UtcNow - lastUKeyScanUtc).TotalMilliseconds >= 5000.0)
                {
                    cachedUKeySummary = ArmouryEBankManager.DetectConnectedUKeys();
                    lastUKeyScanUtc = DateTime.UtcNow;
                }
            }
            catch { }
            s.EBankUKeySummary = cachedUKeySummary != null ? cachedUKeySummary : ArmouryEBankManager.UKeyNoneText;
            s.EBankStatusLine = ArmouryEBankManager.BuildStatusLine(s.EBankServiceSummary, s.EBankUKeySummary);
            try
            {
                // v3.7.6.0 SE: E-Bank admin self-check + OptimizeBankEBank.ps1 availability
                s.EBankAdminOk = ArmouryEBankManager.IsProcessElevated();
                s.EBankScriptAvailable = ArmouryEBankManager.FindOptimizeScript().Length > 0;
            }
            catch
            {
                s.EBankAdminOk = false;
                s.EBankScriptAvailable = false;
            }
            return s;
        }

        // UI thread: copy the latest immutable snapshot into legacy fields (pure memory, zero IO)
        private void ApplyTelemetrySnapshot(LiveTelemetrySnapshot s)
        {
            if (s == null) return;
            if (s.Sequence == lastSnapshotAppliedSeq) return;
            lastSnapshotAppliedSeq = s.Sequence;
            lastSnapshotAppliedUtc = DateTime.UtcNow;

            cpuPct = s.CpuPct;
            ramPct = s.RamPct;
            battPct = s.BattPct;
            battAc = s.BattAc;
            battFlag = s.BattFlag;

            qcomPowerOk = s.QcomPowerOk;
            qcomUsbVoltMv = s.QcomUsbVoltMv;
            qcomUsbCurrMa = s.QcomUsbCurrMa;
            qcomUsbPowerMw = s.QcomUsbPowerMw;
            qcomFastChargeMode = s.QcomFastChargeMode;
            qcomPowerMaxW = s.QcomPowerMaxW;
            qcomSc8547Ready = s.QcomSc8547Ready;
            qcomBattVoltMv = s.QcomBattVoltMv;
            qcomBattCurrMa = s.QcomBattCurrMa;
            qcomBattPowerMw = s.QcomBattPowerMw;
            qcomBattTempDeciC = s.QcomBattTempDeciC;
            qcomPdRequestedMv = s.QcomPdRequestedMv;
            qcomQcRequestedMv = s.QcomQcRequestedMv;
            qcomThermalSuspended = s.QcomThermalSuspended;
            qcomAppliedIclMa = s.QcomAppliedIclMa;
            qcomTargetIclMa = s.QcomTargetIclMa;
            qcomAppliedFccMa = s.QcomAppliedFccMa;
            qcomTargetFccMa = s.QcomTargetFccMa;
            qcomAppliedFvMv = s.QcomAppliedFvMv;
            qcomLastSetRc = s.QcomLastSetRc;
            qcomSeq = s.QcomSeq;
            qcomChargeLimitActive = s.QcomChargeLimitActive;
            qcomChargeLimitBypassOnce = s.QcomChargeLimitBypassOnce;
            qcomChargeLimitPct = s.QcomChargeLimitPct;
            fastChargePolicy = s.FastChargePolicy;
            chargeLimitEnable = s.ChargeLimitEnable;
            chargeLimitPercent = s.ChargeLimitPercent;
            chargeLimitBypassOnce = s.ChargeLimitBypassOnce;

            AdrenoLog.Telemetry ng = new AdrenoLog.Telemetry();
            ng.Valid = s.GpuValid;
            ng.HasFreq = s.GpuHasFreq;
            ng.HasTemp = s.GpuHasTemp;
            ng.FreqMhz = s.GpuMhz;
            ng.TempC = s.GpuTempC;
            ng.BusyPct = s.GpuPct;
            ng.ThrottleCount = s.GpuThrottleCount;
            gpu = ng;
        }

        // ---------------------------------------------------------------- v3.3.0.0 SE toggles & automation

        public void SetHotkeysEnabled(bool enabled)
        {
            if (hotkeysEnabled == enabled) return;
            hotkeysEnabled = enabled;
            config.HotkeysEnabled = enabled;
            configDirty = true;
            if (armouryHotkey != null)
            {
                bool ok = armouryHotkey.SetWinAltHotkeys(enabled);
                AppLog.Write("Global hotkeys Win+Alt+C/R/B enabled=" + enabled + " registered=" + ok);
            }
            SaveConfigNow();
            SyncUi();
        }

        public void SetSunsetAutoWarmEnabled(bool enabled)
        {
            sunsetAutoWarmEnabled = enabled;
            config.SunsetAutoWarmEnabled = enabled;
            configDirty = true;
            AppLog.Write("SunsetAutoWarm enabled=" + enabled + " (19:00-07:00 -> 4500K)");
            CheckSunsetAutoWarm();
            SaveConfigNow();
            SyncUi();
        }

        private void CheckSunsetAutoWarm()
        {
            int hour = DateTime.Now.Hour;
            bool window = hour >= 19 || hour < 7;
            if (sunsetAutoWarmEnabled && window && !sunsetWarmActive)
            {
                sunsetWarmActive = true;
                AppLog.Write("SunsetAutoWarm window active -> 4500K");
                ApplyNightLight(4500, true);
                nightStatus = "\u65e5\u843d\u81ea\u52a8\u6696\u8272 4500K (19:00-07:00)";
                SyncUi();
            }
            else if ((!sunsetAutoWarmEnabled || !window) && sunsetWarmActive)
            {
                sunsetWarmActive = false;
                AppLog.Write("SunsetAutoWarm window ended -> restore");
                if (config.NightLightEnabled) ApplyNightLight(config.NightLightKelvin, true);
                else ApplyNightLight(6500, false);
                SyncUi();
            }
        }

        public void SetNightUltraDimPct(int pct)
        {
            pct = Utils.ClampInt(pct, 0, 65);
            if (nightUltraDimPct == pct) return;
            nightUltraDimPct = pct;
            config.NightUltraDimPct = pct;
            configDirty = true;
            AppLog.Write("NightUltraDim=" + pct + "%");
            ApplyUltraDimOverlay();
            SaveConfigNow();
            SyncUi();
        }

        private void ApplyUltraDimOverlay()
        {
            if (exiting) return;
            if (nightUltraDimPct <= 0)
            {
                if (ultraDim != null) ultraDim.HideVeil();
                return;
            }
            if (ultraDim == null) ultraDim = new UltraDimOverlayForm();
            ultraDim.ShowVeil(nightUltraDimPct);
        }

        public void SetDpiPreset(int pct)
        {
            pct = AppConfig.ClampDpiPreset(pct);
            string err;
            bool ok = DpiPresetManager.ApplyPreset(pct, out err);
            if (ok)
            {
                dpiScalePct = pct;
                config.DpiScalePct = pct;
                configDirty = true;
                int lp = DpiPresetManager.PctToLogPixels(pct);
                dpiStatus = "\u5df2\u5199\u5165 LogPixels=" + lp + " (" + pct + "%) \u00b7 \u6ce8\u9500/\u91cd\u542f\u540e\u751f\u6548";
                AppLog.Write("DPI preset=" + pct + "% LogPixels=" + lp);
                if (config.ShowNotifications) Notify("DPI \u7f29\u653e", pct + "% \u5df2\u5199\u5165 (LogPixels=" + lp + ")\n\u6ce8\u9500\u6216\u91cd\u542f\u540e\u5b8c\u6574\u751f\u6548", ToolTipIcon.Info);
            }
            else
            {
                dpiStatus = "\u5e94\u7528\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef");
                AppLog.Write("DPI preset=" + pct + "% failed: " + err);
            }
            SaveConfigNow();
            SyncUi();
        }

        public static int ColorPresetContrast(int preset)
        {
            return preset == 1 ? 8 : 0;
        }

        public static int ColorPresetKelvin(int preset)
        {
            if (preset == 1) return 6800;
            if (preset == 2) return 4500;
            return 6500;
        }

        public static string ColorPresetLabel(int preset)
        {
            if (preset == 1) return "\u5f71\u9662\u9c9c\u8273 6800K";
            if (preset == 2) return "\u62a4\u773c\u9605\u8bfb 4500K";
            if (preset == 3) return "\u81ea\u5b9a\u4e49";
            return "\u6807\u51c6 sRGB 6500K";
        }

        public void SetColorPreset(int preset)
        {
            preset = Utils.ClampInt(preset, 0, 2);
            colorPreset = preset;
            config.ColorPreset = preset;
            nightContrastPct = ColorPresetContrast(preset);
            int kelvin = ColorPresetKelvin(preset);
            config.NightLightKelvin = kelvin;
            config.NightLightEnabled = preset != 0;
            configDirty = true;
            AppLog.Write("ColorPreset=" + preset + " (" + ColorPresetLabel(preset) + ") kelvin=" + kelvin + " contrast=" + nightContrastPct + "%");
            ApplyNightLight(kelvin, preset != 0);
            SaveConfigNow();
            SyncUi();
        }

        // Per-App Auto Profile runtime (checked on pollTimer, 500ms)
        public void SetPerAppAutoProfileEnabled(bool enabled)
        {
            if (perAppEnabled == enabled) return;
            perAppEnabled = enabled;
            PerAppProfileEngine.WriteEnabled(enabled);
            AppLog.Write("PerAppAutoProfile enabled=" + enabled);
            if (!enabled) LeavePerAppProfile();
            else perAppLastProbeUtc = DateTime.MinValue;
            SyncUi();
        }

        public void SetPerAppGameAutoBypass(bool enabled)
        {
            if (perAppGameBypass == enabled) return;
            perAppGameBypass = enabled;
            PerAppProfileEngine.WriteGameAutoBypass(enabled);
            AppLog.Write("PerApp GameAutoBypass80=" + enabled);
            SyncUi();
        }

        private static string GetForegroundProcessName()
        {
            try
            {
                IntPtr hwnd = Native.GetForegroundWindow();
                if (hwnd == IntPtr.Zero) return "";
                uint pid = 0u;
                Native.GetWindowThreadProcessId(hwnd, out pid);
                if (pid == 0u) return "";
                using (System.Diagnostics.Process pr = System.Diagnostics.Process.GetProcessById((int)pid))
                {
                    return pr.ProcessName == null ? "" : pr.ProcessName.ToLowerInvariant();
                }
            }
            catch { return ""; }
        }

        private void CheckPerAppProfile()
        {
            if (!perAppEnabled)
            {
                if (perAppActiveKind.Length > 0) LeavePerAppProfile();
                return;
            }
            if ((DateTime.UtcNow - perAppLastProbeUtc).TotalMilliseconds < 450.0) return;
            perAppLastProbeUtc = DateTime.UtcNow;
            string proc = GetForegroundProcessName();
            int kind = PerAppProfileEngine.Classify(proc);
            string newKind = kind == 2 ? "game" : (kind == 1 ? "office" : "");
            if (newKind.Length == 0)
            {
                if (perAppActiveKind.Length > 0) LeavePerAppProfile();
                return;
            }
            if (newKind == perAppActiveKind) { perAppActiveProc = proc; return; }

            if (perAppActiveKind.Length == 0)
            {
                perAppPrevProfile = perfProfile;
                perAppPrevBypassOnce = (chargeLimitBypassOnce != 0) || (qcomChargeLimitBypassOnce != 0u);
                perAppPrevChargeLimitEnable = chargeLimitEnable;
                perAppPrevChargeLimitPercent = chargeLimitPercent;
            }
            perAppActiveKind = newKind;
            perAppActiveProc = proc;

            if (kind == 2)
            {
                AppLog.Write("PerApp enter GAME: " + proc + " -> Turbo(2) + 144Hz");
                SetPerfProfileInternal(2, false);
                ApplyHz(144);
                if (perAppGameBypass && battAc && !perAppGameBypassApplied)
                {
                    ApplyGameBypass80(true);
                }
            }
            else
            {
                AppLog.Write("PerApp enter OFFICE: " + proc + " -> Silent(0)");
                SetPerfProfileInternal(0, false);
                if (scenarioMode != ScenarioRefresh.ModeOff)
                {
                    scenarioLastProbeUtc = DateTime.MinValue;
                    scenarioPendingHz = 0;
                    scenarioPendingSinceUtc = DateTime.MinValue;
                    CheckScenarioRefresh();
                }
            }
            SyncUi();
        }

        private void ApplyGameBypass80(bool enable)
        {
            string err;
            if (enable)
            {
                if (chargeLimitEnable == 0)
                {
                    bool ok = QcomPowerChargeLimit.WriteEnable(true, out err);
                    if (ok)
                    {
                        chargeLimitEnable = 1;
                        chargeLimitPercent = QcomPowerChargeLimit.DefaultPercent;
                        chargeLimitBypassOnce = 0;
                        perAppGameBypassApplied = true;
                        AppLog.Write("PerApp GAME auto 80% bypass enabled (plugged in)");
                        Native.BroadcastSettingChange("QcomPower");
                    }
                    else AppLog.Write("PerApp GAME auto 80% bypass write failed: " + err);
                }
                else
                {
                    // Already 80% protected: clear any one-time 100% override so the game runs off 80% bypass
                    if (chargeLimitBypassOnce != 0 || qcomChargeLimitBypassOnce != 0u)
                    {
                        bool ok = QcomPowerChargeLimit.WriteBypassOnce(0, out err);
                        if (ok)
                        {
                            chargeLimitBypassOnce = 0;
                            perAppGameBypassApplied = true;
                            AppLog.Write("PerApp GAME cleared one-time bypass -> 80% bypass");
                            Native.BroadcastSettingChange("QcomPower");
                        }
                    }
                }
            }
            else
            {
                perAppGameBypassApplied = false;
                bool ok = QcomPowerChargeLimit.WriteEnable(perAppPrevChargeLimitEnable != 0, out err);
                if (ok)
                {
                    chargeLimitEnable = perAppPrevChargeLimitEnable;
                    chargeLimitPercent = perAppPrevChargeLimitPercent;
                    chargeLimitBypassOnce = perAppPrevBypassOnce ? 1 : 0;
                    if (perAppPrevChargeLimitEnable != 0 && perAppPrevChargeLimitPercent != QcomPowerChargeLimit.DefaultPercent)
                    {
                        QcomPowerChargeLimit.WritePercent(perAppPrevChargeLimitPercent, out err);
                    }
                    AppLog.Write("PerApp GAME bypass restored -> enable=" + perAppPrevChargeLimitEnable + " pct=" + perAppPrevChargeLimitPercent);
                    Native.BroadcastSettingChange("QcomPower");
                }
            }
        }

        private void LeavePerAppProfile()
        {
            if (perAppActiveKind.Length == 0) return;
            string oldKind = perAppActiveKind;
            string oldProc = perAppActiveProc;
            perAppActiveKind = "";
            perAppActiveProc = "";
            int restore = perAppPrevProfile >= 0 ? perAppPrevProfile : config.PerfProfile;
            AppLog.Write("PerApp leave " + oldKind + " (" + oldProc + ") -> restore profile=" + restore);
            SetPerfProfileInternal(restore, false);
            perAppPrevProfile = -1;
            if (perAppGameBypassApplied) ApplyGameBypass80(false);
            if (scenarioMode != ScenarioRefresh.ModeOff)
            {
                scenarioLastProbeUtc = DateTime.MinValue;
                scenarioPendingHz = 0;
                scenarioPendingSinceUtc = DateTime.MinValue;
                CheckScenarioRefresh();
            }
            SyncUi();
        }

        public void UpdateHudSnapshot()
        {
            if (hudForm == null) return;
            try
            {
                // v3.3.0.0 SE: HUD reads ONLY the in-memory telemetry snapshot (zero IO).
                LiveTelemetrySnapshot s = telemetry;
                ArmouryHudSnapshot snap = new ArmouryHudSnapshot();
                snap.Mode = config.MonitorHudMode;
                snap.Corner = config.MonitorHudCorner;
                snap.OpacityPct = config.MonitorHudOpacity;
                snap.InsetPx = config.MonitorHudInsetPx;
                snap.GpuValid = s.GpuValid;
                snap.GpuHasFreq = s.GpuHasFreq;
                snap.GpuHasTemp = s.GpuHasTemp;
                snap.GpuMhz = s.GpuMhz;
                snap.GpuTempC = s.GpuTempC;
                snap.GpuPct = s.GpuPct;
                snap.CpuPct = s.CpuPct;
                snap.CpuMhz = s.CpuMhz;
                snap.CpuTempC = s.CpuTempC;
                snap.CpuPowerW = s.CpuPowerW;
                snap.GpuPowerW = s.GpuPowerW;
                snap.SystemPowerW = s.SystemPowerW;
                snap.SystemPowerValid = s.SystemPowerValid;
                snap.RamPct = s.RamPct;
                snap.CurW = curW;
                snap.CurH = curH;
                snap.CurHz = curHz;
                snap.BattPct = battPct;
                snap.BattAc = battAc;
                snap.BattWmiOk = battWmiOk;
                snap.BattChargeW = battChargeMw / 1000.0;
                snap.BattDischargeW = battDischargeMw / 1000.0;
                snap.QcomOk = qcomPowerOk;
                snap.UsbMv = qcomUsbVoltMv;
                snap.UsbMa = qcomUsbCurrMa;
                snap.UsbMw = qcomUsbPowerMw;
                snap.FcMode = qcomFastChargeMode;
                snap.PowerMaxW = qcomPowerMaxW;
                snap.Sc8547 = qcomSc8547Ready;
                snap.BattTempDeciC = qcomBattTempDeciC;
                snap.PogoAttached = pogoAttached;
                snap.PogoBatt = pogoBatt;
                snap.BleBridging = BleTouchpadBridge.IsBridging;
                snap.BleFrames = (int)BleTouchpadBridge.ForwardedFrames;
                // v3.2.0.0 SE: 80% battery health protection live badge for HUD
                snap.ChargeLimitEnable = chargeLimitEnable != 0;
                snap.ChargeLimitActive = qcomChargeLimitActive != 0u;
                snap.ChargeLimitBypassOnce = (chargeLimitEnable != 0) && ((chargeLimitBypassOnce != 0) || (qcomChargeLimitBypassOnce != 0u));
                snap.ChargeLimitPct = qcomChargeLimitPct;
                hudForm.UpdateSnapshot(snap);
            }
            catch { }
        }

        public string HostBtMacText
        {
            get
            {
                if (string.IsNullOrEmpty(hostBtMac)) return "\u4e3b\u673a MAC \u68c0\u6d4b\u4e2d\u2026";
                return "\u4e3b\u673a " + hostBtMac + (hostMacSynced ? " \u2713" : "");
            }
        }

        public string AudioOrientationText
        {
            get
            {
                string deg;
                if (curOrientation == 2) deg = "180\u00b0 \u5012\u7f6e";
                else if (curOrientation == 1) deg = "90\u00b0";
                else if (curOrientation == 3) deg = "270\u00b0";
                else deg = "0\u00b0 \u6b63\u5e38";
                if (!config.AutoSwapAudioOn180) return "\u65b9\u5411 " + deg + " \u00b7 \u81ea\u52a8\u7ffb\u8f6c\u5df2\u5173";
                return "\u65b9\u5411 " + deg + " \u00b7 " + (curOrientation == 2 ? "L/R \u5df2\u7ffb\u8f6c" : "L/R \u6b63\u5e38");
            }
        }

        public bool IsHzSupported(int hz)
        {
            if (hz == curHz) return true;
            return supportedHz.Contains(hz);
        }

        // ---------------------------------------------------------------- UI / lifecycle

        public void PostUi(Action action)
        {
            if (action == null) return;
            try
            {
                if (form != null && form.IsHandleCreated && !form.IsDisposed)
                {
                    form.BeginInvoke(action);
                }
            }
            catch { }
        }

        public void ToggleFlyoutFromTray()
        {
            if (exiting || form == null) return;
            if (form.Visible)
            {
                form.HideFlyout();
                return;
            }
            if ((DateTime.UtcNow - form.LastDeactivateHideUtc).TotalMilliseconds < 280.0) return;
            form.ShowNearTray();
        }

        public void ShowFlyout()
        {
            if (exiting || form == null) return;
            if (form.Visible)
            {
                form.Activate();
                return;
            }
            form.ShowNearTray();
        }

        public void OnFlyoutShown()
        {
            try
            {
                autoRotateOn = AutoRotationPref.ReadEnabled();
                RefreshPowerStatus();
                gpu = AdrenoLog.ReadTail();
                SyncUi();
                RequestBatteryWmi();
                RequestAlsRefresh();
                if (!pogoAttached) RequestBtStatusScan();
                if (!config.AutoBrightnessEnabled && (DateTime.UtcNow - brightnessCheckedAt).TotalMilliseconds > 1500.0)
                {
                    RequestBrightnessSync();
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("OnFlyoutShown error: " + ex.Message);
            }
        }

        public void OnFlyoutHidden()
        {
            configDirty = true;
            SaveConfigNow();
        }

        public void SyncUi()
        {
            try
            {
                if (form != null && !exiting) form.SyncAll();
                if (armouryQuick != null && armouryQuick.Visible) armouryQuick.RefreshLive();
                if (armouryDashboard != null && armouryDashboard.Visible) armouryDashboard.RefreshLive();
            }
            catch (Exception ex)
            {
                AppLog.Write("SyncUi error: " + ex.Message);
            }
        }

        public void Notify(string title, string text, ToolTipIcon icon)
        {
            if (tray == null || !tray.Visible || exiting) return;
            try
            {
                tray.ShowBalloonTip(2800, Utils.Truncate(title, 60), Utils.Truncate(text, 250), icon);
            }
            catch { }
        }

        // ---------------------------------------------------------------- Pogo / keyboard handoff

        private void PollPogo(bool initial)
        {
            bool attached;
            int seq;
            int batt;
            bool fromReg;
            PogoState.Read(out attached, out seq, out batt, out fromReg);

            bool had = hasPogoRead;
            bool prev = pogoAttached;

            pogoAttached = attached;
            pogoSeq = seq;
            pogoBatt = batt;
            pogoFromRegistry = fromReg;
            hasPogoRead = true;

            UpdateTrayPresentation();

            if (!initial && had && attached != prev)
            {
                HandlePogoTransition(attached);
            }
            if (attached)
            {
                string curKbMac;
                bool synced;
                PogoRegistry.ReadState(out curKbMac, out synced);
                if (!string.IsNullOrEmpty(curKbMac)) kbMac = curKbMac;
                hostMacSynced = synced;
                if (!initial) ScheduleHostBtMacSync(false, "attached");
            }
            if (form != null && form.Visible) form.RefreshTelemetry();
        }

        private static bool ApplyTouchKeyboardPreference(bool autoInvoke)
        {
            try
            {
                using (RegistryKey k = Registry.CurrentUser.CreateSubKey(@"Software\Microsoft\TabletTip\1.7"))
                {
                    if (k == null) return false;
                    k.SetValue("EnableDesktopModeAutoInvoke", autoInvoke ? 1 : 0, RegistryValueKind.DWord);
                }
                Native.BroadcastSettingChange("ShellState");
                Native.BroadcastSettingChange("TabletTip");
                return true;
            }
            catch (Exception ex)
            {
                AppLog.Write("ApplyTouchKeyboardPreference error: " + ex.Message);
                return false;
            }
        }

        private void HandlePogoTransition(bool attached)
        {
            if (attached)
            {
                bool ok = ApplyTouchKeyboardPreference(false);
                btConnected = false;
                btViaBle = false;
                btName = "";
                tabletModeActive = false;
                BeginApplyTabletMode(false, "attach");
                ScheduleHostBtMacSync(true, "attach");
                AppLog.Write("Pogo 0->1: desktop mode restored (touch keyboard auto-invoke=0, taskbar restore, host MAC sync, ok=" + ok + ")");
                if (config.ShowNotifications)
                {
                    Notify("\u78c1\u5438\u952e\u76d8\u5df2\u5438\u9644", "\u5207\u6362\u684c\u9762\u6a21\u5f0f (Pogo \u6709\u7ebf)\uff0c\u89e6\u6478\u952e\u76d8\u81ea\u52a8\u5f39\u51fa\u5df2\u5173\u95ed\u3002", ToolTipIcon.Info);
                }
                SyncUi();
                return;
            }

            // Detached: ALWAYS enter tablet mode first (taskbar auto-collapse + touch keyboard),
            // even when KeepDesktopModeWhenBtKeyboardConnected is true; only exit once a BT keyboard really connects.
            bool prefOk = ApplyTouchKeyboardPreference(true);
            tabletModeActive = true;
            btConnected = false;
            btViaBle = false;
            btName = "";
            BeginApplyTabletMode(true, "detach");
            string curKbMac;
            bool synced;
            PogoRegistry.ReadState(out curKbMac, out synced);
            if (!string.IsNullOrEmpty(curKbMac)) kbMac = curKbMac;
            hostMacSynced = synced;
            AppLog.Write("Pogo 1->0: tablet mode engaged (touch keyboard auto-invoke=1, ok=" + prefOk + ", autoCollapse=" + config.AutoCollapseTaskbarInTabletMode + ", keepDesktopOnBt=" + config.KeepDesktopModeWhenBtKeyboardConnected + ")");

            if (config.AutoReconnectBtKeyboard && TryBeginHandoff())
            {
                StartKeyboardHandoffWorker(true, true);
            }
            else
            {
                if (config.ShowNotifications) Notify("\u78c1\u5438\u952e\u76d8\u5df2\u62d4\u4e0b", "\u5207\u6362\u5e73\u677f\u6a21\u5f0f\uff0c\u4efb\u52a1\u680f\u81ea\u52a8\u6536\u8d77\u3001\u89e6\u6478\u952e\u76d8\u81ea\u52a8\u5f39\u51fa\u5df2\u5f00\u542f\u3002", ToolTipIcon.Info);
                SyncUi();
            }
        }

        private bool TryBeginHandoff()
        {
            return Interlocked.CompareExchange(ref handoffBusy, 1, 0) == 0;
        }

        public void RequestManualBtHandoff()
        {
            if (exiting) return;
            if (!TryBeginHandoff())
            {
                if (config.ShowNotifications) Notify("\u84dd\u7259\u952e\u76d8", "\u6b63\u5728\u914d\u5bf9 / \u91cd\u8fde\u4e2d\uff0c\u8bf7\u7a0d\u5019\u2026", ToolTipIcon.Info);
                return;
            }
            AppLog.Write("Manual BT keyboard handoff requested");
            StartKeyboardHandoffWorker(false, true);
            SyncUi();
        }

        private void StartKeyboardHandoffWorker(bool fromDetach, bool allowClassic)
        {
            string extra = config.BluetoothKeyboardName;
            bool keepDesktop = config.KeepDesktopModeWhenBtKeyboardConnected;
            bool showNotify = config.ShowNotifications;
            string kbMacLocal = kbMac;
            try
            {
                string k2;
                bool s2;
                PogoRegistry.ReadState(out k2, out s2);
                if (!string.IsNullOrEmpty(k2)) kbMacLocal = k2;
                hostMacSynced = s2;
            }
            catch { }

            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                try
                {
                    if (fromDetach) Thread.Sleep(600);
                    BleHelperResult ble = BleHelper.Run(kbMacLocal, extra, 15000);
                    bool bleConnected = ble != null && ble.Connected;
                    string bleName = ble != null && ble.DeviceName != null ? ble.DeviceName.Trim() : "";
                    AppLog.Write("BT handoff (" + (fromDetach ? "detach" : "manual") + "): BLE helper knownMac='" + (kbMacLocal ?? "") + "' connected=" + bleConnected + " timeout=" + (ble != null && ble.TimedOut) + " exit=" + (ble != null ? ble.ExitCode : -1) + " name='" + bleName + "'" + (ble != null && ble.PairInfo.Length > 0 ? " pair=" + ble.PairInfo : ""));
                    LogBleLines(ble, fromDetach);

                    bool connected = bleConnected;
                    bool viaBle = bleConnected;
                    string classicName = "";
                    uint classicRc = 0xFFFFFFFFu;
                    if (!connected && allowClassic)
                    {
                        try
                        {
                            List<BtKeyboard> list = Bluetooth.FindPairedKeyboards(extra);
                            BtKeyboard connectedKb = null;
                            BtKeyboard pairedKb = null;
                            for (int i = 0; i < list.Count; i++)
                            {
                                if (list[i].Connected && connectedKb == null) connectedKb = list[i];
                                if (!list[i].Connected && pairedKb == null) pairedKb = list[i];
                            }
                            if (connectedKb != null)
                            {
                                connected = true;
                                classicName = connectedKb.Name;
                                classicRc = 0u;
                            }
                            else if (pairedKb != null)
                            {
                                classicName = pairedKb.Name;
                                classicRc = Bluetooth.ConnectHidService(pairedKb);
                                if (classicRc == 0u)
                                {
                                    Thread.Sleep(700);
                                    List<BtKeyboard> verify = Bluetooth.FindPairedKeyboards(extra);
                                    for (int i = 0; i < verify.Count; i++)
                                    {
                                        if (verify[i].Connected)
                                        {
                                            connected = true;
                                            if (!string.IsNullOrEmpty(verify[i].Name)) classicName = verify[i].Name;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                        catch (Exception ex)
                        {
                            AppLog.Write("Classic BT HID fallback error: " + ex.Message);
                        }
                        AppLog.Write("Classic BT HID fallback (00001124): name='" + classicName + "' rc=0x" + classicRc.ToString("X8", CultureInfo.InvariantCulture) + " connected=" + connected);
                    }

                    bool finalConnected = connected;
                    bool finalViaBle = viaBle && finalConnected;
                    string finalName = bleName.Length > 0 ? bleName : classicName;
                    PostUi(delegate
                    {
                        Interlocked.Exchange(ref handoffBusy, 0);
                        btScanAt = DateTime.UtcNow;
                        btConnected = finalConnected;
                        btViaBle = finalViaBle;
                        btName = finalName;
                        if (finalConnected)
                        {
                            bool exitedTablet = false;
                            if (!pogoAttached && keepDesktop && tabletModeActive)
                            {
                                ApplyTouchKeyboardPreference(false);
                                tabletModeActive = false;
                                BeginApplyTabletMode(false, "bt-connected");
                                exitedTablet = true;
                            }
                            AppLog.Write("BT keyboard connected: '" + finalName + "' via=" + (finalViaBle ? "BLE-HOGP-1812" : "Classic-HID-1124") + " exitedTablet=" + exitedTablet);
                            if (showNotify)
                            {
                                Notify("\u84dd\u7259\u952e\u76d8\u5df2\u8fde\u63a5", "\u300c" + (finalName.Length > 0 ? finalName : "\u84dd\u7259\u952e\u76d8") + "\u300d\u5df2\u5c31\u7eea" + (exitedTablet ? "\uff0c\u5df2\u5207\u6362\u684c\u9762\u6a21\u5f0f\u5e76\u5c55\u5f00\u4efb\u52a1\u680f\u3002" : "\u3002"), ToolTipIcon.Info);
                            }
                        }
                        else
                        {
                            AppLog.Write("BT keyboard handoff finished without connection: ble=" + bleConnected + " timeout=" + (ble != null && ble.TimedOut));
                            if (showNotify)
                            {
                                if (fromDetach)
                                {
                                    Notify("\u78c1\u5438\u952e\u76d8\u5df2\u62d4\u4e0b", "\u5207\u6362\u5e73\u677f\u6a21\u5f0f\uff1a\u4efb\u52a1\u680f\u81ea\u52a8\u6536\u8d77\u3001\u89e6\u6478\u952e\u76d8\u5df2\u542f\u7528\uff1b\u84dd\u7259\u952e\u76d8\u672a\u56de\u8fde\uff0c\u53ef\u70b9\u300c\u84dd\u7259\u914d\u5bf9/\u91cd\u8fde\u952e\u76d8\u300d\u91cd\u8bd5\u3002", ToolTipIcon.Info);
                                }
                                else
                                {
                                    Notify("\u84dd\u7259\u952e\u76d8\u672a\u8fde\u63a5", "\u672a\u627e\u5230\u53ef\u56de\u8fde\u7684\u84dd\u7259\u952e\u76d8\uff0c\u8bf7\u786e\u8ba4\u952e\u76d8\u5df2\u5524\u9192\u5e76\u9760\u8fd1\u5e73\u677f\u3002", ToolTipIcon.Warning);
                                }
                            }
                        }
                        UpdateTrayPresentation();
                        SyncUi();
                    });
                }
                catch (Exception ex)
                {
                    AppLog.Write("KeyboardHandoff worker error: " + ex.Message);
                    PostUi(delegate
                    {
                        Interlocked.Exchange(ref handoffBusy, 0);
                        if (showNotify) Notify("\u84dd\u7259\u952e\u76d8", "\u56de\u8fde\u51fa\u9519: " + ex.Message, ToolTipIcon.Warning);
                        SyncUi();
                    });
                }
            });
        }

        private static void LogBleLines(BleHelperResult ble, bool fromDetach)
        {
            if (ble == null) return;
            string tag = fromDetach ? "BLE-detach" : "BLE-manual";
            if (!string.IsNullOrEmpty(ble.RawOutput))
            {
                string[] lines = ble.RawOutput.Split(new char[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries);
                for (int i = 0; i < lines.Length && i < 40; i++)
                {
                    string ln = lines[i].Trim();
                    if (ln.Length > 0) AppLog.Write("[" + tag + "] " + Utils.Truncate(ln, 220));
                }
            }
            if (!string.IsNullOrEmpty(ble.RawError))
            {
                string e = ble.RawError.Trim();
                if (e.Length > 0) AppLog.Write("[" + tag + "-ERR] " + Utils.Truncate(e, 220));
            }
            if (!string.IsNullOrEmpty(ble.Error)) AppLog.Write("[" + tag + "-HOST] " + ble.Error);
            if (ble.TimedOut) AppLog.Write("[" + tag + "] helper timeout after 15000 ms (killed)");
        }

        private void ScheduleHostBtMacSync(bool force, string reason)
        {
            if (!force)
            {
                if (hostMacSynced && hostBtMac.Length > 0) return;
                if ((DateTime.UtcNow - hostSyncAt).TotalMilliseconds < 3000.0) return;
            }
            if (Interlocked.CompareExchange(ref hostSyncBusy, 1, 0) != 0) return;
            hostSyncAt = DateTime.UtcNow;
            string reasonCopy = reason;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                string mac = null;
                byte[] bin = null;
                string err = null;
                bool okMac = false;
                try { okMac = Bluetooth.TryGetLocalRadioMac(out mac, out bin); }
                catch (Exception ex) { err = ex.Message; }
                string oldMac = null;
                byte[] oldBin = null;
                string kbNow = "";
                bool syncedNow = false;
                try { oldMac = PogoRegistry.ReadHostBtMac(); } catch { }
                try { oldBin = PogoRegistry.ReadHostBtMacBin(); } catch { }
                try { PogoRegistry.ReadState(out kbNow, out syncedNow); } catch { }
                bool wrote = false;
                if (okMac)
                {
                    bool same = string.Equals(oldMac, mac, StringComparison.OrdinalIgnoreCase) && Utils.BytesEqual(oldBin, bin);
                    if (force || !same || !syncedNow)
                    {
                        try { wrote = PogoRegistry.WriteHostBtMac(mac, bin, out err); }
                        catch (Exception ex) { err = ex.Message; }
                    }
                }
                if (okMac) hostBtMac = mac;
                if (!string.IsNullOrEmpty(kbNow)) kbMac = kbNow;
                hostMacSynced = syncedNow;
                bool shouldLog = force || wrote || (DateTime.UtcNow - lastHostSyncLogAt).TotalMilliseconds > 15000.0;
                if (shouldLog)
                {
                    lastHostSyncLogAt = DateTime.UtcNow;
                    if (okMac)
                    {
                        AppLog.Write("BT host MAC sync (" + reasonCopy + "): local=" + mac + " reg=" + (oldMac != null && oldMac.Length > 0 ? oldMac : "(none)") + " HostMacSynced=" + (syncedNow ? 1 : 0) + " written=" + wrote + (!string.IsNullOrEmpty(err) ? " err=" + err : ""));
                    }
                    else
                    {
                        AppLog.Write("BT host MAC sync (" + reasonCopy + "): local radio MAC unavailable" + (!string.IsNullOrEmpty(err) ? " (" + err + ")" : ""));
                    }
                }
                Interlocked.Exchange(ref hostSyncBusy, 0);
                if (form != null)
                {
                    PostUi(delegate
                    {
                        if (form != null && form.Visible) form.RefreshTelemetry();
                    });
                }
            });
        }

        private void RequestBtStatusScan()
        {
            if (Interlocked.CompareExchange(ref btScanBusy, 1, 0) != 0) return;
            string extra = config.BluetoothKeyboardName;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                bool connected = false;
                string name = "";
                try
                {
                    List<BtKeyboard> list = Bluetooth.FindPairedKeyboards(extra);
                    for (int i = 0; i < list.Count; i++)
                    {
                        if (list[i].Connected)
                        {
                            connected = true;
                            name = list[i].Name;
                            break;
                        }
                    }
                }
                catch { }
                PostUi(delegate
                {
                    Interlocked.Exchange(ref btScanBusy, 0);
                    btScanAt = DateTime.UtcNow;
                    if (btViaBle && !connected) return;
                    if (btConnected != connected || btName != name)
                    {
                        bool prevConnected = btConnected;
                        btConnected = connected;
                        btName = name;
                        if (connected) btViaBle = false;
                        if (prevConnected != connected) HandleBtConnectionChange(connected, name);
                        if (form != null && form.Visible) form.RefreshTelemetry();
                    }
                });
            });
        }

        private void HandleBtConnectionChange(bool connected, string name)
        {
            if (pogoAttached) return;
            if (!config.KeepDesktopModeWhenBtKeyboardConnected) return;
            if (handoffBusy != 0) return;
            if (connected && tabletModeActive)
            {
                ApplyTouchKeyboardPreference(false);
                tabletModeActive = false;
                BeginApplyTabletMode(false, "bt-scan-connected");
                AppLog.Write("BT keyboard connected (classic scan) -> exit tablet mode: '" + name + "'");
                if (config.ShowNotifications) Notify("\u84dd\u7259\u952e\u76d8\u5df2\u8fde\u63a5", "\u300c" + (name.Length > 0 ? name : "\u84dd\u7259\u952e\u76d8") + "\u300d\u5df2\u5c31\u7eea\uff0c\u5df2\u5207\u6362\u684c\u9762\u6a21\u5f0f\u5e76\u5c55\u5f00\u4efb\u52a1\u680f\u3002", ToolTipIcon.Info);
                SyncUi();
            }
            else if (!connected && !tabletModeActive)
            {
                ApplyTouchKeyboardPreference(true);
                tabletModeActive = true;
                BeginApplyTabletMode(true, "bt-scan-disconnected");
                AppLog.Write("BT keyboard disconnected (classic scan) -> re-enter tablet mode");
                if (config.ShowNotifications) Notify("\u84dd\u7259\u952e\u76d8\u5df2\u65ad\u5f00", "\u5df2\u56de\u5230\u5e73\u677f\u6a21\u5f0f\uff0c\u4efb\u52a1\u680f\u81ea\u52a8\u6536\u8d77\u3002", ToolTipIcon.Info);
                SyncUi();
            }
        }

        private void BeginApplyTabletMode(bool tablet, string reason)
        {
            bool manage = config.AutoCollapseTaskbarInTabletMode;
            if (!manage && tablet) return;
            if (!manage && !tablet && !TabletTaskbar.FallbackHidByUs) return;
            string reasonCopy = reason;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                try
                {
                    string detail = TabletTaskbar.Apply(tablet, manage);
                    AppLog.Write("TabletTaskbar " + (tablet ? "tablet" : "desktop") + " (" + reasonCopy + "):" + detail);
                }
                catch (Exception ex)
                {
                    AppLog.Write("TabletTaskbar worker error (" + reasonCopy + "): " + ex.Message);
                }
            });
        }

        // ---------------------------------------------------------------- display / refresh rate / auto-DRR

        private void RefreshDisplayInfo()
        {
            try
            {
                DEVMODEW dm;
                if (DisplayManager.TryGetCurrent(out dm))
                {
                    curW = dm.dmPelsWidth;
                    curH = dm.dmPelsHeight;
                    curHz = dm.dmDisplayFrequency;
                    curBpp = dm.dmBitsPerPel;
                    if (curBpp == 0) curBpp = 32;
                    List<int> list = DisplayManager.EnumSupportedHz(curW, curH, curBpp);
                    HashSet<int> hs = new HashSet<int>();
                    for (int i = 0; i < list.Count; i++) hs.Add(list[i]);
                    hs.Add(curHz);
                    supportedHz = hs;
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("RefreshDisplayInfo error: " + ex.Message);
            }
        }

        public void ApplyHz(int hz)
        {
            if (hz < 30 || hz > 240) return;
            if (!IsHzSupported(hz))
            {
                if (config.ShowNotifications) Notify("\u5237\u65b0\u7387", "\u5f53\u524d\u5206\u8fa8\u7387\u4e0d\u652f\u6301 " + hz + " Hz\u3002", ToolTipIcon.Warning);
                SyncUi();
                return;
            }
            if (curHz == hz)
            {
                SyncUi();
                return;
            }
            string err;
            bool ok = DisplayManager.SetRefreshRate(hz, out err);
            RefreshDisplayInfo();
            if (!ok)
            {
                AppLog.Write("SetRefreshRate(" + hz + ") failed: " + err);
                if (config.ShowNotifications) Notify("\u5237\u65b0\u7387\u5207\u6362\u5931\u8d25", err != null ? err : "\u672a\u77e5\u9519\u8bef", ToolTipIcon.Warning);
            }
            else
            {
                AppLog.Write("Refresh rate switched to " + hz + " Hz");
                if (config.NightLightEnabled && config.NightLightKelvin < 6500)
                {
                    string e2;
                    bool ok2 = GammaManager.ApplyKelvinEx(config.NightLightKelvin, nightContrastPct, out e2);
                    nightLightOk = ok2;
                    nightStatus = ok2 ? ("DPU10 GC LUT \u5df2\u5e94\u7528 \u00b7 " + config.NightLightKelvin + "K") : ("\u5e94\u7528\u5931\u8d25: " + (e2 != null ? e2 : "\u672a\u77e5"));
                }
            }
            SyncUi();
        }

        public void SetAutoDrr(bool enabled)
        {
            if (config.AutoDrrEnabled == enabled) return;
            config.AutoDrrEnabled = enabled;
            configDirty = true;
            autoDrrTimer.Enabled = enabled;
            hasPowerState = false;
            if (enabled && scenarioMode != ScenarioRefresh.ModeOff)
            {
                scenarioMode = ScenarioRefresh.ModeOff;
                ScenarioRefresh.WriteMode(ScenarioRefresh.ModeOff);
                scenarioPendingHz = 0;
                scenarioPendingSinceUtc = DateTime.MinValue;
                scenarioFullscreenGame = false;
                scenarioForegroundProc = "";
                scenarioMatchReason = "";
            }
            AppLog.Write("AutoDrr=" + enabled);
            if (enabled) CheckAutoDrr(true);
            SaveConfigNow();
            SyncUi();
        }

        // Manual refresh selection explicitly overrides the automated modes so the
        // debounced scenario loop never fights the user's chosen Hz.
        public void ApplyManualHz(int hz)
        {
            bool changed = false;
            if (scenarioMode != ScenarioRefresh.ModeOff)
            {
                scenarioMode = ScenarioRefresh.ModeOff;
                ScenarioRefresh.WriteMode(ScenarioRefresh.ModeOff);
                scenarioPendingHz = 0;
                scenarioPendingSinceUtc = DateTime.MinValue;
                scenarioFullscreenGame = false;
                scenarioForegroundProc = "";
                scenarioMatchReason = "";
                changed = true;
            }
            if (config.AutoDrrEnabled)
            {
                config.AutoDrrEnabled = false;
                configDirty = true;
                if (autoDrrTimer != null) autoDrrTimer.Enabled = false;
                SaveConfigNow();
                changed = true;
            }
            ApplyHz(hz);
            if (changed) SyncUi();
        }

        public void SetScenarioRefreshMode(int mode)
        {
            mode = ScenarioRefresh.ClampMode(mode);
            bool drrTurnedOff = false;
            if (mode != ScenarioRefresh.ModeOff && config.AutoDrrEnabled)
            {
                config.AutoDrrEnabled = false;
                configDirty = true;
                if (autoDrrTimer != null) autoDrrTimer.Enabled = false;
                drrTurnedOff = true;
            }
            scenarioMode = mode;
            scenarioPendingHz = 0;
            scenarioPendingSinceUtc = DateTime.MinValue;
            scenarioLastProbeUtc = DateTime.MinValue;
            scenarioRetryAfterUtc = DateTime.MinValue;
            scenarioFullscreenGame = false;
            scenarioForegroundProc = "";
            scenarioMatchReason = "";
            ScenarioRefresh.WriteMode(mode);
            scenarioGameWhitelist = ScenarioRefresh.ReadGameWhitelist();
            AppLog.Write("ScenarioRefresh mode=" + mode + " (" + ScenarioRefresh.ModeLabel(mode) + ") ini=" + ScenarioRefresh.ConfigIniPath
                + (drrTurnedOff ? " [legacy AutoDrr off]" : ""));
            if (drrTurnedOff) SaveConfigNow();
            if (mode != ScenarioRefresh.ModeOff) CheckScenarioRefresh();
            SyncUi();
        }

        public void SetScenarioGameWhitelist(string csv)
        {
            string normalized = ScenarioRefresh.NormalizeWhitelist(csv);
            string effective = normalized.Length == 0 ? ScenarioRefresh.DefaultGameWhitelistCsv : normalized;
            if (string.Equals(effective, scenarioGameWhitelist, StringComparison.Ordinal)) return;
            scenarioGameWhitelist = effective;
            ScenarioRefresh.WriteGameWhitelist(normalized);
            scenarioPendingHz = 0;
            scenarioPendingSinceUtc = DateTime.MinValue;
            scenarioLastProbeUtc = DateTime.MinValue;
            scenarioRetryAfterUtc = DateTime.MinValue;
            AppLog.Write("ScenarioRefresh GameWhitelist=" + scenarioGameWhitelist);
            if (scenarioMode != ScenarioRefresh.ModeOff) CheckScenarioRefresh();
            SyncUi();
        }

        private void CheckScenarioRefresh()
        {
            if (scenarioMode == ScenarioRefresh.ModeOff) return;
            DateTime now = DateTime.UtcNow;
            if ((now - scenarioLastProbeUtc).TotalMilliseconds < 1000.0) return;
            scenarioLastProbeUtc = now;

            bool ac = true;
            try
            {
                ac = SystemInformation.PowerStatus.PowerLineStatus == PowerLineStatus.Online;
            }
            catch
            {
                bool known;
                ac = Native.IsAcOnline(out known);
                if (!known) ac = true;
            }
            scenarioAcOnline = ac;

            string proc;
            string reason;
            bool full = ScenarioRefresh.DetectForegroundFullscreenGame(scenarioGameWhitelist, out proc, out reason);
            scenarioFullscreenGame = full;
            scenarioForegroundProc = proc == null ? "" : proc;
            scenarioMatchReason = reason == null ? "" : reason;

            int target = ScenarioRefresh.TargetHz(scenarioMode, ac, full);
            if (target <= 0) return;
            if (target == curHz)
            {
                scenarioPendingHz = 0;
                scenarioPendingSinceUtc = DateTime.MinValue;
                return;
            }
            if (now < scenarioRetryAfterUtc) return;
            if (scenarioPendingHz != target)
            {
                scenarioPendingHz = target;
                scenarioPendingSinceUtc = now;
                return;
            }
            if ((now - scenarioPendingSinceUtc).TotalMilliseconds < ScenarioRefresh.DebounceMs) return;
            if (Interlocked.CompareExchange(ref scenarioBusy, 1, 0) != 0) return;
            scenarioPendingHz = 0;
            scenarioPendingSinceUtc = DateTime.MinValue;
            try
            {
                if (target == curHz) return;
                AppLog.Write("ScenarioRefresh apply: mode=" + ScenarioRefresh.ModeLabel(scenarioMode)
                    + " power=" + (ac ? "AC" : "DC")
                    + " fullscreenGame=" + (full ? "1" : "0")
                    + " proc=" + (scenarioForegroundProc.Length > 0 ? scenarioForegroundProc : "-")
                    + " target=" + target + "Hz current=" + curHz + "Hz");
                ApplyHz(target);
                if (curHz != target)
                {
                    scenarioRetryAfterUtc = DateTime.UtcNow.AddSeconds(15.0);
                    AppLog.Write("ScenarioRefresh apply unchanged: requested=" + target + "Hz actual=" + curHz + "Hz (cooldown 15s)");
                }
            }
            finally
            {
                Interlocked.Exchange(ref scenarioBusy, 0);
            }
        }

        private void CheckAutoDrr(bool force)
        {
            if (!config.AutoDrrEnabled) return;
            bool known;
            bool ac = Native.IsAcOnline(out known);
            if (!known)
            {
                if (hasPowerState) ac = lastAcState;
                else ac = true;
            }
            if (!force && hasPowerState && ac == lastAcState) return;
            hasPowerState = true;
            lastAcState = ac;
            int target = ac ? config.AcRefreshHz : config.BatteryRefreshHz;
            if (target != curHz) ApplyHz(target);
            else SyncUi();
        }

        public void CycleAcHz()
        {
            int idx = Array.IndexOf(AcHzCycle, config.AcRefreshHz);
            config.AcRefreshHz = AcHzCycle[(idx + 1) % AcHzCycle.Length];
            configDirty = true;
            AppLog.Write("AutoDrr AC refresh target=" + config.AcRefreshHz);
            if (config.AutoDrrEnabled)
            {
                hasPowerState = false;
                CheckAutoDrr(true);
            }
            SaveConfigNow();
            SyncUi();
        }

        public void CycleBatteryHz()
        {
            int idx = Array.IndexOf(BatteryHzCycle, config.BatteryRefreshHz);
            config.BatteryRefreshHz = BatteryHzCycle[(idx + 1) % BatteryHzCycle.Length];
            configDirty = true;
            AppLog.Write("AutoDrr battery refresh target=" + config.BatteryRefreshHz);
            if (config.AutoDrrEnabled)
            {
                hasPowerState = false;
                CheckAutoDrr(true);
            }
            SaveConfigNow();
            SyncUi();
        }

        // ---------------------------------------------------------------- night light

        public void SetNightLightEnabled(bool enabled)
        {
            if (config.NightLightEnabled == enabled) return;
            config.NightLightEnabled = enabled;
            configDirty = true;
            AppLog.Write("NightLight enabled=" + enabled + " kelvin=" + config.NightLightKelvin);
            ApplyNightLight(config.NightLightKelvin, enabled);
            SaveConfigNow();
            SyncUi();
        }

        public void SetPresetKelvin(int kelvin)
        {
            config.NightLightKelvin = Utils.ClampInt(kelvin, GammaManager.MinKelvin, GammaManager.MaxKelvin);
            config.NightLightEnabled = true;
            colorPreset = 3;
            config.ColorPreset = 3;
            nightContrastPct = 0;
            configDirty = true;
            AppLog.Write("NightLight preset=" + config.NightLightKelvin + "K");
            ApplyNightLight(config.NightLightKelvin, true);
            SaveConfigNow();
            SyncUi();
        }

        public void DisableNightLight()
        {
            config.NightLightEnabled = false;
            configDirty = true;
            ApplyNightLight(6500, false);
            SaveConfigNow();
            SyncUi();
        }

        public void SetKelvinFromSlider(int kelvin)
        {
            kelvin = Utils.ClampInt(kelvin, GammaManager.MinKelvin, GammaManager.MaxKelvin);
            if (config.NightLightKelvin == kelvin) return;
            config.NightLightKelvin = kelvin;
            colorPreset = 3;
            config.ColorPreset = 3;
            nightContrastPct = 0;
            configDirty = true;
            if (config.NightLightEnabled)
            {
                pendingKelvin = kelvin;
                nightDebounceTimer.Stop();
                nightDebounceTimer.Start();
                // Preset highlight / label updates without touching the slider being dragged.
                SyncUi();
            }
            else
            {
                SyncUi();
            }
        }

        private void ApplyNightLight(int kelvin, bool enabled)
        {
            if (!enabled)
            {
                string e;
                bool okReset = GammaManager.ApplyKelvin(6500, out e);
                appliedKelvin = 6500;
                nightLightOk = okReset;
                nightStatus = okReset ? "\u5df2\u5173\u95ed \u00b7 6500K \u6807\u51c6\u8272\u6e29" : ("\u6062\u590d 6500K \u5931\u8d25: " + (e != null ? e : "\u672a\u77e5"));
                return;
            }
            kelvin = Utils.ClampInt(kelvin, GammaManager.MinKelvin, GammaManager.MaxKelvin);
            string err;
            bool ok = GammaManager.ApplyKelvinEx(kelvin, nightContrastPct, out err);
            appliedKelvin = kelvin;
            nightLightOk = ok;
            string contrastTag = nightContrastPct != 0 ? (" + \u5bf9\u6bd4 " + nightContrastPct + "%") : "";
            nightStatus = ok ? ("DPU10 GC LUT \u5df2\u5e94\u7528 \u00b7 " + kelvin + "K" + contrastTag) : ("\u5e94\u7528\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5"));
            if (!ok) AppLog.Write("NightLight apply " + kelvin + "K failed: " + err);
        }

        // ---------------------------------------------------------------- brightness / ALS / auto-brightness

        private void RequestBatteryWmi()
        {
            if ((DateTime.UtcNow - battWmiAt).TotalMilliseconds < 1800.0) return;
            if (Interlocked.CompareExchange(ref battBusy, 1, 0) != 0) return;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                double charge = 0.0;
                double discharge = 0.0;
                bool ok = false;
                try { ok = BatteryReader.QueryWmi(out charge, out discharge); } catch { ok = false; }
                PostUi(delegate
                {
                    battWmiOk = ok;
                    battChargeMw = charge;
                    battDischargeMw = discharge;
                    battWmiAt = DateTime.UtcNow;
                    Interlocked.Exchange(ref battBusy, 0);
                    if (form != null && form.Visible) form.RefreshTelemetry();
                });
            });
        }

        private void RefreshPowerStatus()
        {
            try
            {
                SYSTEM_POWER_STATUS sps;
                if (Native.GetSystemPowerStatus(out sps))
                {
                    battPct = (sps.BatteryLifePercent <= 100) ? (int)sps.BatteryLifePercent : -1;
                    if (sps.ACLineStatus == 0) battAc = false;
                    else if (sps.ACLineStatus == 1) battAc = true;
                    battFlag = sps.BatteryFlag;
                }
            }
            catch { }
        }

        private void RefreshQcomPowerState()
        {
            try
            {
                QcomPowerTelemetry t;
                bool ok = QcomPowerState.Read(out t);
                qcomPowerOk = ok;
                if (ok)
                {
                    qcomUsbVoltMv = t.UsbVoltMv;
                    qcomUsbCurrMa = t.UsbCurrMa;
                    qcomUsbPowerMw = t.UsbPowerMw;
                    qcomFastChargeMode = t.FastChargeMode;
                    qcomPowerMaxW = t.PowerMaxW;
                    qcomSc8547Ready = t.Sc8547Ready != 0u;
                    qcomBattVoltMv = t.BattVoltMv;
                    qcomBattCurrMa = t.BattCurrMa;
                    qcomBattPowerMw = t.BattPowerMw;
                    qcomBattTempDeciC = t.BattTempDeciC;
                    qcomPdRequestedMv = t.PdRequestedMv;
                    qcomQcRequestedMv = t.QcRequestedMv;
                    qcomThermalSuspended = t.ThermalSuspended != 0u;
                    qcomAppliedIclMa = t.AppliedIclMa;
                    qcomTargetIclMa = t.TargetIclMa;
                    qcomAppliedFccMa = t.AppliedFccMa;
                    qcomTargetFccMa = t.TargetFccMa;
                    qcomAppliedFvMv = t.AppliedFvMv;
                    qcomLastSetRc = t.LastSetRc;
                    qcomSeq = t.Seq;
                    qcomChargeLimitActive = t.ChargeLimitActive != 0u ? 1u : 0u;
                    qcomChargeLimitBypassOnce = t.ChargeLimitBypassOnce != 0u ? 1u : 0u;
                    qcomChargeLimitPct = (t.ChargeLimitPct >= (uint)QcomPowerChargeLimit.MinPercent && t.ChargeLimitPct <= (uint)QcomPowerChargeLimit.MaxPercent)
                        ? t.ChargeLimitPct : (uint)QcomPowerChargeLimit.DefaultPercent;
                }
                else
                {
                    ClearQcomPowerFields();
                }
                // v3.2.0.0 SE: read the 80% charge-limit live state independently so
                // the bypass badge still works if other State values are absent.
                uint clActive;
                uint clBypass;
                uint clPct;
                if (QcomPowerChargeLimit.ReadState(out clActive, out clBypass, out clPct))
                {
                    qcomChargeLimitActive = clActive;
                    qcomChargeLimitBypassOnce = clBypass;
                    qcomChargeLimitPct = clPct;
                }
                else if (!ok)
                {
                    qcomChargeLimitActive = 0u;
                    qcomChargeLimitBypassOnce = 0u;
                    qcomChargeLimitPct = (uint)chargeLimitPercent;
                }
            }
            catch
            {
                qcomPowerOk = false;
                ClearQcomPowerFields();
            }
        }

        private void ClearQcomPowerFields()
        {
            qcomUsbVoltMv = 0u;
            qcomUsbCurrMa = 0u;
            qcomUsbPowerMw = 0u;
            qcomFastChargeMode = 0u;
            qcomPowerMaxW = 0u;
            qcomSc8547Ready = false;
            qcomBattVoltMv = 0u;
            qcomBattCurrMa = 0;
            qcomBattPowerMw = 0;
            qcomBattTempDeciC = 0;
            qcomPdRequestedMv = 0u;
            qcomQcRequestedMv = 0u;
            qcomThermalSuspended = false;
            qcomAppliedIclMa = 0u;
            qcomTargetIclMa = 0u;
            qcomAppliedFccMa = 0u;
            qcomTargetFccMa = 0u;
            qcomAppliedFvMv = 0u;
            qcomLastSetRc = 0u;
            qcomSeq = 0u;
            qcomChargeLimitActive = 0u;
            qcomChargeLimitBypassOnce = 0u;
            qcomChargeLimitPct = (uint)QcomPowerChargeLimit.DefaultPercent;
        }

        private void RefreshFastChargePolicy()
        {
            fastChargePolicy = QcomPowerPolicy.Read();
        }

        // ---------------------------------------------------------------- v3.2.0.0 SE 80% battery health protection

        private void RefreshChargeLimitPolicy()
        {
            chargeLimitEnable = QcomPowerChargeLimit.ReadEnable() ? 1 : 0;
            chargeLimitPercent = QcomPowerChargeLimit.ReadPercent();
            chargeLimitBypassOnce = QcomPowerChargeLimit.ReadBypassOnce() ? 1 : 0;
        }

        public void SetChargeLimitEnabled(bool enabled)
        {
            string err;
            bool ok = QcomPowerChargeLimit.WriteEnable(enabled, out err);
            bool ioctlOk = false;
            string ioctlDetail = "";
            if (ok)
            {
                chargeLimitEnable = enabled ? 1 : 0;
                chargeLimitPercent = QcomPowerChargeLimit.DefaultPercent;
                chargeLimitBypassOnce = 0;
                AppLog.Write("QcomPower ChargeLimitEnable=" + chargeLimitEnable + " ChargeLimitPercent=" + chargeLimitPercent + " ChargeLimitBypassOnce=0");
                Native.BroadcastSettingChange("QcomPower");
                // v3.7.6.0 SE: deliver IOCTL_SHENG_CHARGE_MODE to the QcomPower control device
                // (1 = BYPASS when protection is ON, 0 = AUTO when OFF).
                ioctlOk = QcomPowerChargeMode.Send(enabled ? QcomPowerChargeMode.ModeBypass : QcomPowerChargeMode.ModeAuto, out ioctlDetail);
                // Read back the actual driver/registry state instead of trusting local state.
                RefreshChargeLimitPolicy();
                uint clActive;
                uint clBypass;
                uint clPct;
                if (QcomPowerChargeLimit.ReadState(out clActive, out clBypass, out clPct))
                {
                    qcomChargeLimitActive = clActive;
                    qcomChargeLimitBypassOnce = clBypass;
                    qcomChargeLimitPct = clPct;
                }
                else
                {
                    qcomChargeLimitActive = 0u;
                    qcomChargeLimitBypassOnce = 0u;
                    qcomChargeLimitPct = (uint)chargeLimitPercent;
                }
                AppLog.Write("QcomPower charge-limit readback: Enable=" + chargeLimitEnable + " Percent=" + chargeLimitPercent + " BypassOnce=" + chargeLimitBypassOnce
                    + " State.Active=" + qcomChargeLimitActive + " State.Pct=" + qcomChargeLimitPct
                    + " IOCTL_SHENG_CHARGE_MODE=" + (ioctlOk ? "OK" : "FAIL") + " (" + ioctlDetail + ")");
                if ((chargeLimitEnable != 0) != enabled)
                {
                    ok = false;
                    err = "\u56de\u8bfb ChargeLimitEnable=" + chargeLimitEnable + " (\u671f\u671b " + (enabled ? 1 : 0) + ")";
                }
            }
            if (!ok)
            {
                AppLog.Write("QcomPower ChargeLimitEnable write failed: " + err);
                if (config.ShowNotifications) Notify("\u7535\u6c60\u5065\u5eb7\u4fdd\u62a4", "\u5199\u5165\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
            }
            else
            {
                string stateText = ChargeLimitBadgeText;
                string ioctlText = ioctlOk ? " \u00b7 \u786c\u4ef6\u65c1\u8def\u6307\u4ee4\u5df2\u9001\u8fbe" : " \u00b7 \u786c\u4ef6\u65c1\u8def\u6307\u4ee4\u672a\u54cd\u5e94";
                string successText = (enabled ? "\u5df2\u5f00\u542f 80% \u667a\u80fd\u5145\u7535\u4fdd\u62a4" : "\u5df2\u5173\u95ed 80% \u4fdd\u62a4\uff08\u6062\u590d 100% \u5145\u7535\uff09")
                    + " \u00b7 " + stateText + ioctlText;
                if (config.ShowNotifications) Notify("\u7535\u6c60\u5065\u5eb7\u4fdd\u62a4", successText, ToolTipIcon.Info);
            }
            PokeTelemetryWorker();
            UpdateTrayMenuTelemetry();
            SyncUi();
        }

        public void ToggleChargeLimitEnabled()
        {
            SetChargeLimitEnabled(chargeLimitEnable == 0);
        }

        public void SetChargeLimitBypassOnce(bool bypass)
        {
            if (chargeLimitEnable == 0)
            {
                if (config.ShowNotifications) Notify("\u7535\u6c60\u5065\u5eb7\u4fdd\u62a4", "\u8bf7\u5148\u5f00\u542f 80% \u7535\u6c60\u4fdd\u62a4", ToolTipIcon.Info);
                return;
            }
            string err;
            bool ok = QcomPowerChargeLimit.WriteBypassOnce(bypass ? 1 : 0, out err);
            if (ok)
            {
                chargeLimitBypassOnce = bypass ? 1 : 0;
                AppLog.Write("QcomPower ChargeLimitBypassOnce=" + chargeLimitBypassOnce + " (" + (bypass ? "one-time charge to 100%" : "normal 80% bypass") + ")");
                Native.BroadcastSettingChange("QcomPower");
            }
            else
            {
                AppLog.Write("QcomPower ChargeLimitBypassOnce write failed: " + err);
                if (config.ShowNotifications) Notify("\u5355\u6b21\u5173\u95ed", "\u5199\u5165\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
            }
            PokeTelemetryWorker();
            UpdateTrayMenuTelemetry();
            SyncUi();
        }

        public void ToggleChargeLimitBypassOnce()
        {
            if (chargeLimitEnable == 0) return;
            bool cur = (chargeLimitBypassOnce != 0) || (qcomChargeLimitBypassOnce != 0u);
            SetChargeLimitBypassOnce(!cur);
        }

        // ---------------------------------------------------------------- v3.6.0.0 SE 网银办公模式

        public void ToggleEBankMode()
        {
            SetEBankMode(!EBankModeActiveValue);
        }

        public void SetEBankMode(bool enable)
        {
            if (exiting) return;
            if (Interlocked.CompareExchange(ref ebankBusy, 1, 0) != 0)
            {
                if (config.ShowNotifications) Notify("\u7f51\u94f6\u529e\u516c\u6a21\u5f0f", "\u6b63\u5728\u5207\u6362\u4e2d\uff0c\u8bf7\u7a0d\u5019\u2026", ToolTipIcon.Info);
                return;
            }
            PokeTelemetryWorker();
            AppLog.Write("EBank mode request: " + (enable ? "ON" : "OFF"));
            ebankPendingEnable = enable;
            ArmouryEBankManager.SetEBankModeAsync(enable, OnEBankModeDone);
        }

        private void OnEBankModeDone(bool ok, string message)
        {
            bool enable = ebankPendingEnable;
            PostUi(delegate
            {
                Interlocked.Exchange(ref ebankBusy, 0);
                if (enable && ok) RefreshChargeLimitPolicy();
                PokeTelemetryWorker();
                UpdateTrayMenuTelemetry();
                SyncUi();
                if (ok)
                {
                    AppLog.Write("EBank mode " + (enable ? "ON" : "OFF") + " done: " + message);
                    if (config.ShowNotifications) Notify("\u7f51\u94f6\u529e\u516c\u6a21\u5f0f", message, ToolTipIcon.Info);
                }
                else
                {
                    AppLog.Write("EBank mode " + (enable ? "ON" : "OFF") + " failed: " + message);
                    if (config.ShowNotifications) Notify("\u7f51\u94f6\u529e\u516c\u6a21\u5f0f", "\u64cd\u4f5c\u5931\u8d25\uff1a" + message, ToolTipIcon.Warning);
                }
            });
        }

        public void SetFastChargePolicy(int mode)
        {
            string err;
            bool ok = QcomPowerPolicy.Write(mode, out err);
            if (ok)
            {
                fastChargePolicy = mode;
                AppLog.Write("QcomPower EnableFastCharge=" + mode + " (" + QcomPowerPolicy.PolicyLabel(mode) + ")");
                Native.BroadcastSettingChange("QcomPower");
            }
            else
            {
                AppLog.Write("QcomPower EnableFastCharge=" + mode + " write failed: " + err);
                if (config.ShowNotifications) Notify("\u5145\u7535\u7b56\u7565", "\u5199\u5165\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
            }
            RefreshFastChargePolicy();
            UpdateTrayMenuTelemetry();
            SyncUi();
        }

        private void RequestAlsRefresh()
        {
            if (Interlocked.CompareExchange(ref alsBusy, 1, 0) != 0) return;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                int lux = -1;
                string src = "\u4e0d\u53ef\u7528";
                try { lux = SensorHub.ReadLux(out src); }
                catch { lux = -1; src = "\u4e0d\u53ef\u7528"; }
                PostUi(delegate
                {
                    alsLux = lux;
                    alsSource = src;
                    alsAt = DateTime.UtcNow;
                    Interlocked.Exchange(ref alsBusy, 0);
                    if (form != null && form.Visible) form.RefreshTelemetry();
                });
            });
        }

        private int ReadBrightnessNow()
        {
            int pct;
            string src;
            if (Brightness.TryGet(out pct, out src))
            {
                currentBrightnessPct = pct;
                brightnessSource = src;
                return pct;
            }
            brightnessSource = src;
            return -1;
        }

        private void RequestBrightnessSync()
        {
            if (Interlocked.CompareExchange(ref brightBusy, 1, 0) != 0) return;
            ThreadPool.QueueUserWorkItem(delegate(object state)
            {
                int pct = -1;
                string src = "\u4e0d\u53ef\u7528";
                try { Brightness.TryGet(out pct, out src); } catch { }
                PostUi(delegate
                {
                    Interlocked.Exchange(ref brightBusy, 0);
                    brightnessCheckedAt = DateTime.UtcNow;
                    if (pct > 0)
                    {
                        currentBrightnessPct = pct;
                        brightnessSource = src;
                        if (!config.AutoBrightnessEnabled && config.ManualBrightness != pct)
                        {
                            config.ManualBrightness = pct;
                            configDirty = true;
                        }
                    }
                    else
                    {
                        brightnessSource = src;
                    }
                    if (form != null && form.Visible) form.SyncAll();
                });
            });
        }

        public void SetManualBrightnessFromUser(int pct)
        {
            pct = Utils.ClampInt(pct, 5, 100);
            config.ManualBrightness = pct;
            configDirty = true;
            if (config.AutoBrightnessEnabled)
            {
                config.AutoBrightnessEnabled = false;
                autoBrightTimer.Enabled = false;
                autoEmaLux = -1.0;
                autoTargetPct = -1;
                AppLog.Write("AutoBrightness disabled by manual slider");
                SyncUi();
            }
            pendingBrightness = pct;
            brightnessDebounceTimer.Stop();
            brightnessDebounceTimer.Start();
        }

        private void ApplyPendingBrightness()
        {
            if (pendingBrightness < 0) return;
            int pct = pendingBrightness;
            pendingBrightness = -1;
            string via, err;
            bool ok = Brightness.Set(pct, out via, out err);
            if (ok)
            {
                currentBrightnessPct = pct;
                if (via != null) brightnessSource = via;
            }
            else
            {
                brightnessSource = "\u5199\u5165\u5931\u8d25";
                AppLog.Write("Brightness.Set(" + pct + ") failed: " + err);
            }
            brightnessCheckedAt = DateTime.UtcNow;
            if (form != null && form.Visible) form.RefreshTelemetry();
        }

        public void SetAutoBrightnessEnabled(bool enabled)
        {
            if (config.AutoBrightnessEnabled == enabled) return;
            config.AutoBrightnessEnabled = enabled;
            configDirty = true;
            AppLog.Write("AutoBrightness=" + enabled);
            if (enabled)
            {
                autoEmaLux = -1.0;
                autoTargetPct = -1;
                int cur = currentBrightnessPct > 0 ? currentBrightnessPct : ReadBrightnessNow();
                autoCurrentPct = cur > 0 ? Utils.ClampInt(cur, 5, 100) : Utils.ClampInt(config.ManualBrightness, 5, 100);
                autoBrightTimer.Enabled = true;
                RequestAlsRefresh();
            }
            else
            {
                autoBrightTimer.Enabled = false;
                if (autoCurrentPct > 0) config.ManualBrightness = Utils.ClampInt(autoCurrentPct, 5, 100);
                autoTargetPct = -1;
                autoEmaLux = -1.0;
            }
            SaveConfigNow();
            SyncUi();
        }

        private static int MapLuxToBrightness(double lux)
        {
            if (lux < 0.0) return -1;
            double x = Math.Log10(Math.Max(0.0, lux) + 1.0);
            double[] lx = { 0.0, 0.7, 1.3, 1.9, 2.4, 2.8, 3.1, 3.4 };
            int[] bp = { 18, 22, 30, 42, 56, 70, 84, 100 };
            if (x <= lx[0]) return bp[0];
            for (int i = 1; i < lx.Length; i++)
            {
                if (x <= lx[i])
                {
                    double f = (x - lx[i - 1]) / (lx[i] - lx[i - 1]);
                    return (int)Math.Round(bp[i - 1] + f * (bp[i] - bp[i - 1]));
                }
            }
            return bp[bp.Length - 1];
        }

        private void AutoBrightTick()
        {
            if (!config.AutoBrightnessEnabled) return;
            if ((DateTime.UtcNow - alsAt).TotalMilliseconds > 1300.0 && alsBusy == 0) RequestAlsRefresh();
            if (alsLux < 0) return;
            if ((DateTime.UtcNow - alsAt).TotalSeconds > 8.0) return;

            if (autoCurrentPct <= 0)
            {
                int cur = currentBrightnessPct > 0 ? currentBrightnessPct : ReadBrightnessNow();
                autoCurrentPct = cur > 0 ? cur : config.ManualBrightness;
                autoCurrentPct = Utils.ClampInt(autoCurrentPct, 5, 100);
            }
            if (autoEmaLux < 0.0) autoEmaLux = alsLux;
            else autoEmaLux = 0.35 * alsLux + 0.65 * autoEmaLux;

            int rawTarget = MapLuxToBrightness(autoEmaLux);
            if (rawTarget < 0) return;
            if (autoTargetPct < 0) autoTargetPct = rawTarget;
            else if (Math.Abs(rawTarget - autoTargetPct) >= 7) autoTargetPct = rawTarget;

            int next = autoCurrentPct;
            if (next < autoTargetPct) next = Math.Min(autoCurrentPct + 4, autoTargetPct);
            else if (next > autoTargetPct) next = Math.Max(autoCurrentPct - 4, autoTargetPct);

            if (next != autoCurrentPct)
            {
                string via, err;
                if (Brightness.Set(next, out via, out err))
                {
                    autoCurrentPct = next;
                    currentBrightnessPct = next;
                    config.ManualBrightness = next;
                    configDirty = true;
                    if (via != null) brightnessSource = via;
                }
                else
                {
                    AppLog.Write("AutoBrightness set failed: " + err);
                }
            }
            if (form != null && form.Visible) form.RefreshTelemetry();
        }

        // ---------------------------------------------------------------- audio tuning / orientation / EQ

        private void ApplyAudioSettingsStartup()
        {
            string err;
            bool okEq = AudioTuning.WriteEqPreset(config.EqPreset, out err);
            AppLog.Write("CaihongAudio EqPreset=" + config.EqPreset + " (" + AudioTuning.EqLabel(config.EqPreset) + ") startup ok=" + okEq + (!string.IsNullOrEmpty(err) ? " err=" + err : ""));
            lastSwapLr = -1;
            if (config.AutoSwapAudioOn180) CheckAudioOrientation();
        }

        private void CheckAudioOrientation()
        {
            int orient;
            if (DisplayManager.TryGetOrientation(out orient))
            {
                if (orient != curOrientation)
                {
                    curOrientation = orient;
                    AppLog.Write("Display orientation changed: dmDisplayOrientation=" + curOrientation);
                    if (form != null && form.Visible) form.RefreshTelemetry();
                }
            }
            if (!config.AutoSwapAudioOn180) return;
            int desired = (curOrientation == 2) ? 1 : 0;
            if (desired == lastSwapLr) return;
            int cur = AudioTuning.ReadSwapLR();
            if (cur == desired)
            {
                lastSwapLr = desired;
                return;
            }
            string err;
            bool ok = AudioTuning.WriteSwapLR(desired, out err);
            if (ok)
            {
                lastSwapLr = desired;
                AppLog.Write("CaihongAudio SwapLR=" + desired + " (orientation=" + curOrientation + ")");
            }
            else
            {
                lastSwapLr = -1;
                AppLog.Write("CaihongAudio SwapLR=" + desired + " write failed" + (!string.IsNullOrEmpty(err) ? ": " + err : ""));
            }
        }

        public bool AutoCollapseTaskbar
        {
            get { return config.AutoCollapseTaskbarInTabletMode; }
        }

        public bool AutoSwapAudio
        {
            get { return config.AutoSwapAudioOn180; }
        }

        public int EqPreset
        {
            get { return config.EqPreset; }
        }

        public int DisplayOrientation
        {
            get { return curOrientation; }
        }

        public void SetAutoCollapseTaskbar(bool enabled)
        {
            if (config.AutoCollapseTaskbarInTabletMode == enabled) return;
            config.AutoCollapseTaskbarInTabletMode = enabled;
            configDirty = true;
            AppLog.Write("AutoCollapseTaskbarInTabletMode=" + enabled);
            if (enabled)
            {
                if (!pogoAttached)
                {
                    ApplyTouchKeyboardPreference(true);
                    tabletModeActive = true;
                    BeginApplyTabletMode(true, "toggle-on-detached");
                }
                else
                {
                    ThreadPool.QueueUserWorkItem(delegate(object state)
                    {
                        string err;
                        TabletTaskbar.WriteTabletAutoHidePrefs(true, out err);
                        string slateErr;
                        TabletTaskbar.WriteConvertibleSlateMode(1, out slateErr);
                        AppLog.Write("TabletTaskbar toggle-on-attached: prefsErr=" + (err ?? "-") + " slateErr=" + (slateErr ?? "-"));
                    });
                }
            }
            else
            {
                ThreadPool.QueueUserWorkItem(delegate(object state)
                {
                    string err;
                    try { TabletTaskbar.DisableAutoHidePrefs(out err); } catch { }
                    try
                    {
                        bool restored = TabletTaskbar.RestoreIfOwned();
                        AppLog.Write("TabletTaskbar toggle-off: restoreOwned=" + restored);
                    }
                    catch { }
                });
            }
            SaveConfigNow();
            SyncUi();
        }

        public void SetAutoSwapAudio(bool enabled)
        {
            if (config.AutoSwapAudioOn180 == enabled) return;
            config.AutoSwapAudioOn180 = enabled;
            configDirty = true;
            AppLog.Write("AutoSwapAudioOn180=" + enabled);
            if (enabled)
            {
                lastSwapLr = -1;
                CheckAudioOrientation();
            }
            else
            {
                string err;
                bool ok = AudioTuning.WriteSwapLR(0, out err);
                lastSwapLr = 0;
                AppLog.Write("CaihongAudio SwapLR=0 (auto swap disabled, ok=" + ok + (!string.IsNullOrEmpty(err) ? " err=" + err : "") + ")");
            }
            SaveConfigNow();
            SyncUi();
        }

        public void SetEqPreset(int preset)
        {
            preset = Utils.ClampInt(preset, 0, 3);
            bool changed = config.EqPreset != preset;
            config.EqPreset = preset;
            if (changed) configDirty = true;
            string err;
            bool ok = AudioTuning.WriteEqPreset(preset, out err);
            AppLog.Write("CaihongAudio EqPreset=" + preset + " (" + AudioTuning.EqLabel(preset) + ") ok=" + ok + (!string.IsNullOrEmpty(err) ? " err=" + err : ""));
            if (!ok && config.ShowNotifications)
            {
                Notify("\u97f3\u9891\u5747\u8861\u5668", "\u5199\u5165 EQ \u5931\u8d25: " + (!string.IsNullOrEmpty(err) ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
            }
            if (changed) SaveConfigNow();
            SyncUi();
        }

        // ---------------------------------------------------------------- Pogo / BT settings / auto rotate

        public void SetAutoReconnectBt(bool enabled)
        {
            config.AutoReconnectBtKeyboard = enabled;
            configDirty = true;
            SaveConfigNow();
            SyncUi();
        }

        public void SetKeepDesktopBt(bool enabled)
        {
            config.KeepDesktopModeWhenBtKeyboardConnected = enabled;
            configDirty = true;
            SaveConfigNow();
            SyncUi();
        }

        public void SetBtKeyboardName(string name)
        {
            name = (name ?? "").Trim();
            if (config.BluetoothKeyboardName == name) return;
            config.BluetoothKeyboardName = name;
            configDirty = true;
            SaveConfigNow();
        }

        public void ToggleAutoRotate()
        {
            bool target = !autoRotateOn;
            string err;
            if (AutoRotationPref.WriteEnabled(target, out err))
            {
                autoRotateOn = target;
                AppLog.Write("AutoRotation Enable=" + (target ? 1 : 0));
                SyncUi();
            }
            else
            {
                AppLog.Write("AutoRotation write failed: " + err);
                if (config.ShowNotifications) Notify("\u81ea\u52a8\u65cb\u8f6c", "\u5207\u6362\u5931\u8d25: " + (err != null ? err : "\u672a\u77e5\u9519\u8bef"), ToolTipIcon.Warning);
                SyncUi();
            }
        }

        // ---------------------------------------------------------------- quick actions

        public void LockScreen()
        {
            try
            {
                if (form != null && form.Visible) form.HideFlyout();
                Native.LockWorkStation();
            }
            catch (Exception ex) { AppLog.Write("LockWorkStation error: " + ex.Message); }
        }

        public void MonitorOff()
        {
            try
            {
                if (form != null && form.Visible) form.HideFlyout();
                Native.SendMessageW(new IntPtr(0xFFFF), 0x0112u, new IntPtr(0xF170), new IntPtr(2));
            }
            catch (Exception ex) { AppLog.Write("MonitorOff error: " + ex.Message); }
        }

        public void Sleep()
        {
            try
            {
                if (form != null && form.Visible) form.HideFlyout();
                SaveConfigNow();
                Native.SetSuspendState(0, 0, 0);
            }
            catch (Exception ex) { AppLog.Write("Sleep error: " + ex.Message); }
        }

        public void ConfirmReboot()
        {
            DialogResult res;
            string msg = "\u5c06\u5173\u95ed\u6240\u6709\u5e94\u7528\u5e76\u91cd\u542f\u4e00\u52a0\u5e73\u677f Pro\u3002\n\n\u786e\u5b9a\u7acb\u5373\u6e05\u7406\u5e76\u91cd\u542f\u5417\uff1f";
            modalDepth++;
            try
            {
                if (form != null && form.Visible)
                {
                    res = MessageBox.Show(form, msg, "\u91cd\u542f\u786e\u8ba4", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
                }
                else
                {
                    res = MessageBox.Show(msg, "\u91cd\u542f\u786e\u8ba4", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
                }
            }
            finally
            {
                modalDepth--;
            }
            if (res != DialogResult.Yes) return;

            try
            {
                SaveConfigNow();
                string restoreErr;
                GammaManager.ApplyKelvin(6500, out restoreErr);
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo("shutdown.exe", "/r /t 0 /d p:4:1");
                psi.CreateNoWindow = true;
                psi.UseShellExecute = false;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                System.Diagnostics.Process.Start(psi);
                AppLog.Write("Clean reboot requested via shutdown.exe");
            }
            catch (Exception ex)
            {
                AppLog.Write("Reboot error: " + ex.Message);
                if (config.ShowNotifications) Notify("\u91cd\u542f\u5931\u8d25", ex.Message, ToolTipIcon.Error);
            }
        }

        public void ConfirmBootMenu()
        {
            DialogResult res;
            string msg = "\u5c06\u91cd\u542f\u5e76\u8fdb\u5165 UEFI \u5f15\u5bfc\u83dc\u5355\uff08Boot Menu\uff09\uff0c\u53ef\u9009\u62e9\u5b89\u5353\u6216 macOS\u3002\n\n\u6b64\u64cd\u4f5c\u4e0d\u4f1a\u4fee\u6539\u4efb\u4f55 GPT \u5206\u533a\u3002\u786e\u5b9a\u7acb\u5373\u91cd\u542f\u8fdb\u5f15\u5bfc\u5417\uff1f";
            modalDepth++;
            try
            {
                if (form != null && form.Visible)
                {
                    res = MessageBox.Show(form, msg, "\u91cd\u542f\u8fdb\u5f15\u5bfc", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
                }
                else
                {
                    res = MessageBox.Show(msg, "\u91cd\u542f\u8fdb\u5f15\u5bfc", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
                }
            }
            finally
            {
                modalDepth--;
            }
            if (res != DialogResult.Yes) return;

            try
            {
                SaveConfigNow();
                string restoreErr;
                GammaManager.ApplyKelvin(6500, out restoreErr);
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo("shutdown.exe", "/r /t 0");
                psi.CreateNoWindow = true;
                psi.UseShellExecute = false;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                System.Diagnostics.Process.Start(psi);
                AppLog.Write("Sharky Boot Menu reboot requested via shutdown.exe /r /t 0");
            }
            catch (Exception ex)
            {
                AppLog.Write("Boot menu reboot error: " + ex.Message);
                if (config.ShowNotifications) Notify("\u91cd\u542f\u8fdb\u5f15\u5bfc\u5931\u8d25", ex.Message, ToolTipIcon.Error);
            }
        }

        // ---------------------------------------------------------------- v3.7.5.1 SE Single-Slot 3-in-1 UEFI safe switcher (zero GPT writes)

        private DialogResult ShowConfirmDialog(string msg, string title)
        {
            Form owner = Form.ActiveForm;
            if (owner == null && form != null && form.Visible) owner = form;
            modalDepth++;
            try
            {
                if (owner != null)
                {
                    return MessageBox.Show(owner, msg, title, MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
                }
                return MessageBox.Show(msg, title, MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2);
            }
            finally
            {
                modalDepth--;
            }
        }

        private void ShowInfoDialog(string msg, string title, MessageBoxIcon icon)
        {
            Form owner = Form.ActiveForm;
            if (owner == null && form != null && form.Visible) owner = form;
            modalDepth++;
            try
            {
                if (owner != null) MessageBox.Show(owner, msg, title, MessageBoxButtons.OK, icon);
                else MessageBox.Show(msg, title, MessageBoxButtons.OK, icon);
            }
            finally
            {
                modalDepth--;
            }
        }

        private void RebootToSharkyBootMenu(string targetLabel)
        {
            try
            {
                SaveConfigNow();
                string restoreErr;
                GammaManager.ApplyKelvin(6500, out restoreErr);
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo("shutdown.exe", "/r /t 0");
                psi.CreateNoWindow = true;
                psi.UseShellExecute = false;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                System.Diagnostics.Process.Start(psi);
                AppLog.Write("Single-slot 3-in-1 safe reboot to Sharky Boot Menu requested (target=" + targetLabel + ", zero GPT writes)");
            }
            catch (Exception ex)
            {
                AppLog.Write("RebootToSharkyBootMenu(" + targetLabel + ") error: " + ex.Message);
                if (config.ShowNotifications) Notify("\u91cd\u542f\u5931\u8d25", ex.Message, ToolTipIcon.Error);
            }
        }

        // v3.7.6.0 SE: zero-GPT hardware SDAM2 direct reboot (with Sharky Boot Menu fallback)
        public void ConfirmSwitchToAndroid()
        {
            string msg = "\u5c06\u4ee5\u96f6 GPT \u5199\u5165\u7684\u786c\u4ef6 SDAM2 \u76f4\u542f\u91cd\u542f\uff0c\u4e00\u952e\u5207\u6362\u5230 ColorOS\uff1a\n\n"
                + "\u00b7 \u5355\u69fd 3 \u5408 1 UEFI \u76f4\u63a5\u8df3\u8f6c\uff0c\u4e0d\u4fee\u6539\u4efb\u4f55 GPT \u5206\u533a\n"
                + "\u00b7 \u82e5 CaihongBootSwitch \u4e0d\u53ef\u7528\u6216\u5931\u8d25\uff0c\u5c06\u81ea\u52a8\u56de\u9000\u91cd\u542f\u8fdb\u5165 Sharky Boot Menu \u624b\u52a8\u9009\u62e9 ColorOS\n\n"
                + "\u786e\u5b9a\u7acb\u5373\u91cd\u542f\u5207\u6362\u5417\uff1f";
            DialogResult res = ShowConfirmDialog(msg, "\u91cd\u542f\u5207\u6362 ColorOS");
            if (res != DialogResult.Yes) return;
            SwitchOsSafely(CaihongBootSwitch.ArgToAndroid, "ColorOS");
        }

        // v3.7.6.0 SE: zero-GPT hardware SDAM2 direct reboot (with Sharky Boot Menu fallback)
        public void ConfirmSwitchToMacOS()
        {
            string msg = "\u5c06\u4ee5\u96f6 GPT \u5199\u5165\u7684\u786c\u4ef6 SDAM2 \u76f4\u542f\u91cd\u542f\uff0c\u4e00\u952e\u5207\u6362\u5230 macOS\uff1a\n\n"
                + "\u00b7 \u5355\u69fd 3 \u5408 1 UEFI \u76f4\u63a5\u8df3\u8f6c\uff0c\u4e0d\u4fee\u6539\u4efb\u4f55 GPT \u5206\u533a\uff08\u65e0\u9700 boot_b \u955c\u50cf\uff09\n"
                + "\u00b7 \u82e5 CaihongBootSwitch \u4e0d\u53ef\u7528\u6216\u5931\u8d25\uff0c\u5c06\u81ea\u52a8\u56de\u9000\u91cd\u542f\u8fdb\u5165 Sharky Boot Menu \u624b\u52a8\u9009\u62e9 macOS\n\n"
                + "\u786e\u5b9a\u7acb\u5373\u91cd\u542f\u5207\u6362\u5417\uff1f";
            DialogResult res = ShowConfirmDialog(msg, "\u91cd\u542f\u5207\u6362 macOS");
            if (res != DialogResult.Yes) return;
            SwitchOsSafely(CaihongBootSwitch.ArgToMacos, "macOS");
        }

        // v3.7.6.0 SE: tries CaihongBootSwitch.exe (--to-android / --to-macos) first;
        // missing exe or non-zero exit cleanly falls back to Sharky Boot Menu reboot.
        private void SwitchOsSafely(string bootSwitchArg, string targetLabel)
        {
            if (CaihongBootSwitch.HasExe())
            {
                int rc = RunBootSwitch(bootSwitchArg);
                if (rc == 0) return;
                AppLog.Write("SwitchOsSafely: CaihongBootSwitch " + bootSwitchArg + " returned " + rc + " -> fallback Sharky Boot Menu (" + targetLabel + ")");
                if (config.ShowNotifications)
                {
                    Notify("\u5f15\u5bfc\u5207\u6362", "\u76f4\u542f\u5de5\u5177\u4e0d\u53ef\u7528\uff0c\u5df2\u56de\u9000 Sharky Boot Menu\uff08" + targetLabel + "\uff09", ToolTipIcon.Warning);
                }
            }
            else
            {
                AppLog.Write("SwitchOsSafely: CaihongBootSwitch.exe missing -> fallback Sharky Boot Menu (" + targetLabel + ")");
            }
            RebootToSharkyBootMenu(targetLabel);
        }

        // Elevated / hidden window launch; returns 0 when the direct reboot was accepted,
        // non-zero / -1 when the caller must fall back to Sharky Boot Menu.
        private int RunBootSwitch(string arg)
        {
            try
            {
                SaveConfigNow();
                string restoreErr;
                GammaManager.ApplyKelvin(6500, out restoreErr);
                System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo(CaihongBootSwitch.ExePath, arg);
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.WorkingDirectory = Path.GetDirectoryName(CaihongBootSwitch.ExePath);
                try
                {
                    using (System.Diagnostics.Process p = System.Diagnostics.Process.Start(psi))
                    {
                        if (p == null)
                        {
                            AppLog.Write("CaihongBootSwitch " + arg + " failed to start (null process)");
                            return -1;
                        }
                        string stdout = p.StandardOutput.ReadToEnd();
                        string stderr = p.StandardError.ReadToEnd();
                        if (!p.WaitForExit(15000))
                        {
                            AppLog.Write("CaihongBootSwitch " + arg + " still running after 15000ms (assuming zero-GPT SDAM2 reboot triggered)");
                            return 0;
                        }
                        int rc = p.ExitCode;
                        AppLog.Write("CaihongBootSwitch " + arg + " exit=" + rc + (stdout.Length > 0 ? " stdout=" + stdout.Trim() : "") + (stderr.Length > 0 ? " stderr=" + stderr.Trim() : ""));
                        return rc;
                    }
                }
                catch (System.ComponentModel.Win32Exception wex)
                {
                    if (wex.NativeErrorCode == 740)
                    {
                        System.Diagnostics.ProcessStartInfo epi = new System.Diagnostics.ProcessStartInfo(CaihongBootSwitch.ExePath, arg);
                        epi.UseShellExecute = true;
                        epi.Verb = "runas";
                        epi.WindowStyle = System.Diagnostics.ProcessWindowStyle.Hidden;
                        System.Diagnostics.Process.Start(epi);
                        AppLog.Write("CaihongBootSwitch " + arg + " relaunched elevated (runas, hidden)");
                        return 0;
                    }
                    AppLog.Write("CaihongBootSwitch " + arg + " Win32Exception: " + wex.Message);
                    return -1;
                }
            }
            catch (Exception ex)
            {
                AppLog.Write("CaihongBootSwitch " + arg + " error: " + ex.Message);
                return -1;
            }
        }

        // ---------------------------------------------------------------- config / tick / tray summary

        private void SaveConfigNow()
        {
            configDirty = false;
            try { config.Save(); } catch { }
        }

        private static string ReadOsBuildInfo()
        {
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion", false))
                {
                    if (k != null)
                    {
                        object prod = k.GetValue("ProductName");
                        object disp = k.GetValue("DisplayVersion");
                        object build = k.GetValue("CurrentBuildNumber");
                        object ubr = k.GetValue("UBR");
                        string s = prod != null ? Convert.ToString(prod, CultureInfo.InvariantCulture) : Environment.OSVersion.VersionString;
                        if (disp != null) s += " " + Convert.ToString(disp, CultureInfo.InvariantCulture);
                        if (build != null) s += " (Build " + Convert.ToString(build, CultureInfo.InvariantCulture);
                        if (ubr != null) s += "." + Convert.ToString(ubr, CultureInfo.InvariantCulture);
                        if (build != null) s += ")";
                        return s;
                    }
                }
            }
            catch { }
            return Environment.OSVersion.VersionString;
        }

        private static string ReadLogTail(string path, int maxLines)
        {
            try
            {
                if (!File.Exists(path)) return "(log file not found: " + path + ")";
                List<string> lines = new List<string>();
                using (FileStream fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (StreamReader sr = new StreamReader(fs, Encoding.UTF8, true))
                {
                    string line;
                    while ((line = sr.ReadLine()) != null)
                    {
                        lines.Add(line);
                        if (lines.Count > maxLines) lines.RemoveAt(0);
                    }
                }
                if (lines.Count == 0) return "(empty log)";
                return string.Join(Environment.NewLine, lines.ToArray());
            }
            catch (Exception ex)
            {
                return "(failed to read log: " + ex.Message + ")";
            }
        }

        public void ExportStatusReport()
        {
            try
            {
                string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                if (string.IsNullOrEmpty(desktop))
                    desktop = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Desktop");
                string path = Path.Combine(desktop, "CaihongWoA_Status.txt");
                StringBuilder sb = new StringBuilder();
                sb.AppendLine("CaihongWoA Status Report");
                sb.AppendLine("Generated: " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture));
                sb.AppendLine("CaihongControlCenter: v" + Program.AppVersion);
                sb.AppendLine("OS: " + ReadOsBuildInfo());
                sb.AppendLine("Display: " + curW + "x" + curH + " @ " + curHz + " Hz");
                sb.AppendLine("DRR: AutoDrrEnabled=" + (config.AutoDrrEnabled ? "true" : "false") + " AcRefreshHz=" + config.AcRefreshHz + " BatteryRefreshHz=" + config.BatteryRefreshHz);
                sb.AppendLine("NightLight: Enabled=" + (config.NightLightEnabled ? "true" : "false") + " ConfigKelvin=" + config.NightLightKelvin + "K AppliedKelvin=" + appliedKelvin + "K Status=" + nightStatus);
                sb.AppendLine("Audio: SwapLR=" + AudioTuning.ReadSwapLR() + " EqPreset=" + config.EqPreset + " (" + AudioTuning.EqLabel(config.EqPreset) + ")");
                sb.AppendLine("ScenarioRefresh: Mode=" + scenarioMode + " (" + ScenarioRefresh.ModeLabel(scenarioMode) + ") Ini=" + ScenarioRefresh.ConfigIniPath + " TargetHz=" + ScenarioRefresh.TargetHz(scenarioMode, scenarioAcOnline, scenarioFullscreenGame));
                sb.AppendLine("ScenarioState: Power=" + (scenarioAcOnline ? "AC" : "DC") + " FullscreenGame=" + (scenarioFullscreenGame ? "true" : "false") + " Foreground=" + (scenarioForegroundProc.Length > 0 ? scenarioForegroundProc : "-") + " Match=" + (scenarioMatchReason.Length > 0 ? scenarioMatchReason : "-"));
                sb.AppendLine("ScenarioWhitelist: " + scenarioGameWhitelist);
                sb.AppendLine("Power: BatteryPct=" + battPct + " AC=" + (battAc ? "true" : "false") + " WmiOk=" + (battWmiOk ? "true" : "false") + " ChargeMw=" + battChargeMw.ToString("0.0", CultureInfo.InvariantCulture) + " DischargeMw=" + battDischargeMw.ToString("0.0", CultureInfo.InvariantCulture));
                sb.AppendLine("FastChargePolicy: EnableFastCharge=" + fastChargePolicy + " (" + QcomPowerPolicy.PolicyLabel(fastChargePolicy) + ")");
                sb.AppendLine("ChargeLimitPolicy: ChargeLimitEnable=" + chargeLimitEnable + " ChargeLimitPercent=" + chargeLimitPercent + " ChargeLimitBypassOnce=" + chargeLimitBypassOnce + " Badge=" + ChargeLimitBadgeText);
                sb.AppendLine();
                sb.AppendLine("[QcomPower\\State]");
                sb.AppendLine("Available=" + (qcomPowerOk ? "true" : "false"));
                sb.AppendLine("UsbVoltMv=" + qcomUsbVoltMv + " UsbCurrMa=" + qcomUsbCurrMa + " UsbPowerMw=" + qcomUsbPowerMw);
                sb.AppendLine("BattVoltMv=" + qcomBattVoltMv + " BattCurrMa=" + qcomBattCurrMa + " BattPowerMw=" + qcomBattPowerMw + " BattTempDeciC=" + qcomBattTempDeciC);
                sb.AppendLine("FastChargeMode=" + qcomFastChargeMode + " (" + QcomPowerState.FastChargeModeLabel(qcomFastChargeMode) + ") PowerMaxW=" + qcomPowerMaxW + " Sc8547Ready=" + (qcomSc8547Ready ? "1" : "0"));
                sb.AppendLine("PdRequestedMv=" + qcomPdRequestedMv + " QcRequestedMv=" + qcomQcRequestedMv + " ThermalSuspended=" + (qcomThermalSuspended ? "1" : "0"));
                sb.AppendLine("AppliedIclMa=" + qcomAppliedIclMa + " TargetIclMa=" + qcomTargetIclMa + " AppliedFccMa=" + qcomAppliedFccMa + " TargetFccMa=" + qcomTargetFccMa + " AppliedFvMv=" + qcomAppliedFvMv + " LastSetRc=" + qcomLastSetRc + " Seq=" + qcomSeq);
                sb.AppendLine("ChargeLimitActive=" + qcomChargeLimitActive + " ChargeLimitBypassOnce=" + qcomChargeLimitBypassOnce + " ChargeLimitPct=" + qcomChargeLimitPct);
                sb.AppendLine("Status: " + PowerLineText);
                sb.AppendLine();
                sb.AppendLine("[CaihongPogo\\State]");
                PogoStateSnapshot ps = PogoRegistry.ReadFullState();
                sb.AppendLine("Available=" + (ps.Available ? "true" : "false"));
                sb.AppendLine("PogoAttached=" + ps.PogoAttached);
                sb.AppendLine("SlateMode=" + ps.SlateMode);
                sb.AppendLine("HallClosed=" + ps.HallClosed);
                sb.AppendLine("KeyboardBattery=" + ps.KeyboardBattery);
                sb.AppendLine("KeyboardMac=" + ps.KeyboardMac);
                sb.AppendLine("HostMacSynced=" + ps.HostMacSynced);
                sb.AppendLine("AttachSeq=" + ps.AttachSeq);
                sb.AppendLine();
                sb.AppendLine("[BleTouchpadBridge]");
                sb.AppendLine("Running=" + (BleTouchpadBridge.Running ? "true" : "false"));
                sb.AppendLine("IsBridging=" + (BleTouchpadBridge.IsBridging ? "true" : "false"));
                sb.AppendLine("ForwardedFrames=" + BleTouchpadBridge.ForwardedFrames);
                long lastTick = BleTouchpadBridge.LastPacketTick;
                sb.AppendLine("LastPacketTick=" + lastTick + (lastTick > 0 ? (" (" + new DateTime(lastTick, DateTimeKind.Utc).ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture) + ")") : ""));
                sb.AppendLine("LastError=" + BleTouchpadBridge.LastError);
                sb.AppendLine("Active=" + (BleTouchpadBridge.Active ? "true" : "false"));
                sb.AppendLine("SourceOpen=" + (BleTouchpadBridge.SourceOpen ? "true" : "false"));
                sb.AppendLine("SinkOpen=" + (BleTouchpadBridge.SinkOpen ? "true" : "false"));
                sb.AppendLine("SourceInLen=" + BleTouchpadBridge.SourceInLen);
                sb.AppendLine("PacketCount=" + BleTouchpadBridge.PacketCount);
                sb.AppendLine("InjectCount=" + BleTouchpadBridge.InjectCount);
                sb.AppendLine("WriteMethod=" + BleTouchpadBridge.WriteMethod);
                sb.AppendLine("SourcePath=" + BleTouchpadBridge.SourcePath);
                sb.AppendLine("SinkPath=" + BleTouchpadBridge.SinkPath);
                sb.AppendLine();
                sb.AppendLine("[ArmourySE]");
                sb.AppendLine("PerfProfile=" + perfProfile + " (" + ArmouryPerfPolicy.ShortLabel(perfProfile) + ")");
                sb.AppendLine("PowerPlan=Balanced 381b4222-f694-41f0-9685-ff5bb260df2e (S0ix-safe) Overlay=" + ArmouryPerfPolicy.OverlayLabel(perfProfile) + " HwIoctls=SM8550Perf");
                sb.AppendLine("BatteryProtect=" + ChargeLimitBadgeText + " ChargeLimitEnable=" + (chargeLimitEnable != 0 ? 1 : 0) + " Percent=" + chargeLimitPercent + " BypassOnce=" + (chargeLimitBypassOnce != 0 ? 1 : 0));
                sb.AppendLine("VolumePct=" + volumePct + " Muted=" + (volumeMuted ? "true" : "false"));
                sb.AppendLine("MonitorHudMode=" + config.MonitorHudMode + " Corner=" + config.MonitorHudCorner + " Opacity=" + config.MonitorHudOpacity + " InsetPx=" + config.MonitorHudInsetPx);
                sb.AppendLine("HotkeyCtrlAltSpace=" + (HotkeyRegistered ? "true" : "false"));
                sb.AppendLine("EBankMode=" + (EBankModeActiveValue ? "ON" : "OFF") + " Services=" + EBankServiceSummaryValue + " UKey=" + EBankUKeySummaryValue);
                sb.AppendLine();
                sb.AppendLine("[CaihongControlCenter.log tail (last 30 lines)]");
                sb.AppendLine(ReadLogTail(BleTouchpadBridge.BridgeLogPath, 30));
                File.WriteAllText(path, sb.ToString(), new UTF8Encoding(false));
                AppLog.Write("Status report exported: " + path);
                try
                {
                    System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo("notepad.exe", "\"" + path + "\"");
                    psi.UseShellExecute = true;
                    System.Diagnostics.Process.Start(psi);
                }
                catch (Exception ex)
                {
                    AppLog.Write("Status report notepad launch failed: " + ex.Message);
                }
                if (config.ShowNotifications) Notify("\u7cfb\u7edf\u72b6\u6001\u62a5\u544a\u5df2\u5bfc\u51fa", path, ToolTipIcon.Info);
            }
            catch (Exception ex)
            {
                AppLog.Write("Status report export failed: " + ex.Message);
                if (config.ShowNotifications) Notify("\u7cfb\u7edf\u72b6\u6001\u62a5\u544a\u5bfc\u51fa\u5931\u8d25", ex.Message, ToolTipIcon.Error);
            }
        }

        private void UiTick()
        {
            // v3.3.0.0 SE: ALL live IO runs on the CaihongTelemetry background worker.
            // UiTick only applies the in-memory snapshot + cheap UI refreshes (zero blocking IO).
            LiveTelemetrySnapshot snap = telemetry;
            ApplyTelemetrySnapshot(snap);
            bool anyUiVisible = (config.MonitorHudMode > 0) ||
                (armouryQuick != null && armouryQuick.Visible) ||
                (armouryDashboard != null && armouryDashboard.Visible) ||
                (form != null && form.Visible);
            telemetryFastCadence = anyUiVisible ? 1 : 0;
            UpdateTrayMenuTelemetry();
            CheckAudioOrientation();
            CheckSunsetAutoWarm();
            UpdateHudSnapshot();
            if (armouryQuick != null && armouryQuick.Visible) armouryQuick.RefreshLive();
            if (armouryDashboard != null && armouryDashboard.Visible) armouryDashboard.RefreshLive();
            if (form != null && form.Visible)
            {
                RequestBatteryWmi();
                if ((DateTime.UtcNow - alsAt).TotalMilliseconds > 1400.0 && alsBusy == 0) RequestAlsRefresh();
                if (!pogoAttached && (DateTime.UtcNow - btScanAt).TotalMilliseconds > 4000.0 && btScanBusy == 0) RequestBtStatusScan();
                if (configDirty) SaveConfigNow();
                form.RefreshTelemetry();
            }
            else
            {
                hiddenTick++;
                if (hiddenTick >= 4)
                {
                    hiddenTick = 0;
                    UpdateTrayPresentation();
                }
                if (!pogoAttached && config.KeepDesktopModeWhenBtKeyboardConnected && handoffBusy == 0 && btScanBusy == 0 && (DateTime.UtcNow - btScanAt).TotalMilliseconds > 8000.0)
                {
                    RequestBtStatusScan();
                }
                if (configDirty) SaveConfigNow();
            }
        }

        private void UpdateTrayPresentation()
        {
            if (tray == null || exiting) return;
            try { UpdateTrayMenuTelemetry(); }
            catch { }
        }

        // v3.7.3.0 SE: 0 = normal (protection off / one-time 100% override active),
        // 1 = armed (ChargeLimitEnable==1 && !BypassOnce && ChargeLimitActive==0),
        // 2 = hardware bypass active (ChargeLimitActive==1).
        private int CurrentTrayHeartState()
        {
            if (qcomChargeLimitActive != 0u) return IconFactory.HeartBypass;
            if (chargeLimitEnable != 0 && chargeLimitBypassOnce == 0 && qcomChargeLimitBypassOnce == 0u) return IconFactory.HeartArmed;
            return IconFactory.HeartNormal;
        }

        private Icon GetTrayStateIcon(bool pogo, int heartState)
        {
            int pi = pogo ? 0 : 1;
            if (heartState < IconFactory.HeartNormal || heartState > IconFactory.HeartBypass) heartState = IconFactory.HeartNormal;
            Icon cached = trayStateIcons[pi, heartState];
            if (cached == null)
            {
                cached = IconFactory.Create(pogo, heartState);
                trayStateIcons[pi, heartState] = cached;
            }
            return cached;
        }

        // v3.7.3.0 SE: cached/debounced — ONLY swaps tray.Icon when (pogo * 3 + heartState) changes.
        private void UpdateTrayBadgeState()
        {
            if (tray == null || exiting) return;
            int heartState = CurrentTrayHeartState();
            int key = (pogoAttached ? 0 : 3) + heartState;
            if (key != trayIconStateKey)
            {
                Icon desired = GetTrayStateIcon(pogoAttached, heartState);
                if (desired != null)
                {
                    tray.Icon = desired;
                    trayIconStateKey = key;
                }
            }
            // Windows NotifyIcon.Text hard limit is 63 chars (64 throws ArgumentOutOfRangeException)
            string tip = Utils.Truncate(BuildTrayTip(), 62);
            if (tray.Text != tip) tray.Text = tip;
        }

        private string BuildTrayTip()
        {
            string pct = battPct >= 0 ? (battPct + "%") : "--%";
            string bus = battAc ? "AC" : "DC";
            string tip = "\u4e00\u52a0\u5e73\u677f Pro \u63a7\u5236\u4e2d\u5fc3 | " + pct + " " + bus + " | " + curHz + "Hz | Pogo " + (pogoAttached ? "\u5df2\u5438\u9644" : "\u5df2\u5206\u79bb");
            int heartState = CurrentTrayHeartState();
            if (heartState == IconFactory.HeartBypass) tip += " | \u2665 80%\u65c1\u8def\u4e2d";
            else if (heartState == IconFactory.HeartArmed) tip += " | \u2665 80%\u4fdd\u62a4\u5f00";
            return tip;
        }

        public string FormatKeyboardBattery(int raw)
        {
            if (raw < 0) return "\u2014";
            if (raw <= 100) return raw + "%";
            if (raw >= 1500 && raw <= 5000) return (raw / 1000.0).ToString("0.00", CultureInfo.InvariantCulture) + " V";
            return raw.ToString(CultureInfo.InvariantCulture);
        }

        public string BatterySummary
        {
            get
            {
                if (battPct < 0) return "\u65e0\u7535\u6c60\u4fe1\u606f";
                string bus = battAc ? "AC" : "DC";
                double netMw = battChargeMw - battDischargeMw;
                if (battWmiOk && netMw > 50.0)
                {
                    return string.Format(CultureInfo.InvariantCulture, "{0}% \u00b7 {1} +{2:0.0}W", battPct, bus, netMw / 1000.0);
                }
                if (battWmiOk && netMw < -50.0)
                {
                    return string.Format(CultureInfo.InvariantCulture, "{0}% \u00b7 {1} -{2:0.0}W", battPct, bus, (-netMw) / 1000.0);
                }
                string st;
                if (!battAc) st = ((battFlag & 8) != 0) ? "\u5145\u7535\u4e2d" : "\u653e\u7535\u4e2d";
                else st = (battPct >= 100) ? "\u5df2\u5145\u6ee1" : "\u63a5\u901a\u7535\u6e90";
                return battPct + "% \u00b7 " + bus + " " + st;
            }
        }

        // Tray menu battery / power line: prefers live QcomPower\State fast-charge
        // telemetry (e.g. "充电: 9.0V / 1.9A (17.1W PD-9V)"), otherwise falls back
        // to battery % + charge/discharge wattage (e.g. "电池: 82% · +12.4W").
        public string PowerLineText
        {
            get
            {
                bool usbLive = qcomPowerOk && (qcomUsbVoltMv > 0u || qcomUsbCurrMa > 0u || qcomUsbPowerMw > 0u || qcomFastChargeMode > 0u);
                if (usbLive)
                {
                    double volts = qcomUsbVoltMv / 1000.0;
                    double amps = qcomUsbCurrMa / 1000.0;
                    double watts = qcomUsbPowerMw / 1000.0;
                    string mode = QcomPowerState.FastChargeModeLabel(qcomFastChargeMode);
                    return string.Format(CultureInfo.InvariantCulture, "\u5145\u7535: {0:0.0}V / {1:0.0}A ({2:0.0}W {3})", volts, amps, watts, mode) + QcomExtraText();
                }
                if (battPct >= 0)
                {
                    string label = battAc ? "\u5145\u7535" : "\u7535\u6c60";
                    double netMw = battChargeMw - battDischargeMw;
                    if (battWmiOk && Math.Abs(netMw) > 50.0)
                    {
                        return string.Format(CultureInfo.InvariantCulture, "{0}: {1}% \u00b7 {2}{3:0.0}W",
                            label, battPct, netMw >= 0.0 ? "+" : "-", Math.Abs(netMw) / 1000.0);
                    }
                    return string.Format(CultureInfo.InvariantCulture, "{0}: {1}%", label, battPct);
                }
                return qcomPowerOk ? "\u7535\u6e90: \u7b49\u5f85\u8bfb\u6570" : "\u7535\u6e90: \u2014";
            }
        }

        public string PowerDetailText
        {
            get
            {
                if (!qcomPowerOk) return "QcomPower\\State \u6682\u65e0\u6570\u636e";
                return string.Format(CultureInfo.InvariantCulture,
                    "QcomPower\\State: UsbVoltMv={0} UsbCurrMa={1} UsbPowerMw={2} FastChargeMode={3} ({4}) PowerMaxW={20} Sc8547Ready={5}\nBattVoltMv={6} BattCurrMa={7} BattPowerMw={8} BattTempDeciC={9}\nPdReq={10}mV QcReq={11}mV Icl={12}/{13}mA Fcc={14}/{15}mA Fv={16}mV Thermal={17} Rc={18} Seq={19}",
                    qcomUsbVoltMv, qcomUsbCurrMa, qcomUsbPowerMw, qcomFastChargeMode,
                    QcomPowerState.FastChargeModeLabel(qcomFastChargeMode), qcomSc8547Ready ? "1" : "0",
                    qcomBattVoltMv, qcomBattCurrMa, qcomBattPowerMw, qcomBattTempDeciC,
                    qcomPdRequestedMv, qcomQcRequestedMv, qcomAppliedIclMa, qcomTargetIclMa,
                    qcomAppliedFccMa, qcomTargetFccMa, qcomAppliedFvMv, qcomThermalSuspended ? "1" : "0",
                    qcomLastSetRc, qcomSeq, qcomPowerMaxW);
            }
        }

        private bool TryGetNetPowerW(out double netW)
        {
            if (qcomPowerOk && qcomBattVoltMv > 0u)
            {
                netW = qcomBattPowerMw / 1000.0;
                return true;
            }
            if (battWmiOk)
            {
                netW = (battChargeMw - battDischargeMw) / 1000.0;
                return true;
            }
            netW = 0.0;
            return false;
        }

        private string QcomExtraText()
        {
            if (!qcomPowerOk) return "";
            StringBuilder sb = new StringBuilder();
            double netW;
            if (TryGetNetPowerW(out netW))
            {
                sb.Append(" \u00b7 \u51c0\u5165 ");
                if (netW >= 0.0) sb.Append("+");
                sb.Append(netW.ToString("0.0", CultureInfo.InvariantCulture)).Append("W");
            }
            if (qcomBattTempDeciC != 0)
            {
                sb.Append(" \u00b7 ").Append((qcomBattTempDeciC / 10.0).ToString("0.0", CultureInfo.InvariantCulture)).Append("\u00b0C");
            }
            sb.Append(" \u00b7 SC8547").Append(qcomSc8547Ready ? "\u2713" : "\u2717");
            return sb.ToString();
        }

        public string GpuSummary
        {
            get
            {
                if (gpu == null || !gpu.Valid) return "\u7b49\u5f85 adreno750.log";
                string t = gpu.HasTemp ? (gpu.TempC + "\u00b0C") : "--\u00b0C";
                string f = gpu.HasFreq ? (gpu.FreqMhz + " MHz") : "-- MHz";
                return t + " \u00b7 " + f;
            }
        }

        public string DisplaySummary
        {
            get { return curW + "\u00d7" + curH + " @ " + curHz + " Hz"; }
        }

        public string PogoTileSummary
        {
            get
            {
                if (!hasPogoRead) return "\u8bfb\u53d6\u4e2d\u2026";
                if (pogoAttached) return "\u5df2\u5438\u9644 \u00b7 \u7535\u91cf " + FormatKeyboardBattery(pogoBatt);
                return "\u5df2\u5206\u79bb";
            }
        }

        public string PogoStatusLine
        {
            get
            {
                if (!hasPogoRead) return "Pogo: \u8bfb\u53d6\u4e2d\u2026";
                if (pogoAttached)
                {
                    if (pogoFromRegistry) return "PogoAttached=1 \u00b7 AttachSeq=" + pogoSeq + " \u00b7 \u952e\u76d8\u7535\u91cf " + FormatKeyboardBattery(pogoBatt);
                    return "Pogo \u5df2\u5438\u9644 (RawInput \u68c0\u6d4b)";
                }
                if (pogoFromRegistry) return "PogoAttached=0 \u00b7 AttachSeq=" + pogoSeq + " \u00b7 \u672a\u5438\u9644";
                return "Pogo \u672a\u5438\u9644 (RawInput \u68c0\u6d4b)";
            }
        }

        public bool ModeUsesDesktop
        {
            get { return pogoAttached || !tabletModeActive; }
        }

        public string ModePillText
        {
            get
            {
                if (pogoAttached) return "\u684c\u9762\u6a21\u5f0f \u00b7 Pogo \u6709\u7ebf";
                if (!tabletModeActive) return "\u684c\u9762\u6a21\u5f0f \u00b7 \u84dd\u7259\u952e\u76d8";
                return "\u5e73\u677f\u6a21\u5f0f \u00b7 \u89e6\u6478\u952e\u76d8";
            }
        }

        public string ModeExplainText
        {
            get
            {
                if (pogoAttached) return "\u78c1\u5438\u952e\u76d8\u5df2\u5438\u9644\uff1a\u684c\u9762\u6a21\u5f0f\uff0c\u89e6\u6478\u952e\u76d8\u81ea\u52a8\u5f39\u51fa\u5df2\u5173\u95ed\u3002";
                if (!tabletModeActive)
                {
                    return "\u78c1\u5438\u5df2\u62d4\u4e0b\uff0c\u84dd\u7259\u952e\u76d8" + (btName.Length > 0 ? "\u300c" + btName + "\u300d" : "") + "\u5df2\u8fde\u63a5\uff1a\u4fdd\u6301\u684c\u9762\u6a21\u5f0f\u3002";
                }
                string collapse = config.AutoCollapseTaskbarInTabletMode ? "\u4efb\u52a1\u680f\u81ea\u52a8\u6536\u8d77\u3001" : "";
                return "\u78c1\u5438\u5df2\u62d4\u4e0b\uff1a\u5e73\u677f\u6a21\u5f0f\uff0c" + collapse + "\u70b9\u51fb\u8f93\u5165\u6846\u81ea\u52a8\u5f39\u51fa\u89e6\u6478\u952e\u76d8\u3002";
            }
        }

        public string AlsStatusLine
        {
            get
            {
                string luxPart = alsLux >= 0 ? (alsLux + " lux (" + alsSource + ")") : ("\u2014 (" + alsSource + ")");
                if (!config.AutoBrightnessEnabled)
                {
                    return "\u73af\u5883\u5149 " + luxPart + " \u00b7 \u81ea\u52a8\u4eae\u5ea6\u5df2\u5173\u95ed";
                }
                if (alsLux < 0) return "\u81ea\u52a8\u4eae\u5ea6\u5df2\u5f00\u542f \u00b7 \u7b49\u5f85\u73af\u5883\u5149\u91c7\u6837";
                string target = autoTargetPct > 0 ? (autoTargetPct + "%") : "\u91c7\u6837\u4e2d";
                string cur = autoCurrentPct > 0 ? (autoCurrentPct + "%") : "\u2014";
                return "\u73af\u5883\u5149 " + luxPart + " \u00b7 \u76ee\u6807 " + target + " \u00b7 \u5f53\u524d " + cur;
            }
        }

        // ---------------------------------------------------------------- tray menu

        private void BuildMenu()
        {
            menu = new ContextMenuStrip();
            menu.Renderer = new DarkMenuRenderer();
            menu.ShowImageMargin = false;
            menu.ShowCheckMargin = true;
            menu.ShowItemToolTips = true;
            menu.BackColor = Ui.Card;
            menu.ForeColor = Ui.TextMain;
            menu.Font = Ui.MakeFont(9.1f, false);
            menu.Padding = new Padding(Ui.S(4), Ui.S(4), Ui.S(4), Ui.S(4));

            miArmoury = new ToolStripMenuItem("\u6253\u5f00\u5965\u521b\u63a7\u5236\u53f0 SE");
            miArmoury.Font = Ui.MakeFont(9.1f, true);
            miArmoury.Click += delegate { ShowArmouryDashboard(); };
            menu.Items.Add(miArmoury);

            miQuick = new ToolStripMenuItem("\u5feb\u6377\u63a7\u5236\u4e2d\u5fc3 SE (Ctrl+Alt+Space)");
            miQuick.Click += delegate { ShowQuickCommandCenter(); };
            menu.Items.Add(miQuick);

            miOverlayCustomizer = new ToolStripMenuItem("\u81ea\u5b9a\u4e49 3\u00d74 \u5feb\u6377\u6d6e\u5c42\u2026");
            miOverlayCustomizer.Click += delegate { ShowOverlayCustomizer(); };
            menu.Items.Add(miOverlayCustomizer);

            miOpen = new ToolStripMenuItem("\u6253\u5f00\u63a7\u5236\u9762\u677f");
            miOpen.Click += delegate { ShowFlyout(); };
            menu.Items.Add(miOpen);
            menu.Items.Add(new ToolStripSeparator());

            miPogoInfo = new ToolStripMenuItem("\u78c1\u5438\u952e\u76d8: \u8bfb\u53d6\u4e2d\u2026");
            miPogoInfo.Enabled = false;
            menu.Items.Add(miPogoInfo);

            miModeInfo = new ToolStripMenuItem("\u6a21\u5f0f: \u2014");
            miModeInfo.Enabled = false;
            menu.Items.Add(miModeInfo);

            miPowerInfo = new ToolStripMenuItem("\u7535\u6e90: \u8bfb\u53d6\u4e2d\u2026");
            miPowerInfo.Enabled = false;
            menu.Items.Add(miPowerInfo);

            miFastCharge = new ToolStripMenuItem("\u5145\u7535\u7b56\u7565");
            miFastChargeAuto = new ToolStripMenuItem("\u81ea\u52a8\u5feb\u5145 (9V PD/QC \u00b7 \u63a8\u8350)");
            miFastChargeAuto.Click += delegate { SetFastChargePolicy(QcomPowerPolicy.ModeAuto); };
            miFastCharge.DropDownItems.Add(miFastChargeAuto);
            miFastChargeBalance = new ToolStripMenuItem("\u5747\u8861 18W (9V/2A \u4e0a\u9650)");
            miFastChargeBalance.Click += delegate { SetFastChargePolicy(QcomPowerPolicy.ModeBalanced); };
            miFastCharge.DropDownItems.Add(miFastChargeBalance);
            miFastChargeConservative = new ToolStripMenuItem("\u4fdd\u5b88 5V \u6162\u5145 (\u5173\u95ed\u5347\u538b)");
            miFastChargeConservative.Click += delegate { SetFastChargePolicy(QcomPowerPolicy.ModeConservative); };
            miFastCharge.DropDownItems.Add(miFastChargeConservative);
            SetupSubMenu(miFastCharge);
            menu.Items.Add(miFastCharge);

            // v3.2.0.0 SE: 80% battery health protection + one-time 100% override
            miChargeLimit = new ToolStripMenuItem("80% \u7535\u6c60\u5065\u5eb7\u4fdd\u62a4 (\u65c1\u8def\u4f9b\u7535)");
            miChargeLimit.Click += delegate { ToggleChargeLimitEnabled(); };
            menu.Items.Add(miChargeLimit);

            miChargeLimitBypassOnce = new ToolStripMenuItem("\u5355\u6b21\u5173\u95ed (\u672c\u6b21\u5145\u81f3 100%)");
            miChargeLimitBypassOnce.Click += delegate { ToggleChargeLimitBypassOnce(); };
            menu.Items.Add(miChargeLimitBypassOnce);

            // v3.6.0.0 SE: native E-Bank Mode (ABC / ICBC / PSBC) + live USB U-Key status
            miEBankMode = new ToolStripMenuItem("\u7f51\u94f6\u529e\u516c\u6a21\u5f0f (\u519c/\u5de5/\u90ae\u50a8)");
            miEBankMode.Click += delegate { ToggleEBankMode(); };
            menu.Items.Add(miEBankMode);
            menu.Items.Add(new ToolStripSeparator());

            miHz = new ToolStripMenuItem("\u663e\u793a\u5237\u65b0\u7387");
            for (int i = 0; i < HzValues.Length; i++)
            {
                int hz = HzValues[i];
                ToolStripMenuItem it = new ToolStripMenuItem(hz + " Hz");
                it.Click += delegate { ApplyManualHz(hz); };
                miHz.DropDownItems.Add(it);
                miHzItems[i] = it;
            }
            SetupSubMenu(miHz);
            menu.Items.Add(miHz);

            miNight = new ToolStripMenuItem("\u62a4\u773c\u8272\u8c03");
            miNightOff = new ToolStripMenuItem("\u5173\u95ed\uff086500K \u6807\u51c6\uff09");
            miNightOff.Click += delegate { DisableNightLight(); };
            miNight.DropDownItems.Add(miNightOff);
            miNight.DropDownItems.Add(new ToolStripSeparator());
            string[] presetNames = { "6500K \u6807\u51c6", "5000K \u6696\u767d", "4000K \u62a4\u773c", "3200K \u591c\u95f4" };
            for (int i = 0; i < PresetKelvin.Length; i++)
            {
                int k = PresetKelvin[i];
                ToolStripMenuItem it = new ToolStripMenuItem(presetNames[i]);
                it.Click += delegate { SetPresetKelvin(k); };
                miNight.DropDownItems.Add(it);
                miNightPresets[i] = it;
            }
            SetupSubMenu(miNight);
            menu.Items.Add(miNight);

            miAutoDrr = new ToolStripMenuItem("\u667a\u80fd\u5237\u65b0\u7387\uff08AC / \u7535\u6c60\uff09");
            miAutoDrr.Click += delegate { SetAutoDrr(!config.AutoDrrEnabled); };
            menu.Items.Add(miAutoDrr);

            miAutoBright = new ToolStripMenuItem("\u81ea\u52a8\u4eae\u5ea6\uff08ALS \u2192 \u80cc\u5149\uff09");
            miAutoBright.Click += delegate { SetAutoBrightnessEnabled(!config.AutoBrightnessEnabled); };
            menu.Items.Add(miAutoBright);

            miAutoRotate = new ToolStripMenuItem("\u81ea\u52a8\u65cb\u8f6c");
            miAutoRotate.Click += delegate { ToggleAutoRotate(); };
            menu.Items.Add(miAutoRotate);

            miTaskbarCollapse = new ToolStripMenuItem("\u5e73\u677f\u6a21\u5f0f\u81ea\u52a8\u6536\u8d77\u4efb\u52a1\u680f");
            miTaskbarCollapse.Click += delegate { SetAutoCollapseTaskbar(!config.AutoCollapseTaskbarInTabletMode); };
            menu.Items.Add(miTaskbarCollapse);

            miAutoSwap = new ToolStripMenuItem("\u6a2a\u5c4f 180\u00b0 \u81ea\u52a8\u7ffb\u8f6c\u5de6\u53f3\u58f0\u9053");
            miAutoSwap.Click += delegate { SetAutoSwapAudio(!config.AutoSwapAudioOn180); };
            menu.Items.Add(miAutoSwap);

            miBtPair = new ToolStripMenuItem("\u84dd\u7259\u914d\u5bf9 / \u91cd\u8fde\u952e\u76d8\u2026");
            miBtPair.Click += delegate { RequestManualBtHandoff(); };
            menu.Items.Add(miBtPair);

            menu.Items.Add(new ToolStripSeparator());

            miLock = new ToolStripMenuItem("\u9501\u5c4f");
            miLock.Click += delegate { LockScreen(); };
            menu.Items.Add(miLock);

            miMonitorOff = new ToolStripMenuItem("\u5173\u95ed\u5c4f\u5e55");
            miMonitorOff.Click += delegate { MonitorOff(); };
            menu.Items.Add(miMonitorOff);

            miSleep = new ToolStripMenuItem("\u7761\u7720");
            miSleep.Click += delegate { Sleep(); };
            menu.Items.Add(miSleep);

            miReboot = new ToolStripMenuItem("\u6e05\u7406\u5e76\u91cd\u542f\u2026");
            miReboot.Click += delegate { ConfirmReboot(); };
            menu.Items.Add(miReboot);

            miBootMenu = new ToolStripMenuItem("\u91cd\u542f\u8fdb\u5f15\u5bfc (\u5b89\u5353/macOS)\u2026");
            miBootMenu.Click += delegate { ConfirmBootMenu(); };
            menu.Items.Add(miBootMenu);

            miExportStatus = new ToolStripMenuItem("\u5bfc\u51fa\u7cfb\u7edf\u72b6\u6001\u62a5\u544a");
            miExportStatus.Click += delegate { ExportStatusReport(); };
            menu.Items.Add(miExportStatus);

            menu.Items.Add(new ToolStripSeparator());

            miExit = new ToolStripMenuItem("\u9000\u51fa");
            miExit.Click += delegate { ExitAll(); };
            menu.Items.Add(miExit);

            menu.Opening += delegate
            {
                try { SyncMenuState(); } catch (Exception ex) { AppLog.Write("Menu opening error: " + ex.Message); }
            };
        }

        private void SetupSubMenu(ToolStripMenuItem item)
        {
            item.DropDown.Renderer = menu.Renderer;
            item.DropDown.BackColor = Ui.Card;
            item.DropDown.ForeColor = Ui.TextMain;
            item.DropDown.Font = menu.Font;
        }

        private void SyncMenuState()
        {
            autoRotateOn = AutoRotationPref.ReadEnabled();
            RefreshPowerStatus();
            RefreshQcomPowerState();
            RefreshFastChargePolicy();
            RefreshChargeLimitPolicy();
            miModeInfo.Text = "\u6a21\u5f0f: " + ModePillText;
            miPowerInfo.Text = PowerLineText;
            miPowerInfo.ToolTipText = PowerDetailText;
            UpdateTrayMenuTelemetry();
            for (int i = 0; i < miHzItems.Length; i++) miHzItems[i].Checked = (HzValues[i] == curHz);
            miNightOff.Checked = !config.NightLightEnabled;
            for (int i = 0; i < miNightPresets.Length; i++)
            {
                miNightPresets[i].Checked = config.NightLightEnabled && config.NightLightKelvin == PresetKelvin[i];
            }
            miAutoDrr.Checked = config.AutoDrrEnabled;
            miAutoBright.Checked = config.AutoBrightnessEnabled;
            miAutoRotate.Checked = autoRotateOn;
            miTaskbarCollapse.Checked = config.AutoCollapseTaskbarInTabletMode;
            miAutoSwap.Checked = config.AutoSwapAudioOn180;
            miBtPair.Enabled = handoffBusy == 0;
            miBtPair.Text = handoffBusy != 0 ? "\u84dd\u7259\u8fde\u63a5\u4e2d\u2026" : "\u84dd\u7259\u914d\u5bf9 / \u91cd\u8fde\u952e\u76d8\u2026";
        }

        private void UpdateTrayMenuTelemetry()
        {
            if (exiting) return;
            try
            {
                UpdateTrayBadgeState();
                string powerLine = PowerLineText;
                if (miPowerInfo != null)
                {
                    if (miPowerInfo.Text != powerLine) miPowerInfo.Text = powerLine;
                    string detail = PowerDetailText;
                    if (miPowerInfo.ToolTipText != detail) miPowerInfo.ToolTipText = detail;
                }
                if (miFastCharge != null)
                {
                    bool usbLive = qcomPowerOk && (qcomUsbVoltMv > 0u || qcomUsbCurrMa > 0u || qcomUsbPowerMw > 0u || qcomFastChargeMode > 0u);
                    string title = "\u5145\u7535\u7b56\u7565: " + QcomPowerPolicy.ShortLabel(fastChargePolicy);
                    if (usbLive) title += " \u00b7 " + powerLine;
                    if (miFastCharge.Text != title) miFastCharge.Text = title;
                    string tip = "EnableFastCharge=" + fastChargePolicy + " (" + QcomPowerPolicy.PolicyLabel(fastChargePolicy) + ")\n" + PowerDetailText;
                    if (miFastCharge.ToolTipText != tip) miFastCharge.ToolTipText = tip;
                }
                if (miFastChargeAuto != null) miFastChargeAuto.Checked = (fastChargePolicy == QcomPowerPolicy.ModeAuto);
                if (miFastChargeBalance != null) miFastChargeBalance.Checked = (fastChargePolicy == QcomPowerPolicy.ModeBalanced);
                if (miFastChargeConservative != null) miFastChargeConservative.Checked = (fastChargePolicy == QcomPowerPolicy.ModeConservative);
                if (miChargeLimit != null)
                {
                    bool clOn = chargeLimitEnable != 0;
                    miChargeLimit.Checked = clOn;
                    string clTitle = "80% \u7535\u6c60\u5065\u5eb7\u4fdd\u62a4 (\u65c1\u8def\u4f9b\u7535) \u00b7 " + ChargeLimitBadgeText;
                    if (miChargeLimit.Text != clTitle) miChargeLimit.Text = clTitle;
                    string clTip = "ChargeLimitEnable=" + chargeLimitEnable + " (" + ChargeLimitBadgeText + ")\nChargeLimitPercent=" + chargeLimitPercent + " \u00b7 ChargeLimitBypassOnce=" + chargeLimitBypassOnce + "\nPM8550B \u7cfb\u7edf\u65c1\u8def\u4f9b\u7535\uff1a\u5145\u81f3 80% \u540e\u7531\u9002\u914d\u5668\u76f4\u63a5\u4f9b\u7535\uff0c\u51cf\u5c11\u7535\u6c60\u53d1\u70ed\u4e0e\u8001\u5316";
                    if (miChargeLimit.ToolTipText != clTip) miChargeLimit.ToolTipText = clTip;
                }
                if (miChargeLimitBypassOnce != null)
                {
                    bool clOn2 = chargeLimitEnable != 0;
                    if (miChargeLimitBypassOnce.Enabled != clOn2) miChargeLimitBypassOnce.Enabled = clOn2;
                    bool once = clOn2 && ((chargeLimitBypassOnce != 0) || (qcomChargeLimitBypassOnce != 0u));
                    miChargeLimitBypassOnce.Checked = once;
                    string onceTip = "\u672c\u6b21\u63d2\u7535\u5145\u81f3 100%\uff0c\u62d4\u7ebf\u540e\u81ea\u52a8\u6062\u590d 80% \u65c1\u8def\u4fdd\u62a4\nChargeLimitBypassOnce=" + (once ? 1 : 0) + " \u00b7 QcomPower \u5185\u6838\u5728 USB \u62d4\u7ebf\u65f6\u81ea\u52a8\u91cd\u7f6e\u4e3a 0";
                    if (miChargeLimitBypassOnce.ToolTipText != onceTip) miChargeLimitBypassOnce.ToolTipText = onceTip;
                }
                if (miEBankMode != null)
                {
                    bool ebOn = EBankModeActiveValue;
                    miEBankMode.Checked = ebOn;
                    string ebTitle = "\u7f51\u94f6\u529e\u516c\u6a21\u5f0f (\u519c/\u5de5/\u90ae\u50a8) \u00b7 " + EBankSummaryValue;
                    if (miEBankMode.Text != ebTitle) miEBankMode.Text = ebTitle;
                    string ebTip = "\u519c\u4e1a\u94f6\u884c / \u5de5\u5546\u94f6\u884c / \u90ae\u50a8\u94f6\u884c\u4f01\u4e1a\u7f51\u94f6\u540e\u53f0\u670d\u52a1\u4e0e\u667a\u80fd\u5361\u670d\u52a1\n\u5f00\u542f\u65f6\u81ea\u52a8\u542f\u7528 QcomPower 80% \u7535\u6c60\u4fdd\u62a4\uff1b\u5173\u95ed\u65f6\u4ec5\u505c\u6b62 5 \u4e2a\u7f51\u94f6\u670d\u52a1";
                    if (miEBankMode.ToolTipText != ebTip) miEBankMode.ToolTipText = ebTip;
                }
                if (miModeInfo != null)
                {
                    string modeLine = "\u6a21\u5f0f: " + ModePillText;
                    if (miModeInfo.Text != modeLine) miModeInfo.Text = modeLine;
                }
                UpdateKeyboardMenuStatus();
            }
            catch { }
        }

        private void UpdateKeyboardMenuStatus()
        {
            if (miPogoInfo == null) return;
            string text;
            string tip;
            if (pogoAttached)
            {
                text = "\u78c1\u5438\u952e\u76d8: \u5df2\u5438\u9644 (\u7535\u91cf " + FormatKeyboardBattery(pogoBatt) + ") \u00b7 \u684c\u9762\u6a21\u5f0f";
                tip = PogoStatusLine;
            }
            else if (BleTouchpadBridge.IsBridging)
            {
                text = "\u84dd\u7259\u952e\u76d8: \u7cbe\u786e\u89e6\u6478\u677f\u6865\u63a5\u4e2d (\u5df2\u8f6c\u53d1 " + BleTouchpadBridge.ForwardedFrames + " \u5e27) \u00b7 \u5e73\u677f\u6a21\u5f0f";
                tip = "BLE touchpad bridge active (forwarded=" + BleTouchpadBridge.ForwardedFrames + ", " + BleTouchpadBridge.WriteMethod + ")";
            }
            else
            {
                text = "\u84dd\u7259\u952e\u76d8: \u7b49\u5f85\u8fde\u63a5 / \u672a\u68c0\u6d4b\u5230\u89e6\u63a7\u677f \u00b7 \u5e73\u677f\u6a21\u5f0f";
                tip = "PogoAttached=0; BleTouchpadBridge " + (BleTouchpadBridge.Running ? "waiting for touchpad" : "stopped");
            }
            if (miPogoInfo.Text != text) miPogoInfo.Text = text;
            if (miPogoInfo.ToolTipText != tip) miPogoInfo.ToolTipText = tip;
        }

        // ---------------------------------------------------------------- shutdown

        public void ExitAll()
        {
            if (exiting) return;
            exiting = true;
            Cleanup();
            try { ExitThread(); } catch { }
        }

        private void Cleanup()
        {
            if (cleanedUp) return;
            cleanedUp = true;
            exiting = true;
            try { StopTimers(); } catch { }
            try { StopTelemetryWorker(); } catch { }
            try { if (ultraDim != null) { ultraDim.CloseForExit(); ultraDim.Dispose(); ultraDim = null; } } catch { }
            try { if (armouryHotkey != null) { armouryHotkey.UnregisterHotkey(); armouryHotkey = null; } } catch { }
            try { if (armouryQuick != null) { armouryQuick.CloseForExit(); armouryQuick.Dispose(); armouryQuick = null; } } catch { }
            try { if (armouryDashboard != null) { armouryDashboard.CloseForExit(); armouryDashboard.Dispose(); armouryDashboard = null; } } catch { }
            try { if (hudForm != null) { hudForm.CloseForExit(); hudForm.Dispose(); hudForm = null; } } catch { }
            try { BleTouchpadBridge.Stop(); } catch { }
            try { configDirty = false; config.Save(); } catch { }
            try
            {
                if (appliedKelvin != 6500 || config.NightLightEnabled)
                {
                    string restoreErr;
                    GammaManager.ApplyKelvin(6500, out restoreErr);
                    appliedKelvin = 6500;
                }
            }
            catch { }
            try
            {
                if (tray != null)
                {
                    tray.Visible = false;
                    tray.Dispose();
                    tray = null;
                }
            }
            catch { }
            try
            {
                if (menu != null) { menu.Dispose(); menu = null; }
            }
            catch { }
            try
            {
                if (form != null) { form.CloseForExit(); form.Dispose(); form = null; }
            }
            catch { }
            try
            {
                for (int pi = 0; pi < 2; pi++)
                {
                    for (int hi = 0; hi < 3; hi++)
                    {
                        if (trayStateIcons[pi, hi] != null)
                        {
                            trayStateIcons[pi, hi].Dispose();
                            trayStateIcons[pi, hi] = null;
                        }
                    }
                }
                trayIconStateKey = -1;
            }
            catch { }
        }

        private void StopTimers()
        {
            StopTimer(pollTimer);
            StopTimer(uiTimer);
            StopTimer(autoDrrTimer);
            StopTimer(autoBrightTimer);
            StopTimer(nightDebounceTimer);
            StopTimer(brightnessDebounceTimer);
            StopTimer(trayClickTimer);
            StopTimer(prewarmTimer);
        }

        private static void StopTimer(WinTimer t)
        {
            if (t == null) return;
            try { t.Stop(); t.Dispose(); } catch { }
        }
    }

    // =========================================================================
    // Flyout window
    // =========================================================================

    internal sealed class FlyoutForm : Form
    {
        public const int LogicalWidth = 452;
        public const int LogicalHeader = 54;
        public const int LogicalHeight = 940;
        private const int LogicalContentHeight = 1130;

        private const int WM_NCLBUTTONDOWN = 0x00A1;
        private const int HTCAPTION = 2;

        private readonly ControlCenterContext ctx;
        private Panel scroll;

        private Label lblBatt;
        private Label lblGpu;
        private Label lblDisp;
        private Label lblPogoTile;

        private Label lblPogoDot;
        private Label lblPogoStatus;
        private Label lblModePill;
        private Label lblModeExplain;
        private ToggleSwitch tgAutoBt;
        private ToggleSwitch tgKeepDesktopBt;
        private TextBox txtBtName;
        private ModernButton btnBtHandoff;
        private Label lblBtMac;
        private ToggleSwitch tgTaskbarCollapse;

        private Label lblCurrentHz;
        private ModernButton[] btnHz = new ModernButton[4];
        private ToggleSwitch tgAutoDrr;
        private ModernButton btnAcHz;
        private ModernButton btnBatHz;
        private ToggleSwitch tgNight;
        private ModernButton[] btnPreset = new ModernButton[4];
        private ModernSlider sliderKelvin;
        private Label lblKelvinVal;
        private Label lblNightStatus;

        private ModernSlider sliderBright;
        private Label lblBrightPct;
        private Label lblBrightSource;
        private Label lblAlsStatus;
        private ToggleSwitch tgAutoBright;

        private Label lblAudioStatus;
        private ToggleSwitch tgAutoSwap;
        private ModernButton[] btnEq = new ModernButton[4];

        private ModernButton btnAutoRotate;
        private ModernButton btnLock;
        private ModernButton btnMonitorOff;
        private ModernButton btnSleep;
        private ModernButton btnReboot;
        private ModernButton btnBootMenu;
        private ToolTip tips;

        private bool syncing = false;
        private bool allowClose = false;
        private bool regionReady = false;

        public DateTime LastDeactivateHideUtc = DateTime.MinValue;

        public FlyoutForm(ControlCenterContext context)
        {
            ctx = context;
            BuildUi();
        }

        private void BuildUi()
        {
            SuspendLayout();
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            KeyPreview = true;
            DoubleBuffered = true;
            BackColor = Ui.Bg;
            ForeColor = Ui.TextMain;
            Text = "\u4e00\u52a0\u5e73\u677f Pro \u63a7\u5236\u4e2d\u5fc3";
            Font = Ui.MakeFont(9f, false);
            TopMost = true;
            MaximizeBox = false;
            MinimizeBox = false;
            ShowIcon = false;

            int W = Ui.S(LogicalWidth);
            int H = Ui.S(LogicalHeight);
            ClientSize = new Size(W, H);

            // Header (form-level)
            Label lblTitle = Ui.MakeLabel("\u4e00\u52a0\u5e73\u677f Pro \u63a7\u5236\u4e2d\u5fc3", 18, 8, 320, 24, 11.5f, Ui.TextMain, true, Ui.Bg);
            Controls.Add(lblTitle);
            Label lblSub = Ui.MakeLabel("OPD2404 \u00b7 caihong \u00b7 Win11 ARM64", 18, 31, 320, 16, 7.6f, Ui.TextSub, false, Ui.Bg);
            Controls.Add(lblSub);

            ModernButton btnClose = new ModernButton("\u2715", ModernButton.ButtonKind.Subtle, Ui.Bg);
            btnClose.Location = new Point(Ui.S(408), Ui.S(12));
            btnClose.Size = new Size(Ui.S(30), Ui.S(30));
            btnClose.Font = Ui.MakeFont(9.5f, false);
            btnClose.Click += delegate { HideFlyout(); };
            Controls.Add(btnClose);

            lblTitle.MouseDown += HeaderMouseDown;
            lblSub.MouseDown += HeaderMouseDown;
            this.MouseDown += HeaderMouseDown;

            scroll = new Panel();
            scroll.BackColor = Ui.Bg;
            scroll.AutoScroll = true;
            scroll.Location = new Point(0, Ui.S(LogicalHeader));
            scroll.Size = new Size(W, H - Ui.S(LogicalHeader));
            Controls.Add(scroll);

            int x = 14;
            int cw = 424;
            int y = 10;

            // ----------------------------------------------------------------- Card 1: live telemetry
            CardPanel c1 = AddCard(scroll, x, y, cw, 134);
            c1.Controls.Add(Ui.MakeLabel("\u5b9e\u65f6\u72b6\u6001", 14, 9, 160, 20, 9.3f, Ui.TextMain, true, Ui.Card));
            Label liveHint = Ui.MakeLabel("\u6bcf\u79d2\u5237\u65b0", 290, 9, 120, 20, 7.3f, Ui.TextSub, false, Ui.Card);
            liveHint.TextAlign = ContentAlignment.MiddleRight;
            c1.Controls.Add(liveHint);
            AddTile(c1, 14, 32, 193, 44, "\u7535\u6c60", out lblBatt);
            AddTile(c1, 217, 32, 193, 44, "GPU \u00b7 Adreno 750", out lblGpu);
            AddTile(c1, 14, 80, 193, 44, "\u663e\u793a", out lblDisp);
            AddTile(c1, 217, 80, 193, 44, "\u78c1\u5438\u952e\u76d8 (Pogo)", out lblPogoTile);
            y += 134 + 8;

            // ----------------------------------------------------------------- Card 2: Pogo / mode / BT
            CardPanel c2 = AddCard(scroll, x, y, cw, 234);
            c2.Controls.Add(Ui.MakeLabel("\u5e73\u677f\u6a21\u5f0f\u4e0e\u78c1\u5438\u952e\u76d8", 14, 9, 200, 20, 9.3f, Ui.TextMain, true, Ui.Card));
            lblModePill = Ui.MakeLabel("\u2014", 190, 9, 220, 20, 7.8f, Ui.AccentSoft, true, Ui.Card);
            lblModePill.TextAlign = ContentAlignment.MiddleRight;
            c2.Controls.Add(lblModePill);

            lblPogoDot = Ui.MakeLabel("\u25cf", 14, 32, 14, 18, 8.5f, Ui.TextSub, false, Ui.Card);
            c2.Controls.Add(lblPogoDot);
            lblPogoStatus = Ui.MakeLabel("Pogo: \u8bfb\u53d6\u4e2d\u2026", 28, 32, 382, 18, 8.5f, Ui.TextMain, false, Ui.Card);
            c2.Controls.Add(lblPogoStatus);
            lblModeExplain = Ui.MakeLabel("", 14, 52, 396, 18, 7.6f, Ui.TextSub, false, Ui.Card);
            c2.Controls.Add(lblModeExplain);

            c2.Controls.Add(Ui.MakeLabel("\u62d4\u4e0b\u65f6\u81ea\u52a8\u56de\u8fde\u84dd\u7259\u952e\u76d8", 14, 76, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgAutoBt = new ToggleSwitch(Ui.Card);
            tgAutoBt.Location = new Point(Ui.S(364), Ui.S(76));
            tgAutoBt.Size = new Size(Ui.S(44), Ui.S(22));
            tgAutoBt.CheckedChanged += delegate { if (syncing) return; ctx.SetAutoReconnectBt(tgAutoBt.Checked); };
            c2.Controls.Add(tgAutoBt);

            c2.Controls.Add(Ui.MakeLabel("\u84dd\u7259\u952e\u76d8\u8fde\u63a5\u65f6\u4fdd\u6301\u684c\u9762\u6a21\u5f0f", 14, 104, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgKeepDesktopBt = new ToggleSwitch(Ui.Card);
            tgKeepDesktopBt.Location = new Point(Ui.S(364), Ui.S(104));
            tgKeepDesktopBt.Size = new Size(Ui.S(44), Ui.S(22));
            tgKeepDesktopBt.CheckedChanged += delegate { if (syncing) return; ctx.SetKeepDesktopBt(tgKeepDesktopBt.Checked); };
            c2.Controls.Add(tgKeepDesktopBt);

            Label lblBtNameCap = Ui.MakeLabel("\u84dd\u7259\u952e\u76d8\u540d\u5173\u952e\u8bcd", 14, 133, 124, 22, 7.8f, Ui.TextSub, false, Ui.Card);
            c2.Controls.Add(lblBtNameCap);
            txtBtName = new TextBox();
            txtBtName.BorderStyle = BorderStyle.FixedSingle;
            txtBtName.BackColor = Color.FromArgb(46, 46, 52);
            txtBtName.ForeColor = Ui.TextMain;
            txtBtName.Font = Ui.MakeFont(8.4f, false);
            txtBtName.Location = new Point(Ui.S(140), Ui.S(131));
            txtBtName.Size = new Size(Ui.S(270), Ui.S(24));
            txtBtName.Text = ctx.Config.BluetoothKeyboardName;
            txtBtName.Leave += delegate { CommitBtName(); };
            txtBtName.KeyDown += delegate(object s, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Enter)
                {
                    e.SuppressKeyPress = true;
                    CommitBtName();
                }
            };
            c2.Controls.Add(txtBtName);
            tips = new ToolTip();
            tips.SetToolTip(txtBtName, "\u7559\u7a7a\u5219\u81ea\u52a8\u5339\u914d OnePlus / OPPO / Smart Keyboard / Pad");

            btnBtHandoff = new ModernButton("\u84dd\u7259\u914d\u5bf9/\u91cd\u8fde\u952e\u76d8", ModernButton.ButtonKind.Accent, Ui.Card);
            btnBtHandoff.Font = Ui.MakeFont(8.3f, false);
            btnBtHandoff.Location = new Point(Ui.S(14), Ui.S(162));
            btnBtHandoff.Size = new Size(Ui.S(193), Ui.S(30));
            btnBtHandoff.Click += delegate { ctx.RequestManualBtHandoff(); };
            c2.Controls.Add(btnBtHandoff);

            lblBtMac = Ui.MakeLabel("\u4e3b\u673a MAC \u68c0\u6d4b\u4e2d\u2026", 217, 162, 193, 30, 7.2f, Ui.TextSub, false, Ui.Card);
            lblBtMac.TextAlign = ContentAlignment.MiddleRight;
            c2.Controls.Add(lblBtMac);

            c2.Controls.Add(Ui.MakeLabel("\u5e73\u677f\u6a21\u5f0f\u81ea\u52a8\u6536\u8d77\u4efb\u52a1\u680f", 14, 200, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgTaskbarCollapse = new ToggleSwitch(Ui.Card);
            tgTaskbarCollapse.Location = new Point(Ui.S(364), Ui.S(200));
            tgTaskbarCollapse.Size = new Size(Ui.S(44), Ui.S(22));
            tgTaskbarCollapse.CheckedChanged += delegate { if (syncing) return; ctx.SetAutoCollapseTaskbar(tgTaskbarCollapse.Checked); };
            c2.Controls.Add(tgTaskbarCollapse);
            y += 234 + 8;

            // ----------------------------------------------------------------- Card 3: display / night light
            CardPanel c3 = AddCard(scroll, x, y, cw, 288);
            c3.Controls.Add(Ui.MakeLabel("\u5c4f\u5e55\u4e0e\u62a4\u773c", 14, 9, 160, 20, 9.3f, Ui.TextMain, true, Ui.Card));
            lblCurrentHz = Ui.MakeLabel("\u5f53\u524d 120 Hz", 220, 9, 190, 20, 7.8f, Ui.TextSub, false, Ui.Card);
            lblCurrentHz.TextAlign = ContentAlignment.MiddleRight;
            c3.Controls.Add(lblCurrentHz);

            c3.Controls.Add(Ui.MakeLabel("\u663e\u793a\u5237\u65b0\u7387", 14, 34, 200, 16, 7.6f, Ui.TextSub, false, Ui.Card));
            for (int i = 0; i < 4; i++)
            {
                int hz = ControlCenterContext.HzValues[i];
                ModernButton b = new ModernButton(hz + " Hz", ModernButton.ButtonKind.Segment, Ui.Card);
                b.Font = Ui.MakeFont(8.5f, false);
                b.Location = new Point(Ui.S(14 + i * 101), Ui.S(52));
                b.Size = new Size(Ui.S(93), Ui.S(32));
                b.Click += delegate { ctx.ApplyManualHz(hz); };
                c3.Controls.Add(b);
                btnHz[i] = b;
            }

            c3.Controls.Add(Ui.MakeLabel("\u667a\u80fd\u5237\u65b0\u7387\uff08\u63d2\u7535 / \u7535\u6c60\u81ea\u52a8\u5207\u6362\uff09", 14, 94, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgAutoDrr = new ToggleSwitch(Ui.Card);
            tgAutoDrr.Location = new Point(Ui.S(364), Ui.S(94));
            tgAutoDrr.Size = new Size(Ui.S(44), Ui.S(22));
            tgAutoDrr.CheckedChanged += delegate { if (syncing) return; ctx.SetAutoDrr(tgAutoDrr.Checked); };
            c3.Controls.Add(tgAutoDrr);

            btnAcHz = new ModernButton("AC \u63d2\u7535: 144 Hz", ModernButton.ButtonKind.Normal, Ui.Card);
            btnAcHz.Font = Ui.MakeFont(8.3f, false);
            btnAcHz.Location = new Point(Ui.S(14), Ui.S(120));
            btnAcHz.Size = new Size(Ui.S(193), Ui.S(28));
            btnAcHz.Click += delegate { ctx.CycleAcHz(); };
            c3.Controls.Add(btnAcHz);

            btnBatHz = new ModernButton("\u7535\u6c60\u4f9b\u7535: 90 Hz", ModernButton.ButtonKind.Normal, Ui.Card);
            btnBatHz.Font = Ui.MakeFont(8.3f, false);
            btnBatHz.Location = new Point(Ui.S(217), Ui.S(120));
            btnBatHz.Size = new Size(Ui.S(193), Ui.S(28));
            btnBatHz.Click += delegate { ctx.CycleBatteryHz(); };
            c3.Controls.Add(btnBatHz);

            Panel div = new Panel();
            div.BackColor = Ui.Border;
            div.Location = new Point(Ui.S(14), Ui.S(160));
            div.Size = new Size(Ui.S(396), Math.Max(1, Ui.S(1)));
            c3.Controls.Add(div);

            c3.Controls.Add(Ui.MakeLabel("\u786c\u4ef6\u62a4\u773c\u8272\u8c03\uff08DPU10 GC LUT\uff09", 14, 168, 336, 22, 8.7f, Ui.TextMain, true, Ui.Card));
            tgNight = new ToggleSwitch(Ui.Card);
            tgNight.Location = new Point(Ui.S(364), Ui.S(168));
            tgNight.Size = new Size(Ui.S(44), Ui.S(22));
            tgNight.CheckedChanged += delegate { if (syncing) return; ctx.SetNightLightEnabled(tgNight.Checked); };
            c3.Controls.Add(tgNight);

            string[] presetText = { "6500K \u6807\u51c6", "5000K \u6696\u767d", "4000K \u62a4\u773c", "3200K \u591c\u95f4" };
            for (int i = 0; i < 4; i++)
            {
                int k = ControlCenterContext.PresetKelvin[i];
                ModernButton b = new ModernButton(presetText[i], ModernButton.ButtonKind.Segment, Ui.Card);
                b.Font = Ui.MakeFont(7.9f, false);
                b.Location = new Point(Ui.S(14 + i * 101), Ui.S(196));
                b.Size = new Size(Ui.S(93), Ui.S(28));
                b.Click += delegate { ctx.SetPresetKelvin(k); };
                c3.Controls.Add(b);
                btnPreset[i] = b;
            }

            sliderKelvin = new ModernSlider(Ui.Card);
            sliderKelvin.Minimum = 2600;
            sliderKelvin.Maximum = 6500;
            sliderKelvin.Step = 50;
            sliderKelvin.Location = new Point(Ui.S(14), Ui.S(231));
            sliderKelvin.Size = new Size(Ui.S(340), Ui.S(28));
            sliderKelvin.ValueChanged += delegate
            {
                if (syncing) return;
                int k = sliderKelvin.Value;
                lblKelvinVal.Text = k + "K";
                ctx.SetKelvinFromSlider(k);
            };
            c3.Controls.Add(sliderKelvin);

            lblKelvinVal = Ui.MakeLabel("6500K", 358, 236, 52, 20, 8.5f, Ui.TextMain, true, Ui.Card);
            lblKelvinVal.TextAlign = ContentAlignment.MiddleRight;
            c3.Controls.Add(lblKelvinVal);

            lblNightStatus = Ui.MakeLabel("\u672a\u542f\u7528\uff086500K \u6807\u51c6\uff09", 14, 262, 396, 18, 7.4f, Ui.TextSub, false, Ui.Card);
            c3.Controls.Add(lblNightStatus);
            y += 288 + 8;

            // ----------------------------------------------------------------- Card 4: brightness / ALS
            CardPanel c4 = AddCard(scroll, x, y, cw, 122);
            c4.Controls.Add(Ui.MakeLabel("\u4eae\u5ea6\u4e0e\u81ea\u52a8\u611f\u5149", 14, 9, 180, 20, 9.3f, Ui.TextMain, true, Ui.Card));
            lblBrightSource = Ui.MakeLabel("\u68c0\u6d4b\u4e2d\u2026", 190, 9, 220, 20, 7.4f, Ui.TextSub, false, Ui.Card);
            lblBrightSource.TextAlign = ContentAlignment.MiddleRight;
            c4.Controls.Add(lblBrightSource);

            c4.Controls.Add(Ui.MakeLabel("\u4eae\u5ea6", 14, 39, 40, 20, 8.3f, Ui.TextMain, false, Ui.Card));
            sliderBright = new ModernSlider(Ui.Card);
            sliderBright.Minimum = 5;
            sliderBright.Maximum = 100;
            sliderBright.Step = 1;
            sliderBright.Location = new Point(Ui.S(58), Ui.S(35));
            sliderBright.Size = new Size(Ui.S(306), Ui.S(28));
            sliderBright.ValueChanged += delegate
            {
                if (syncing) return;
                int pct = sliderBright.Value;
                lblBrightPct.Text = pct + "%";
                ctx.SetManualBrightnessFromUser(pct);
            };
            c4.Controls.Add(sliderBright);

            lblBrightPct = Ui.MakeLabel("50%", 370, 39, 40, 20, 8.3f, Ui.TextMain, true, Ui.Card);
            lblBrightPct.TextAlign = ContentAlignment.MiddleRight;
            c4.Controls.Add(lblBrightPct);

            c4.Controls.Add(Ui.MakeLabel("\u81ea\u52a8\u4eae\u5ea6\uff08ALS \u73af\u5883\u5149 \u2192 \u786c\u4ef6\u80cc\u5149\uff09", 14, 70, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgAutoBright = new ToggleSwitch(Ui.Card);
            tgAutoBright.Location = new Point(Ui.S(364), Ui.S(70));
            tgAutoBright.Size = new Size(Ui.S(44), Ui.S(22));
            tgAutoBright.CheckedChanged += delegate { if (syncing) return; ctx.SetAutoBrightnessEnabled(tgAutoBright.Checked); };
            c4.Controls.Add(tgAutoBright);

            lblAlsStatus = Ui.MakeLabel("\u73af\u5883\u5149: \u2014 \u00b7 \u81ea\u52a8\u4eae\u5ea6\u5df2\u5173\u95ed", 14, 96, 396, 18, 7.4f, Ui.TextSub, false, Ui.Card);
            c4.Controls.Add(lblAlsStatus);
            y += 122 + 8;

            // ----------------------------------------------------------------- Card 5: audio orientation / EQ
            CardPanel cAudio = AddCard(scroll, x, y, cw, 132);
            cAudio.Controls.Add(Ui.MakeLabel("\u97f3\u9891\u58f0\u9053\u4e0e\u5747\u8861\u5668", 14, 9, 200, 20, 9.3f, Ui.TextMain, true, Ui.Card));
            lblAudioStatus = Ui.MakeLabel("\u65b9\u5411 0\u00b0 \u00b7 L/R \u6b63\u5e38", 190, 9, 220, 20, 7.4f, Ui.TextSub, false, Ui.Card);
            lblAudioStatus.TextAlign = ContentAlignment.MiddleRight;
            cAudio.Controls.Add(lblAudioStatus);

            cAudio.Controls.Add(Ui.MakeLabel("\u6a2a\u5c4f 180\u00b0 \u81ea\u52a8\u7ffb\u8f6c\u5de6\u53f3\u58f0\u9053", 14, 36, 336, 22, 8.7f, Ui.TextMain, false, Ui.Card));
            tgAutoSwap = new ToggleSwitch(Ui.Card);
            tgAutoSwap.Location = new Point(Ui.S(364), Ui.S(36));
            tgAutoSwap.Size = new Size(Ui.S(44), Ui.S(22));
            tgAutoSwap.CheckedChanged += delegate { if (syncing) return; ctx.SetAutoSwapAudio(tgAutoSwap.Checked); };
            cAudio.Controls.Add(tgAutoSwap);

            cAudio.Controls.Add(Ui.MakeLabel("\u5747\u8861\u5668\u9884\u8bbe\uff08CaihongAudio EqPreset\uff09", 14, 66, 336, 16, 7.6f, Ui.TextSub, false, Ui.Card));
            string[] eqLabels = { "\u5e73\u8861", "\u4eba\u58f0", "\u5f71\u97f3", "\u591c\u95f4" };
            for (int i = 0; i < 4; i++)
            {
                int eqValue = i;
                ModernButton eqBtn = new ModernButton(eqLabels[i], ModernButton.ButtonKind.Segment, Ui.Card);
                eqBtn.Font = Ui.MakeFont(8.4f, false);
                eqBtn.Location = new Point(Ui.S(14 + i * 101), Ui.S(86));
                eqBtn.Size = new Size(Ui.S(93), Ui.S(30));
                eqBtn.Click += delegate { ctx.SetEqPreset(eqValue); };
                cAudio.Controls.Add(eqBtn);
                btnEq[i] = eqBtn;
            }
            y += 132 + 8;

            // ----------------------------------------------------------------- Card 6: quick actions
            CardPanel c5 = AddCard(scroll, x, y, cw, 158);
            c5.Controls.Add(Ui.MakeLabel("\u5feb\u6377\u64cd\u4f5c", 14, 9, 160, 20, 9.3f, Ui.TextMain, true, Ui.Card));

            btnAutoRotate = new ModernButton("\u81ea\u52a8\u65cb\u8f6c\uff1a\u5f00\u542f", ModernButton.ButtonKind.Segment, Ui.Card);
            btnAutoRotate.Font = Ui.MakeFont(8.4f, false);
            btnAutoRotate.Location = new Point(Ui.S(14), Ui.S(38));
            btnAutoRotate.Size = new Size(Ui.S(180), Ui.S(32));
            btnAutoRotate.Click += delegate { ctx.ToggleAutoRotate(); };
            c5.Controls.Add(btnAutoRotate);

            btnLock = new ModernButton("\u9501\u5c4f", ModernButton.ButtonKind.Normal, Ui.Card);
            btnLock.Font = Ui.MakeFont(8.4f, false);
            btnLock.Location = new Point(Ui.S(202), Ui.S(38));
            btnLock.Size = new Size(Ui.S(100), Ui.S(32));
            btnLock.Click += delegate { ctx.LockScreen(); };
            c5.Controls.Add(btnLock);

            btnMonitorOff = new ModernButton("\u606f\u5c4f", ModernButton.ButtonKind.Normal, Ui.Card);
            btnMonitorOff.Font = Ui.MakeFont(8.4f, false);
            btnMonitorOff.Location = new Point(Ui.S(310), Ui.S(38));
            btnMonitorOff.Size = new Size(Ui.S(100), Ui.S(32));
            btnMonitorOff.Click += delegate { ctx.MonitorOff(); };
            c5.Controls.Add(btnMonitorOff);

            btnSleep = new ModernButton("\u7761\u7720", ModernButton.ButtonKind.Normal, Ui.Card);
            btnSleep.Font = Ui.MakeFont(8.4f, false);
            btnSleep.Location = new Point(Ui.S(14), Ui.S(78));
            btnSleep.Size = new Size(Ui.S(193), Ui.S(32));
            btnSleep.Click += delegate { ctx.Sleep(); };
            c5.Controls.Add(btnSleep);

            btnReboot = new ModernButton("\u6e05\u7406\u5e76\u91cd\u542f\u2026", ModernButton.ButtonKind.Danger, Ui.Card);
            btnReboot.Font = Ui.MakeFont(8.4f, false);
            btnReboot.Location = new Point(Ui.S(217), Ui.S(78));
            btnReboot.Size = new Size(Ui.S(193), Ui.S(32));
            btnReboot.Click += delegate { ctx.ConfirmReboot(); };
            c5.Controls.Add(btnReboot);

            btnBootMenu = new ModernButton("\u91cd\u542f\u8fdb\u5f15\u5bfc (\u5b89\u5353 / macOS)\u2026", ModernButton.ButtonKind.Danger, Ui.Card);
            btnBootMenu.Font = Ui.MakeFont(8.4f, false);
            btnBootMenu.Location = new Point(Ui.S(14), Ui.S(118));
            btnBootMenu.Size = new Size(Ui.S(396), Ui.S(32));
            btnBootMenu.Click += delegate { ctx.ConfirmBootMenu(); };
            c5.Controls.Add(btnBootMenu);

            scroll.AutoScrollMinSize = new Size(0, Ui.S(LogicalContentHeight));
            ResumeLayout(false);
        }

        private CardPanel AddCard(Control parent, int x, int y, int w, int h)
        {
            CardPanel c = new CardPanel();
            c.Location = new Point(Ui.S(x), Ui.S(y));
            c.Size = new Size(Ui.S(w), Ui.S(h));
            c.BackColor = Ui.Card;
            parent.Controls.Add(c);
            return c;
        }

        private void AddTile(Control parent, int x, int y, int w, int h, string caption, out Label valueLabel)
        {
            Label cap = Ui.MakeLabel(caption, x, y, w, 14, 7.4f, Ui.TextSub, false, Ui.Card);
            parent.Controls.Add(cap);
            valueLabel = Ui.MakeLabel("\u2014", x, y + 15, w, 26, 9.6f, Ui.TextMain, true, Ui.Card);
            parent.Controls.Add(valueLabel);
        }

        // ---------------------------------------------------------------- show / hide / drag

        private void HeaderMouseDown(object sender, MouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;
            try
            {
                Native.ReleaseCapture();
                Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTCAPTION), IntPtr.Zero);
            }
            catch { }
        }

        public void ShowNearTray()
        {
            try
            {
                Rectangle wa = Screen.PrimaryScreen.WorkingArea;
                int margin = Ui.S(10);
                int w = Ui.S(LogicalWidth);
                int desired = Ui.S(LogicalHeight);
                int maxH = Math.Max(Ui.S(360), wa.Height - margin * 2);
                int h = Math.Min(desired, maxH);

                ClientSize = new Size(w, h);
                if (scroll != null)
                {
                    scroll.Location = new Point(0, Ui.S(LogicalHeader));
                    scroll.Size = new Size(w, h - Ui.S(LogicalHeader));
                    scroll.AutoScrollMinSize = new Size(0, Ui.S(LogicalContentHeight));
                    scroll.AutoScrollPosition = new Point(0, 0);
                }
                int px = wa.Right - w - margin;
                int py = wa.Bottom - h - margin;
                if (px < wa.Left + margin) px = wa.Left + margin;
                if (py < wa.Top + margin) py = wa.Top + margin;
                Location = new Point(px, py);
                ApplyRoundedRegion();
                if (!Visible) Show();
                Activate();
                BringToFront();
                RefreshAutoRotateUi();
            }
            catch (Exception ex)
            {
                AppLog.Write("ShowNearTray error: " + ex.Message);
            }
        }

        private void RefreshAutoRotateUi()
        {
            // Keeps the rotate button in sync if the registry was changed externally.
            if (btnAutoRotate == null) return;
            try
            {
                bool on = AutoRotationPref.ReadEnabled();
                btnAutoRotate.Selected = on;
                btnAutoRotate.Text = on ? "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5f00\u542f" : "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5173\u95ed";
            }
            catch { }
        }

        public void HideFlyout()
        {
            CommitBtName();
            if (Visible) Hide();
        }

        public void CloseForExit()
        {
            allowClose = true;
            try { if (Visible) Hide(); } catch { }
            try { Close(); } catch { }
        }

        private void CommitBtName()
        {
            if (txtBtName == null || ctx == null) return;
            string v = (txtBtName.Text ?? "").Trim();
            if (v != ctx.Config.BluetoothKeyboardName) ctx.SetBtKeyboardName(v);
        }

        private void ApplyRoundedRegion()
        {
            try
            {
                if (Width <= 2 || Height <= 2) return;
                using (GraphicsPath gp = Ui.RoundedPath(new RectangleF(0f, 0f, Width, Height), Ui.S(12)))
                {
                    Region old = Region;
                    Region = new Region(gp);
                    if (old != null) old.Dispose();
                }
                regionReady = true;
            }
            catch { }
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            try
            {
                int pref = 2; // DWMWCP_ROUND
                Native.DwmSetWindowAttribute(Handle, 33, ref pref, 4);
                int dark = 1; // DWMWA_USE_IMMERSIVE_DARK_MODE
                Native.DwmSetWindowAttribute(Handle, 20, ref dark, 4);
            }
            catch { }
            ApplyRoundedRegion();
        }

        protected override void OnResize(EventArgs e)
        {
            base.OnResize(e);
            if (regionReady) ApplyRoundedRegion();
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            e.Graphics.Clear(Ui.Bg);
            try
            {
                int hy = Ui.S(LogicalHeader) - 1;
                if (hy > 0)
                {
                    using (Pen p = new Pen(Color.FromArgb(38, 38, 44), Ui.SF(1f)))
                    {
                        e.Graphics.DrawLine(p, 0, hy, Width, hy);
                    }
                }
            }
            catch { }
        }

        protected override void OnDeactivate(EventArgs e)
        {
            base.OnDeactivate(e);
            if (allowClose) return;
            if (ctx != null && ctx.ModalDepth > 0) return;
            if (Visible)
            {
                LastDeactivateHideUtc = DateTime.UtcNow;
                HideFlyout();
            }
        }

        protected override void OnVisibleChanged(EventArgs e)
        {
            base.OnVisibleChanged(e);
            if (ctx == null) return;
            if (Visible)
            {
                ctx.OnFlyoutShown();
            }
            else
            {
                CommitBtName();
                ctx.OnFlyoutHidden();
            }
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (!allowClose && e.CloseReason == CloseReason.UserClosing)
            {
                e.Cancel = true;
                HideFlyout();
                return;
            }
            base.OnFormClosing(e);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.KeyCode == Keys.Escape)
            {
                e.Handled = true;
                HideFlyout();
                return;
            }
            base.OnKeyDown(e);
        }

        // ---------------------------------------------------------------- sync

        public void SyncAll()
        {
            if (ctx == null) return;
            syncing = true;
            try
            {
                AppConfig cfg = ctx.Config;
                tgAutoBt.Checked = cfg.AutoReconnectBtKeyboard;
                tgKeepDesktopBt.Checked = cfg.KeepDesktopModeWhenBtKeyboardConnected;
                tgTaskbarCollapse.Checked = cfg.AutoCollapseTaskbarInTabletMode;
                tgAutoSwap.Checked = cfg.AutoSwapAudioOn180;
                for (int i = 0; i < 4; i++) btnEq[i].Selected = (cfg.EqPreset == i);
                if (!txtBtName.Focused && txtBtName.Text != cfg.BluetoothKeyboardName)
                {
                    txtBtName.Text = cfg.BluetoothKeyboardName;
                }

                tgAutoDrr.Checked = cfg.AutoDrrEnabled;
                btnAcHz.Text = "AC \u63d2\u7535: " + cfg.AcRefreshHz + " Hz";
                btnBatHz.Text = "\u7535\u6c60\u4f9b\u7535: " + cfg.BatteryRefreshHz + " Hz";
                for (int i = 0; i < 4; i++)
                {
                    int hz = ControlCenterContext.HzValues[i];
                    btnHz[i].Selected = (ctx.CurrentHz == hz);
                    btnHz[i].Enabled = ctx.IsHzSupported(hz);
                }

                tgNight.Checked = cfg.NightLightEnabled;
                if (!sliderKelvin.Dragging) sliderKelvin.SetValueSilent(cfg.NightLightKelvin);
                lblKelvinVal.Text = cfg.NightLightKelvin + "K";
                for (int i = 0; i < 4; i++)
                {
                    btnPreset[i].Selected = cfg.NightLightEnabled && cfg.NightLightKelvin == ControlCenterContext.PresetKelvin[i];
                }

                tgAutoBright.Checked = cfg.AutoBrightnessEnabled;
                if (!sliderBright.Dragging)
                {
                    int pct = cfg.ManualBrightness;
                    if (cfg.AutoBrightnessEnabled && ctx.AutoCurrentPct > 0) pct = ctx.AutoCurrentPct;
                    sliderBright.SetValueSilent(pct);
                    lblBrightPct.Text = pct + "%";
                }
                lblBrightSource.Text = ctx.BrightnessSourceText;

                btnAutoRotate.Selected = ctx.AutoRotateOn;
                btnAutoRotate.Text = ctx.AutoRotateOn ? "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5f00\u542f" : "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5173\u95ed";
            }
            finally
            {
                syncing = false;
            }
            RefreshTelemetry();
        }

        public void RefreshTelemetry()
        {
            if (ctx == null) return;
            try
            {
                AppConfig cfg = ctx.Config;

                lblBatt.Text = ctx.BatterySummary;
                lblGpu.Text = ctx.GpuSummary;
                lblDisp.Text = ctx.DisplaySummary;
                lblPogoTile.Text = ctx.PogoTileSummary;

                lblPogoStatus.Text = ctx.PogoStatusLine;
                lblPogoDot.Text = ctx.PogoAttached ? "\u25cf" : "\u25cb";
                lblPogoDot.ForeColor = ctx.PogoAttached ? Ui.Good : Ui.TextSub;

                lblModePill.Text = ctx.ModePillText;
                lblModePill.ForeColor = ctx.ModeUsesDesktop ? Ui.Good : Ui.AccentSoft;
                lblModeExplain.Text = ctx.ModeExplainText;

                lblBtMac.Text = ctx.HostBtMacText;
                btnBtHandoff.Text = ctx.BtHandoffBusy ? "\u84dd\u7259\u8fde\u63a5\u4e2d\u2026" : "\u84dd\u7259\u914d\u5bf9/\u91cd\u8fde\u952e\u76d8";
                btnBtHandoff.Enabled = !ctx.BtHandoffBusy;
                tgTaskbarCollapse.Checked = cfg.AutoCollapseTaskbarInTabletMode;

                lblAudioStatus.Text = ctx.AudioOrientationText;
                lblAudioStatus.ForeColor = (ctx.AutoSwapAudio && ctx.DisplayOrientation == 2) ? Ui.AccentSoft : Ui.TextSub;
                tgAutoSwap.Checked = cfg.AutoSwapAudioOn180;
                for (int i = 0; i < 4; i++) btnEq[i].Selected = (cfg.EqPreset == i);

                lblCurrentHz.Text = "\u5f53\u524d " + ctx.CurrentHz + " Hz";
                for (int i = 0; i < 4; i++)
                {
                    btnHz[i].Selected = (ctx.CurrentHz == ControlCenterContext.HzValues[i]);
                    btnHz[i].Enabled = ctx.IsHzSupported(ControlCenterContext.HzValues[i]);
                }

                lblNightStatus.Text = ctx.NightStatus;
                lblNightStatus.ForeColor = (cfg.NightLightEnabled && ctx.NightLightOk) ? Ui.Good : Ui.TextSub;
                for (int i = 0; i < 4; i++)
                {
                    btnPreset[i].Selected = cfg.NightLightEnabled && cfg.NightLightKelvin == ControlCenterContext.PresetKelvin[i];
                }

                lblBrightSource.Text = ctx.BrightnessSourceText;
                if (!sliderBright.Dragging)
                {
                    int pct = cfg.ManualBrightness;
                    if (cfg.AutoBrightnessEnabled && ctx.AutoCurrentPct > 0) pct = ctx.AutoCurrentPct;
                    sliderBright.SetValueSilent(pct);
                    lblBrightPct.Text = pct + "%";
                }
                lblAlsStatus.Text = ctx.AlsStatusLine;

                btnAutoRotate.Selected = ctx.AutoRotateOn;
                btnAutoRotate.Text = ctx.AutoRotateOn ? "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5f00\u542f" : "\u81ea\u52a8\u65cb\u8f6c\uff1a\u5173\u95ed";

                tgAutoBright.Checked = cfg.AutoBrightnessEnabled;
            }
            catch (Exception ex)
            {
                AppLog.Write("RefreshTelemetry error: " + ex.Message);
            }
        }
    }

    // =========================================================================
    // Entry point
    // =========================================================================

    internal static class Program
    {
        public const string AppVersion = "3.7.6.0";
        private const string ShowEventName = @"Local\CaihongControlCenter.ShowFlyout";
        private static volatile bool s_quitSignal = false;
        private static EventWaitHandle s_showEvent = null;

        [STAThread]
        private static void Main(string[] args)
        {
            bool createdNew;
            using (Mutex mutex = new Mutex(true, @"Local\CaihongControlCenter.Singleton", out createdNew))
            {
                if (!createdNew)
                {
                    // Ask the running instance to bring up its flyout.
                    try
                    {
                        using (EventWaitHandle ev = EventWaitHandle.OpenExisting(ShowEventName))
                        {
                            ev.Set();
                        }
                    }
                    catch { }
                    return;
                }

                try
                {
                    Native.EnableHighDpi();
                    Application.EnableVisualStyles();
                    Application.SetCompatibleTextRenderingDefault(false);
                    Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
                    Ui.Init();

                    Application.ThreadException += delegate(object s, ThreadExceptionEventArgs e)
                    {
                        AppLog.Write("UI ThreadException: " + (e.Exception != null ? e.Exception.ToString() : "unknown"));
                    };
                    AppDomain.CurrentDomain.UnhandledException += delegate(object s, UnhandledExceptionEventArgs e)
                    {
                        Exception ex = e.ExceptionObject as Exception;
                        AppLog.Write("UnhandledException: " + (ex != null ? ex.ToString() : "unknown"));
                    };

                    ControlCenterContext ctx = new ControlCenterContext();

                    try
                    {
                        s_showEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ShowEventName);
                        Thread t = new Thread(delegate()
                        {
                            while (!s_quitSignal)
                            {
                                try
                                {
                                    if (!s_showEvent.WaitOne(500))
                                    {
                                        if (s_quitSignal) break;
                                        continue;
                                    }
                                    if (s_quitSignal) break;
                                    ctx.PostUi(new Action(ctx.ShowQuickCommandCenter));
                                }
                                catch { break; }
                            }
                        });
                        t.IsBackground = true;
                        t.Start();
                    }
                    catch { }

                    Application.Run(ctx);

                    s_quitSignal = true;
                    try { if (s_showEvent != null) s_showEvent.Set(); } catch { }
                }
                catch (Exception ex)
                {
                    AppLog.Write("Fatal startup error: " + ex.ToString());
                    try
                    {
                        MessageBox.Show("\u63a7\u5236\u4e2d\u5fc3\u542f\u52a8\u5931\u8d25\uff1a\n" + ex.Message, "\u4e00\u52a0\u5e73\u677f Pro \u63a7\u5236\u4e2d\u5fc3", MessageBoxButtons.OK, MessageBoxIcon.Error);
                    }
                    catch { }
                }
                finally
                {
                    try
                    {
                        if (mutex != null) mutex.ReleaseMutex();
                    }
                    catch { }
                }
            }
        }
    }
}