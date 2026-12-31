# Caihong Control Center (`tools/CaihongControlCenter`)

Zero-external-dependency Windows 11 ARM64 tray control center and background UX daemon for the
OnePlus Pad Pro (`OPD2404` / `caihong` / SM8650 / Adreno 750).

**Current version: `v3.7.5.0 SE` (Complete Removal of Legacy Left-Edge Swipe Trigger Window — 3×4 Quick Overlay & Pencil Customizer 100% Intact) — ROG Armoury Crate SE (奥创中心 SE) flagship touch-first dark UI**
with a floating 3×4 Quick Command Center overlay, a 4-page full Armoury dashboard with live GDI+
arc gauges, and a click-through 1 Hz Real-Time Monitor HUD.

---

## What's new in `v3.7.5.0 SE`

### 1. Legacy left-edge swipe bar / pill window COMPLETELY REMOVED (`不要这个横条了，去掉`)

- **Zero left-edge pill/strip window is ever created, shown, or polled.** The legacy trigger form
  class (`internal sealed class`), its per-pixel layered-window renderer, its `WM_POINTER` /
  mouse capture polling state machine, its show/hide wiring, its 650 ms trigger funnel and its
  disable-on-fullscreen guard are all deleted from `CaihongArmouryUI.cs`.
- **All wiring purged from `CaihongControlCenter.cs`**: removed the `ControlCenterContext`
  field, constructor initialization, the enabled-state property, the
  `Set…Enabled` / `Update…Trigger` methods, the `Cleanup()` disposal line, the `AppConfig`
  field + load/save lines, and the now-orphaned `user32.dll` / `gdi32.dll` layered-window,
  capture and DIB P/Invokes plus the `POINT` / `SIZE` / `BLENDFUNCTION` / `BITMAPINFOHEADER` /
  `BITMAPINFO` structs from `Native`.
- **Dashboard switch removed and card re-laid out**: the Page 3 Left-Bottom card is now
  **`热键与自动场景`** (subtitle `应用自动配置 · 游戏插电旁路 · 全局热键`) with **3 clean
  switches**:
  - `游戏插电 80% 旁路` — `togPerAppBypass` at `(172, 53)` → `ctx.SetPerAppGameAutoBypass(...)`
  - `应用自动配置 (Per-App)` — `togPerApp` at `(428, 53)` → `ctx.SetPerAppAutoProfileEnabled(...)`
  - `全局热键` — `togHotkeys` at `(172, 87)` → `ctx.SetHotkeysEnabled(...)`
  - Page 3 subtitle is now `键盘触控板 · 热键与自动化 · 三系统切换 · 诊断与配置`.
- **Backwards-compatible `config.json`**: old files that still contain the retired toggle key are
  ignored cleanly by the `Dictionary<string, object>` (`JavaScriptSerializer`) loader; the key is
  no longer written on save. No migration or manual cleanup required.
- **Dead-field cleanup**: removed the unused `RealTimeMonitorHudForm.lastCorner` field so the
  build is clean under `csc.exe` 4.0.30319.

### 2. 3×4 Quick Overlay + Pencil Customizer 100% INTACT (all entry points kept)

| Entry point | Behavior |
|---|---|
| **Tray left-click** (210 ms debounce timer) | `ToggleQuickCommandCenterFromTray()` opens the 3×4 `CommandCenterOverlayForm` |
| **Tray double-click** | `ShowArmouryDashboard()` opens the full ROG SE Dashboard |
| **Tray menu** | `快捷控制中心 SE (Ctrl+Alt+Space)` + `自定义 3×4 快捷浮层…` |
| **Global hotkeys** | `Ctrl+Alt+Space` (Quick Command Center) + `Win+Alt+C / R / B` (系统菜单 / 回 ColorOS / 切 macOS) via `ArmouryHotkeyWindow` |
| **Overlay header Pencil ✎ button** | `ArmouryGlyph.Edit` `ArmouryPillButton` (28×24 dp at x=264 dp, tooltip `自定义 3×4 磁贴`) → `ctx.ShowOverlayCustomizer()` |
| **Quick Overlay system menu** | `自定义 3×4 磁贴…` → `ArmouryOverlayCustomizerForm` |
| **Dashboard 诊断与配置** | `快捷控制浮层` pill (`btnOpenQuick`) opens the 3×4 overlay |

- `CommandCenterOverlayForm` keeps its 410×660 logical size, left-docked 32 dp safe margin,
  3×4 `ArmouryTileButton[12]` grid at `(27,66)` / 112×92 / gap 10, 16-tile `OverlayTileCatalog`,
  `ArmouryOverlayCustomizerForm` 16-tile + 4×4 palette editor, zero tile right-click /
  long-press menus, brightness + volume sliders and footer quick pills — 100% untouched.
- Overlay tile actions (`OverlayTileIds`, default slot 9 = `ebank`) are unchanged.

### 3. All v3.7.3.0 SE / v3.7.0.0 SE / v3.6.0.0 SE invariants remain 100% intact

- Dynamic taskbar tray ♥ heart badge (emerald armed / crimson bypass), `DestroyIcon` leak safety,
  `<=63` char tooltip clamp, 7 `StandardClick = false` custom controls (zero double-click toggle
  bug), twin identical ColorOS / macOS reboot buttons, Balanced-only S0ix power management,
  pure `advapi32.dll` SCM E-Bank backend (`网银办公模式`), zero legacy cleanup references,
  strict C# 5.0 / `csc.exe` 4.0.30319 compatibility.

---

## v3.7.3.0 SE — Dynamic Taskbar Tray ♥ Battery-Health-Protection Heart Badge

- **`IconFactory.Create(bool pogoAttached, int heartState)`** renders 3 cached states:
  - `HeartNormal = 0` — existing crisp ROG tablet tray icon (80% protection OFF or one-time
    `ChargeLimitBypassOnce = 1` override active).
  - `HeartArmed = 1` — `ChargeLimitEnable == 1 && !BypassOnce && ChargeLimitActive == 0`:
    emerald-green `#22E58A` (`Color.FromArgb(34, 229, 138)`) miniature Heart (♥) badge in the
    bottom-right corner with dark rim + white specular highlight.
  - `HeartBypass = 2` — `ChargeLimitActive == 1`: glowing crimson `#FF3B5C`
    (`Color.FromArgb(255, 59, 92)`) Heart (♥) badge with soft alpha-95 halo ring, dark rim and
    highlight (`80% 旁路保护生效中 ♥`).
- **Crisp bezier geometry**: `IconFactory.HeartPath(cx, cy, r)` builds a smooth 4-bezier heart
  centered at `(24.4u, 24.4u)` with `r = 6.2u`; `DrawHeartBadge` runs only for `HeartArmed` /
  `HeartBypass` (`HeartNormal` keeps the legacy ROG icon).
- **Zero GDI handle leaks**: every raw `HICON` from `Bitmap.GetHicon()` is always released via
  `Native.DestroyIcon(hIcon)` in a `finally` block after `Icon.FromHandle(hIcon)` is cloned;
  `ControlCenterContext` lazily caches all 6 combinations in `trayStateIcons[2, 3]` and disposes
  every cached `Icon` in `Cleanup()`.
- **Cached/debounced state application**: `UpdateTrayBadgeState()` computes
  `CurrentTrayHeartState()` (2 Bypass → 1 Armed → 0 Normal) and only swaps `tray.Icon` when the
  composite key `(pogoAttached ? 0 : 3) + heartState` differs from `trayIconStateKey`; icons are
  never regenerated every tick. Called from the 1 Hz `UpdateTrayMenuTelemetry()` and initial tray
  setup.
- **Tooltip ♥ status + safe `<=63` char clamp**: `BuildTrayTip()` appends ` | ♥ 80%旁路中` when
  `ChargeLimitActive == 1` or ` | ♥ 80%保护开` when armed; `NotifyIcon.Text` is clamped with
  `Utils.Truncate(BuildTrayTip(), 62)` (Windows hard limit 63 chars) and dirty-checked before
  assignment.

---

## v3.7.2.0 SE — Header Pencil Tile Editor (`ArmouryGlyph.Edit`)

- `CommandCenterOverlayForm` tiles `[0..11]` are pure 1-tap controls: all tile right-click /
  long-press customizer menus were removed; the single header pencil button replaces them.
- **Header Pencil ✎ button**: `btnEditTiles = new ArmouryPillButton()` with
  `Kind = ArmouryPillButton.PillKind.WindowBtn`, `Glyph = ArmouryGlyph.Edit`,
  `Location = new Point(Ui.S(LogicalWidth - 12 - 28 - 6 - 64 - 8 - 28), Ui.S(16))` (x = 264 dp),
  `Size = new Size(Ui.S(28), Ui.S(24))`, tooltip `自定义 3×4 磁贴`, click →
  `ctx.ShowOverlayCustomizer()`.
- Status text reserves pencil width (`statusRight = btnEditTiles.Left - ArmouryTheme.SF(8f)`), so
  the pencil (264..292 dp), `完整版` (300..364 dp) and `关闭` (370..398 dp) never overlap.
- New crisp vector pencil glyph in `ArmouryTheme.DrawGlyph` (`ArmouryGlyph.Edit`).

---

## v3.7.0.0 SE — Customizable 3×4 Quick Command Center Overlay Tiles

- `OverlayTileCatalog` defines 16 canonical tile IDs: `perf`, `hz`, `fastcharge`, `hud`, `night`,
  `eq`, `bt`, `swaplr`, `rotate`, `ebank`, `battprotect`, `system`, `taskbar`, `autobright`,
  `coloros`, `macos`; the default 12-slot layout keeps slot 9 = `ebank` so `网银办公模式` is
  immediately 1-tap visible on the 3×4 overlay.
- `OverlayTileIds` is persisted in `config.json`; `OverlayTileCatalog.NormalizeLayoutCsv` drops
  unknown IDs, removes duplicates and always yields exactly 12 unique valid IDs.
- `ControlCenterContext` helpers: `GetOverlayTileIds` / `SetOverlayTileIds` /
  `SetOverlayTileSlot` (swaps when a tile already lives in another slot, never duplicates) /
  `ResetOverlayTileIds` / `ShowOverlayCustomizer`.
- `ArmouryOverlayCustomizerForm` — borderless `#0A0B0E` ROG-red modal dialog with draggable
  titlebar, 3×4 interactive `ArmouryTileButton` preview (selected slot highlighted ROG red),
  compact 4×4 `ArmouryPillButton` palette (click assigns / swaps immediately), and
  `恢复默认` + `完成并保存` bar (persists to `config.json` and refreshes the live 3×4 overlay).
- Entry points: Quick Overlay system menu `自定义 3×4 磁贴…`, header Pencil ✎ button, tray menu
  `自定义 3×4 快捷浮层…`, and Dashboard `快捷控制浮层` pill.

---

## v3.6.0.0 SE — Native E-Bank Mode (`网银办公模式`) + Live USB U-Key Detection

- **Pure `advapi32.dll` SCM backend — `ArmouryEBankManager`** (`OpenSCManagerW` / `OpenServiceW`
  / `QueryServiceStatus` / `StartServiceW` / `ControlService` / `CloseServiceHandle`; zero
  `System.ServiceProcess` / `ServiceController` references) manages 5 x86 Chinese enterprise
  banking background services: `abcEBService`, `ICBC Daemon Service`, `OnKey Service _ICBC`,
  `HDZB_Service_PSBC`, `PSBCNetSignCNGGuardService`.
  - ON: starts every installed bank service + SmartCard `SCardSvr` / `CertPropSvc` (polls up to
    ~3 s) and auto-enables QcomPower 80% Battery Protection (`ChargeLimitEnable=1`).
  - OFF: stops only the 5 bank services (never touches `SCardSvr` / `CertPropSvc` / display /
    IFPC / any driver). Async ThreadPool worker (`SetEBankModeAsync`) never blocks UI.
- **Live USB U-Key detection** via `Win32_PnPEntity WHERE Status='OK'` in the background
  telemetry worker (~5 s cadence), cached in `LiveTelemetrySnapshot` (zero UI lag):
  TENDYRON → 天地融 U 盾, INTERPASS / FEITIAN / VID_096E → 飞天诚信 U 盾, CIDCPSBC / HDZB →
  邮储/华大 U 盾, VID_1677 → 银行 U 盾.
- Overview quick toggle #4 is `网银办公模式` (live checked = any bank service running); Page 3
  诊断与配置 shows the live 企业网银与 U 盾 line + 网银模式 toggle pill; tray menu and Quick
  Overlay system menu add `网银办公模式 (农/工/邮储)` with checked state and live status;
  `[ArmourySE]` diagnostics export adds `EBankMode=... Services=... UKey=...`.

---

## v3.5.0.0 SE — Double-Click Toggle Fix + ROG SE UI Declutter

- All 7 custom clickable controls (`ArmouryPillButton`, `ArmouryTileButton`,
  `ArmourySegmentCard`, `ArmouryModeCard`, `ArmouryQuickToggle`, `ArmouryNavButton` and the
  overlay tile button class) set
  `ControlStyles.StandardClick | ControlStyles.StandardDoubleClick = false` so base
  `OnMouseUp` never raises `OnClick` a second time — every toggle flips exactly once.
- Dashboard re-laid out on a 1060×780 dp symmetric grid: Overview = 3 mode cards + 3 unified
  telemetry hero cards (CPU / GPU / 电池与供电) + 80% 电池健康保护 & 三系统一键切换 + 2×4 quick
  toggles; Page 1 = 性能与电源; Page 2 = 显示与音效; Page 3 = 外设与系统
  (键盘触控板 / 热键与自动场景 / 三系统切换与电源 / 诊断与配置).
- `一键回 ColorOS` + `一键切 macOS` are 100% identical twin buttons on both Overview and
  Peripherals (`PillKind.Normal`, `ArmouryGlyph.System`, same size/font).

---

## v3.3.0.0 SE — Instant Opens, Real Profiles, DPI Presets & Global Hotkeys

- Instant `<50 ms` opens: cached `CommandCenterOverlayForm` / `ArmouryDashboardForm` (close →
  Hide, never disposed), async 1.5 s Dashboard pre-warm, snapshot-only `RefreshLive` (zero
  blocking IO on the UI thread); dedicated telemetry worker publishes an immutable
  `LiveTelemetrySnapshot` (1000 ms when UI/HUD visible, 3000 ms hidden).
- Real hardware 省电 / 性能 / 增强 profiles: SM8550Perf IOCTL `SET_THERMAL_PROFILE`
  (`0x80002020`) + `SET_PRIME_CAP` (`0x80002018`) + native `powrprof`
  `PowerSetActiveScheme` + Modern Standby overlay `PowerSetActiveOverlayScheme`
  (Balanced-only S0ix remains the only base power scheme for all 3 modes).
- Real-time telemetry: CPU % + X4 / A720 / A520 MHz & temp, GPU %/MHz/°C from
  `adreno750.log`, whole-system W from `QcomPower\State`.
- **DPI presets**: 175% / 200% / 225% (`HKCU\Control Panel\Desktop\LogPixels`, takes effect
  after sign-out); **global `Win+Alt+C/R/B` hotkeys** (`ArmouryHotkeyWindow`, toggled by the
  `全局热键` switch); **`Ctrl+Alt+Space`** always opens the Quick Command Center overlay.
- DPU10 hardware DSPP gamma 3500 K..7500 K + color presets (6500 K / 6800 K+contrast / 4500 K /
  3500 K), Sunset auto-warm 19:00–07:00, click-through `UltraDimOverlayForm` (0–65% extra dim).
- Per-App Auto Profile engine (`config.ini [AppAutoProfile]`: office → Silent, game →
  Turbo + 144 Hz, optional game auto 80% bypass, restores previous profile on leave).

---

## Files

| File | Purpose |
|---|---|
| `CaihongControlCenter.cs` | Tray context, config, native P/Invokes, telemetry, E-Bank SCM, heart badge icon factory, `Native`, `Program` |
| `CaihongArmouryUI.cs` | ROG Armoury Crate SE theme, 3×4 `CommandCenterOverlayForm`, `ArmouryDashboardForm`, `ArmouryOverlayCustomizerForm`, `RealTimeMonitorHudForm`, `UltraDimOverlayForm`, `ArmouryHotkeyWindow` |
| `verify_caihong_control_center.py` | Offline static verifier (C# 5.0 lexer, struct layout, DllImport whitelist, feature & invariant checks) |
| `README.md` | This document |

## Build (C# 5.0 / .NET Framework 4.x `csc.exe`)

```
C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe ^
  /noconfig /target:winexe /platform:anycpu /codepage:65001 ^
  /r:System.dll /r:System.Core.dll ^
  /r:System.Windows.Forms.dll /r:System.Drawing.dll ^
  /r:System.Management.dll /r:System.Web.Extensions.dll ^
  /out:CaihongControlCenter.exe ^
  CaihongControlCenter.cs CaihongArmouryUI.cs
```

Strict C# 5.0: zero `$""`, `?.`, `nameof`, `out var`, expression-bodied members, `=>` lambdas,
pattern matching or tuples. Zero external NuGet / WPF / WinUI dependencies; only whitelisted
system DLLs (`user32`, `gdi32`, `dwmapi`, `shcore`, `kernel32`, `powrprof`, `hid`, `setupapi`,
`bthprops.cpl`, `advapi32`).

## `config.json` (`%APPDATA%\CaihongControlCenter\config.json`)

Saved keys: `BluetoothKeyboardName`, `AutoReconnectBtKeyboard`,
`KeepDesktopModeWhenBtKeyboardConnected`, `KeepDesktopModeIfBtKeyboardConnected`,
`AutoCollapseTaskbarInTabletMode`, `AutoSwapAudioOn180`, `EqPreset`, `ShowNotifications`,
`AutoDrrEnabled`, `AcRefreshHz`, `BatteryRefreshHz`, `NightLightEnabled`, `NightLightKelvin`,
`AutoBrightnessEnabled`, `ManualBrightness`, `PerfProfile`, `MonitorHudMode`,
`MonitorHudCorner`, `MonitorHudOpacity`, `MonitorHudInsetPx`, `VolumePct`, `VolumeMuted`,
`HotkeysEnabled`, `SunsetAutoWarmEnabled`, `NightUltraDimPct`, `DpiScalePct`, `ColorPreset`,
`OverlayTileIds`.

Unknown or retired keys from older config files are ignored cleanly on load (the loader
deserializes into `Dictionary<string, object>` and only reads known keys), and are not written
back on save.

## Verification

```
python3 tools/CaihongControlCenter/verify_caihong_control_center.py
```

Expected result: **100% PASS** (`RESULT: PASS`). The verifier now asserts negatively that the
legacy left-edge swipe window class, instantiation, config toggle, context/config fields, layered
P/Invokes and structs are completely absent from both C# files, while proving the 3×4 Quick
Overlay, header Pencil ✎ customizer, tray/shortcut entry points, heart badge, 7
`StandardClick = false` controls, Balanced-only S0ix, pure `advapi32` SCM E-Bank backend and
strict C# 5.0 compatibility remain intact.
