/*
 * CaihongArmouryUI.cs
 * -----------------------------------------------------------------------------
 * 100% Authentic ASUS ROG Ally Armoury Crate SE 1.5 / 2.0 dark flagship touch UI
 * for Caihong Control Center v3.7.6.0 SE (OnePlus Pad Pro OPD2404 / caihong).
 *
 * v3.7.6.0 SE additions (live profile power/cap visibility + one-click E-Bank + safe OS switch):
 *   - New ArmouryPerfLiveStrip (36dp slim ROG strip) placed directly below the
 *     省电 / 均衡 / 性能 selector on BOTH Overview (y=112) and Page 1 性能与电源 (y=138):
 *     left side shows the active profile's CPU/GPU frequency cap summary
 *     (ArmouryPerfPolicy.CapSummary: X4 <=1.80/2.80/3.30GHz, GPU <=500/720/903MHz);
 *     right side shows the live whole-system power draw in watts from QcomPower
 *     battery/USB telemetry plus the batt/USB split (battery -8.4W · USB 0.0W).
 *   - Overview gains a prominent full-width 一键网银模式 E-Bank card at the bottom
 *     (y=600 h=96): title 一键网银模式, subtitle 农行 · 工行 · 邮储 U 盾 · Edge IE 兼容 ·
 *     管理员自检, live status line (service X/5 / U-Key / admin ✓ / Edge IE script ✓)
 *     and a big Accent pill that calls ctx.ToggleEBankMode() (busy-locked text
 *     "正在切换网银模式…" while the background toggle + OptimizeBankEBank.ps1 runs).
 *   - Overview and Page 1 bands shifted cleanly to host the strip (Overview Band 2
 *     y=156, Band 3 y=310, quick toggles y=460/530, E-Bank card y=600; Page 1 遥测
 *     card y=214 h=226, bottom cards y=456 h=206) — zero overlap inside 1060x780.
 *   - Page 3 三系统切换与电源 label now describes zero-GPT hardware SDAM2 direct
 *     reboot (no boot329/boot_b image mention); 网银模式 pill and 3x4 Quick Overlay
 *     16-tile catalog (default slot 9 = ebank, pencil edit icon intact, NO left-edge
 *     bar) remain 100% available and working.
 *   - All v3.7.5.0 SE invariants kept 100%: no left-edge trigger window, ROG SE
 *     typography, twin buttons, 7 StandardClick=false controls, strict C# 5.0.
 *
 * v3.7.5.0 SE additions (complete removal of the legacy left-edge swipe trigger window):
 *   - The legacy left-edge swipe bar/pill trigger window is COMPLETELY GONE: its
 *     form class, per-pixel layered window renderer, WM_POINTER/mouse capture
 *     polling, show/hide wiring, global config toggle and Dashboard switch have
 *     all been removed from CaihongArmouryUI.cs / CaihongControlCenter.cs — no
 *     left-edge pill/strip window is ever created, shown, or polled.
 *   - Dashboard Page 3 Left-Bottom card is now 热键与自动场景 (subtitle
 *     应用自动配置 · 游戏插电旁路 · 全局热键) with 3 clean switches:
 *     游戏插电 80% 旁路 (172,53) / 应用自动配置 (Per-App) (428,53) / 全局热键 (172,87).
 *   - 3x4 Quick Command Center overlay (CommandCenterOverlayForm) is 100% intact
 *     and reachable from tray left-click (opens Quick Overlay), tray double-click
 *     (Dashboard SE), tray menu 快捷控制中心 SE (Ctrl+Alt+Space) + 自定义 3×4 快捷浮层…,
 *     global hotkeys Ctrl+Alt+Space and Win+Alt+C/R/B, the Quick Overlay header
 *     pencil ✎ button, the Quick Overlay system menu entry and the Dashboard
 *     诊断与配置 快捷控制浮层 pill.
 *   - Header Pencil ✎ button (ArmouryGlyph.Edit) + 16-tile
 *     ArmouryOverlayCustomizerForm + zero tile right-click/long-press customizer
 *     remain 100% intact.
 *   - Removed the unused RealTimeMonitorHudForm.lastCorner field (clean csc build).
 *   - All v3.7.3.0 SE invariants remain 100% intact: dynamic taskbar tray ♥
 *     emerald/crimson heart badge, DestroyIcon leak safety, 7 StandardClick=false
 *     controls, twin ColorOS/macOS reboot buttons, Balanced-only S0ix, pure
 *     advapi32 SCM E-Bank backend, zero legacy cleanup refs, strict
 *     C# 5.0 / csc.exe 4.0.30319 clean.
 *
 * v3.7.3.0 SE additions (dynamic taskbar tray ♥ battery-health-protection heart badge):
 *   - Tray icon pipeline lives in CaihongControlCenter.cs: IconFactory.Create(bool, int)
 *     renders 3 cached states — HeartNormal = 0 (existing ROG tablet icon), HeartArmed = 1
 *     (emerald-green #22E58A miniature ♥ badge bottom-right), HeartBypass = 2 (glowing
 *     crimson #FF3B5C ♥ badge with halo + dark rim) — always releasing raw HICONs via
 *     Native.DestroyIcon; ControlCenterContext caches trayStateIcons[2,3], swaps only on
 *     trayIconStateKey change, and clamps NotifyIcon.Text to <=62 chars with
 *     "♥ 80%旁路中" / "♥ 80%保护开".
 *   - ROG Armoury SE UI code below keeps the v3.7.2.0 SE header pencil ArmouryGlyph.Edit
 *     customizer, 16-tile catalog and 7 StandardClick=false controls 100% intact.
 *
 * v3.7.2.0 SE additions (header pencil tile editor):
 *   - CommandCenterOverlayForm: all right-click / long-press menus removed from
 *     tiles[0..11] (12 tiles are pure 1-tap controls); new crisp header pencil
 *     button (ArmouryGlyph.Edit, PillKind.WindowBtn, 28x24dp, tooltip 自定义 3×4 磁贴)
 *     directly opens ctx.ShowOverlayCustomizer(); tray + system menu entries kept.
 *   - New ArmouryGlyph.Edit crisp vector pencil glyph in ArmouryTheme.DrawGlyph.
 *
 * v3.7.0.0 SE additions (ROG Ally-style customizable 3x4 Quick Command Center tiles):
 *   - QuickCommandCenterOverlay tiles[0..11] are now fully dynamic: Title, Glyph,
 *     click dispatch and RefreshLive state are driven by OverlayTileCatalog +
 *     ctx.GetOverlayTileIds()[slot] (no hardcoded switch(idx) 0..11).
 *   - 16 canonical tiles: perf, hz, fastcharge, hud, night, eq, bt, swaplr,
 *     rotate, ebank (live ctx.ToggleEBankMode / 5/5 运行 / 已休眠 / U-Key badge),
 *     battprotect, system, taskbar, autobright, coloros, macos; default layout
 *     keeps slot 9 = 'ebank' so E-Bank Mode is immediately 1-tap visible.
 *   - Right-click context menu on ANY of the 12 overlay tiles: keeps the 'hz'
 *     scenario-refresh menu and 'fastcharge' battery-care menu, and appends
 *     separator + \u81ea\u5b9a\u4e49\u6b64\u78c1\u8d34 \u25b8 (16-tile checked submenu ->
 *     ctx.SetOverlayTileSlot(slot, id) swap) + \u7f16\u8f91\u5168\u90e8 12 \u683c\u5e03\u5c40\u2026 + \u6062\u590d\u9ed8\u8ba4\u5e03\u5c40.
 *   - ArmouryOverlayCustomizerForm: borderless #0A0B0E ROG-red modal dialog with
 *     draggable titlebar, 3x4 interactive ArmouryTileButton preview (selected slot
 *     highlighted ROG red), compact 4x4 ArmouryPillButton palette (click assigns /
 *     swaps immediately), bottom \u6062\u590d\u9ed8\u8ba4 + \u5b8c\u6210\u5e76\u4fdd\u5b58 bar (persists to
 *     config.json and refreshes the live 3x4 overlay immediately).
 *   - Entry points: Quick Overlay system menu \u81ea\u5b9a\u4e49 3\u00d74 \u78c1\u8d34\u2026, overlay
 *     right-click \u7f16\u8f91\u5168\u90e8 12 \u683c\u5e03\u5c40\u2026, tray menu \u81ea\u5b9a\u4e49 3\u00d74 \u5feb\u6377\u6d6e\u5c42\u2026.
 *   - New ArmouryGlyph.Audio (headphones) vector glyph for the \u97f3\u9891 EQ tile.
 *
 * v3.6.0.0 SE additions (native E-Bank Mode + live USB U-Key detection):
 *   - Overview quick toggle #4 replaced with \u7f51\u94f6\u529e\u516c\u6a21\u5f0f (ArmouryGlyph.Shield):
 *     clicking toggles ctx.ToggleEBankMode() (starts 5 bank services + SmartCard
 *     services and auto-enables 80% battery protection; stops only the 5 bank
 *     services); Checked mirrors ctx.EBankModeActiveValue
 *   - Page 3 \u8bca\u65ad\u4e0e\u914d\u7f6e card: live single-line
 *     "\u4f01\u4e1a\u7f51\u94f6\u4e0e U \u76fe\uff1a\u670d\u52a1 X/5 \u8fd0\u884c\u4e2d \u00b7 U \u76fe\uff1a..." label + \u7f51\u94f6\u6a21\u5f0f toggle pill
 *     (no overlap: export 48..86, e-bank row 88..118, diag info 122..212,
 *     twin pills 220..256 inside the 268dp card)
 *   - Tray menu + Quick Overlay system menu add \u7f51\u94f6\u529e\u516c\u6a21\u5f0f (\u519c/\u5de5/\u90ae\u50a8)
 *     with checked state and live service / U-Key status
 *
 * v3.5.0.0 SE additions (double-click toggle fix + full ROG SE declutter & re-layout):
 *   - Fixed double-click toggle bug in ALL 6 custom clickable controls
 *     (ArmouryPillButton / ArmouryTileButton / ArmourySegmentCard / ArmouryModeCard /
 *     ArmouryQuickToggle / ArmouryNavButton): constructors now disable
 *     ControlStyles.StandardClick | StandardDoubleClick so base.OnMouseUp never
 *     fires OnClick a second time (manual OnMouseUp / OnKeyDown fires exactly once)
 *   - Dashboard Overview re-laid out on a strict 1060dp grid (28dp margins, 492dp
 *     two-column cards, 324dp three-column cards, 16dp vertical rhythm):
 *     Band 1 operating modes (y=14 h=92) / Band 2 three unified telemetry hero
 *     cards CPU / GPU / \u7535\u6c60\u4e0e\u4f9b\u7535 (y=122 h=144) / Band 3 80% battery health
 *     protection + \u4e09\u7cfb\u7edf\u4e00\u952e\u5207\u6362 twin buttons (y=282 h=114) / Band 4 2x4 quick
 *     toggles (y=412 h=160)
 *   - \u4e00\u952e\u56de ColorOS + \u4e00\u952e\u5207 macOS are now 100% identical twin buttons on BOTH
 *     Overview and Peripherals (PillKind.Normal, ArmouryGlyph.System, same size/font)
 *   - Page 2 Display & Audio: battery summary card moved to Overview, smart
 *     automation switches moved to Page 3 -> clean balanced 2x2 Display/Audio grid
 *   - Page 3 Peripherals & System: clean 2x2 grid (keyboard/touchpad, gestures &
 *     automation, triple-boot & power, diagnostics & config)
 *   - Every card subtitle is now a short human-readable Chinese phrase (zero
 *     registry paths, config.ini keys, executable names or version labels)
 *
 * v3.4.0.0 SE additions (cleanup + S0ix-safe Turbo):
 *   - Removed dead corner-guard UI/backend/config + legacy sound-fx helpers
 *   - Overlay Tile 10 + Dashboard Quick Tile 6 now live "80% 电池保护" toggles
 *     (QcomPower ChargeLimitEnable 0 <-> 1, live bypass / one-shot / off badge)
 *   - Display & Audio tab card replaced by "电池保护与快充摘要" (live QcomPower
 *     charge-limit + fast-charge summary, same card geometry, zero gap/overlap)
 *   - Turbo (增强 2) keeps S0ix-native Balanced 381b4222-... and applies Windows
 *     Modern Standby overlay power mode via powrprof PowerSetActiveOverlayScheme
 *     (省电 -> Better Battery, 性能 -> Balanced default, 增强 -> Best Performance)
 *
 * v3.3.0.0 SE additions (Mega Daily-Driver Upgrade):
 *   - Instant <50ms opens: cached CommandCenterOverlayForm / ArmouryDashboardForm
 *     (close -> Hide, never disposed), async 1.5s Dashboard pre-warm, snapshot-only
 *     RefreshLive (zero blocking IO on the UI thread)
 *   - Real hardware 静音省电 / 日常均衡 / 游戏狂暴 profiles: SM8550Perf IOCTL
 *     SET_THERMAL_PROFILE (0x80002020) + SET_PRIME_CAP (0x80002018: 1.8G / 2.8G /
 *     uncapped 3.3G) + native powrprof PowerSetActiveScheme (zero powercfg.exe)
 *   - Full real-time telemetry strip (Dashboard Overview hero 3 cards, Overlay
 *     bottom bar, HUD): CPU % · MHz · W / GPU Adreno 750 % · MHz · °C · W /
 *     整机供电 W from QcomPower PMIC
 *   - DPI presets 175/200/225% (HKCU LogPixels), Win+Alt+C/R/B global hotkeys
 *     (the original left-edge trigger strip was retired in v3.7.5.0 SE)
 *   - DPU10 hardware DSPP gamma 3500K..7500K + colour presets (6500K / 6800K+contrast /
 *     4500K / 3500K), Sunset auto-warm 19:00-07:00, click-through UltraDimOverlayForm
 *   - Per-App Auto Profile switches (office -> Silent, game -> Turbo + 144Hz +
 *     optional 80% bypass, restores previous profile on leave)
 *
 * v3.2.0.0 SE additions:
 *   - Dashboard Overview "电池健康保护 · 80% 旁路供电" card right below the
 *     battery hero card: 80% 电池保护 (旁路供电) pill + 单次关闭 (本次充至 100%)
 *     pill + subtitle + live status badge; hero card Line3 shows the badge
 *   - HUD Mini bar / Detailed card BATT row live bypass badge
 *   - Quick Overlay tile 2 right-click battery-care menu + tile 11 system
 *     menu quick toggles and ColorOS / macOS one-click reboot entries
 *   - Dashboard Peripherals Triple-Boot card: 一键重启回 ColorOS /
 *     一键重启切 macOS primary buttons + 重启进入 UEFI 固件界面 secondary
 *
 * Compiles cleanly with .NET Framework 4.x csc.exe (C# 5.0) alongside
 * CaihongControlCenter.cs - zero external NuGet / WPF / WinUI dependencies.
 *
 * Design language (ASUS ROG Ally Armoury Crate SE):
 *   - Matte dark carbon canvas #0A0B0E with subtle 45-degree tactical lines
 *   - Elevated panels #14161D / #181B24, steel borders #2B3040 / #4B546B
 *   - Inactive tiles #1B1F2A, hover #232837
 *   - Active tiles: crimson-tinted gradient #2A1118 -> #1D0D13 with bright
 *     ROG Red #E6002E / #FF1744 1.5px border + 45-degree chamfered slash corner
 *   - Strict ROG monochrome typography: ALL text/numbers crisp off-white
 *     #F2F4F8, secondary labels neutral gray #8A92A3, single ROG Red accent
 *     reserved for active borders / tab underline / slider fill / indicators
 *   - Zero-flicker rendering: BufferedPanel + OnPaintBackground no-op,
 *     DoubleBuffered on every control/form, dirty-checked 1Hz refresh
 *   - 45-degree chamfered polygon geometry everywhere (ChamferedRect / Tile)
 *
 * Modules:
 *   1. ArmouryTheme + GDI+ chamfered ROG geometry + vector glyphs + SE palette
 *   2. ArmouryPerfPolicy (SM8550Perf ThermalProfile + S0ix-safe Balanced + overlay)
 *   3. ArmourySystemMonitor (1Hz CPU/RAM telemetry via kernel32)
 *   4. BufferedPanel + custom touch-first WinForms/GDI+ ROG SE controls
 *   5. CommandCenterOverlayForm (LEFT-docked ROG Ally Command Center 3x4 tiles)
 *   6. ArmouryDashboardForm (top horizontal nav 4-tab full ROG SE console)
 *   7. RealTimeMonitorHudForm (click-through 1Hz HUD: Mini bar / Detailed card)
 *   8. ArmouryHotkeyWindow (Ctrl+Alt+Space global hotkey receiver)
 */
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;
using WinTimer = System.Windows.Forms.Timer;

namespace CaihongControlCenter
{
    // =========================================================================
    // 1. ROG ARMOURY CRATE SE THEME + CHAMFERED GEOMETRY + VECTOR GLYPHS
    // =========================================================================

    internal enum ArmouryGlyph
    {
        None,
        Gauge,
        Monitor,
        Battery,
        Keyboard,
        Speaker,
        Audio,
        Moon,
        Sun,
        Swap,
        Shield,
        Wave,
        Hud,
        Lock,
        Power,
        Chip,
        Sliders,
        Grid,
        Display,
        System,
        Export,
        External,
        Close,
        Minimize,
        VolumeMute,
        Rotate,
        Layers,
        Taskbar,
        Edit,
        Screenshot
    }

    internal static class ArmouryTheme
    {
        // --- Authentic ROG Ally Matte Dark Carbon Palette ---
        public static readonly Color Bg = Color.FromArgb(10, 11, 14);              // #0A0B0E deep stealth matte black
        public static readonly Color HeaderBg = Color.FromArgb(15, 17, 23);        // #0F1117 top navigation bar
        public static readonly Color Panel = Color.FromArgb(20, 22, 29);           // #14161D elevated panel
        public static readonly Color PanelHi = Color.FromArgb(24, 27, 36);         // #181B24 elevated panel hi
        public static readonly Color Tile = Color.FromArgb(27, 31, 42);            // #1B1F2A inactive tile
        public static readonly Color SurfaceHover = Color.FromArgb(35, 40, 55);    // #232837 hover tile
        public static readonly Color SurfacePressed = Color.FromArgb(29, 34, 47);  // pressed tile
        public static readonly Color Border = Color.FromArgb(43, 48, 64);          // #2B3040 sharp 1px steel border
        public static readonly Color BorderHi = Color.FromArgb(75, 84, 107);       // #4B546B hover highlight
        public static readonly Color ActiveTop = Color.FromArgb(42, 17, 24);       // #2A1118 active crimson top
        public static readonly Color ActiveBottom = Color.FromArgb(29, 13, 19);    // #1D0D13 active crimson bottom
        public static readonly Color Crimson = Color.FromArgb(230, 0, 46);         // #E6002E ROG Red
        public static readonly Color CrimsonBright = Color.FromArgb(255, 23, 68);  // #FF1744 bright ROG Red
        public static readonly Color CrimsonDark = Color.FromArgb(142, 8, 32);
        public static readonly Color CrimsonSoft = Color.FromArgb(255, 92, 118);   // reserved subtle ROG red
        // Unified ROG monochrome typography (single red accent only, zero rainbow text):
        public static readonly Color TextMain = Color.FromArgb(242, 244, 248);     // #F2F4F8 crisp off-white (all text + numbers)
        public static readonly Color TextSub = Color.FromArgb(138, 146, 163);      // #8A92A3 cool neutral gray (all secondary labels)

        private static readonly Dictionary<string, Font> DisplayFonts = new Dictionary<string, Font>();
        private static readonly Dictionary<string, Font> MonoFonts = new Dictionary<string, Font>();
        private static string DisplayFamily = "";
        private static string MonoFamily = "";

        public static int S(int px)
        {
            return Ui.S(px);
        }

        public static float SF(float px)
        {
            return Ui.SF(px);
        }

        public static float DpiScale(Graphics g)
        {
            float s = Ui.Scale;
            if (g != null && g.DpiX > 0f) s = g.DpiX / 96f;
            if (s < 1f) s = 1f;
            if (s > 4f) s = 4f;
            return s;
        }

        public static Color WithAlpha(Color c, int alpha)
        {
            int a = alpha < 0 ? 0 : (alpha > 255 ? 255 : alpha);
            return Color.FromArgb(a, c.R, c.G, c.B);
        }

        public static Color Blend(Color a, Color b, float t)
        {
            if (t < 0f) t = 0f;
            if (t > 1f) t = 1f;
            int r = (int)Math.Round(a.R + (b.R - a.R) * t);
            int g = (int)Math.Round(a.G + (b.G - a.G) * t);
            int bl = (int)Math.Round(a.B + (b.B - a.B) * t);
            return Color.FromArgb(255, r, g, bl);
        }

        // Clean monospace telemetry font (Consolas -> Lucida Console -> UI family)
        public static Font MakeMonoFont(float pt, bool bold)
        {
            if (MonoFamily.Length == 0)
            {
                MonoFamily = Ui.FontFamilyName;
                try
                {
                    using (InstalledFontCollection fc = new InstalledFontCollection())
                    {
                        FontFamily[] fams = fc.Families;
                        bool foundConsolas = false;
                        bool foundLucida = false;
                        for (int i = 0; i < fams.Length; i++)
                        {
                            if (string.Equals(fams[i].Name, "Consolas", StringComparison.OrdinalIgnoreCase)) foundConsolas = true;
                            if (string.Equals(fams[i].Name, "Lucida Console", StringComparison.OrdinalIgnoreCase)) foundLucida = true;
                        }
                        if (foundConsolas) MonoFamily = "Consolas";
                        else if (foundLucida) MonoFamily = "Lucida Console";
                    }
                }
                catch { MonoFamily = Ui.FontFamilyName; }
            }
            string key = pt.ToString("0.##", CultureInfo.InvariantCulture) + "|" + (bold ? "B" : "R");
            Font f;
            if (MonoFonts.TryGetValue(key, out f)) return f;
            f = new Font(MonoFamily, pt, bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Point);
            MonoFonts[key] = f;
            return f;
        }

        // Modern ROG display numeric font (Bahnschrift -> Segoe UI -> UI family)
        public static Font MakeDisplayFont(float pt, bool bold)
        {
            if (DisplayFamily.Length == 0)
            {
                DisplayFamily = Ui.FontFamilyName;
                try
                {
                    using (InstalledFontCollection fc = new InstalledFontCollection())
                    {
                        FontFamily[] fams = fc.Families;
                        bool foundBahn = false;
                        bool foundSegoe = false;
                        for (int i = 0; i < fams.Length; i++)
                        {
                            if (string.Equals(fams[i].Name, "Bahnschrift", StringComparison.OrdinalIgnoreCase)) foundBahn = true;
                            if (string.Equals(fams[i].Name, "Segoe UI", StringComparison.OrdinalIgnoreCase)) foundSegoe = true;
                        }
                        if (foundBahn) DisplayFamily = "Bahnschrift";
                        else if (foundSegoe) DisplayFamily = "Segoe UI";
                    }
                }
                catch { DisplayFamily = Ui.FontFamilyName; }
            }
            string key = pt.ToString("0.##", CultureInfo.InvariantCulture) + "|" + (bold ? "B" : "R");
            Font f;
            if (DisplayFonts.TryGetValue(key, out f)) return f;
            f = new Font(DisplayFamily, pt, bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Point);
            DisplayFonts[key] = f;
            return f;
        }

        public static void ApplyDwmFrame(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero) return;
            try
            {
                int round = 2; // DWMWCP_ROUND
                Native.DwmSetWindowAttribute(hwnd, 33, ref round, 4);
                int dark = 1;  // DWMWA_USE_IMMERSIVE_DARK_MODE
                Native.DwmSetWindowAttribute(hwnd, 20, ref dark, 4);
            }
            catch { }
        }

        // ---------------------------------------------------------------- geometry

        public static GraphicsPath RoundedRect(RectangleF r, float radius)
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

        // 45-degree angular polygon - the #1 visual signature of ASUS ROG Armoury Crate SE.
        // Each corner cut independent; zero radius, crisp cyber-bevel edges.
        public static GraphicsPath ChamferPath(RectangleF r, float tl, float tr, float br, float bl)
        {
            GraphicsPath p = new GraphicsPath();
            if (r.Width <= 0f || r.Height <= 0f) return p;
            float maxC = Math.Min(r.Width, r.Height) * 0.48f;
            if (tl > maxC) tl = maxC;
            if (tr > maxC) tr = maxC;
            if (br > maxC) br = maxC;
            if (bl > maxC) bl = maxC;
            if (tl < 0f) tl = 0f;
            if (tr < 0f) tr = 0f;
            if (br < 0f) br = 0f;
            if (bl < 0f) bl = 0f;

            List<PointF> pts = new List<PointF>(8);
            if (tl > 0.25f) pts.Add(new PointF(r.X + tl, r.Y));
            else pts.Add(new PointF(r.X, r.Y));
            if (tr > 0.25f)
            {
                pts.Add(new PointF(r.Right - tr, r.Y));
                pts.Add(new PointF(r.Right, r.Y + tr));
            }
            else
            {
                pts.Add(new PointF(r.Right, r.Y));
            }
            if (br > 0.25f)
            {
                pts.Add(new PointF(r.Right, r.Bottom - br));
                pts.Add(new PointF(r.Right - br, r.Bottom));
            }
            else
            {
                pts.Add(new PointF(r.Right, r.Bottom));
            }
            if (bl > 0.25f)
            {
                pts.Add(new PointF(r.X + bl, r.Bottom));
                pts.Add(new PointF(r.X, r.Bottom - bl));
            }
            else
            {
                pts.Add(new PointF(r.X, r.Bottom));
            }
            if (tl > 0.25f) pts.Add(new PointF(r.X, r.Y + tl));
            p.AddPolygon(pts.ToArray());
            p.CloseFigure();
            return p;
        }

        // Panels / cards: 45-degree cuts on top-left and bottom-right corners
        public static GraphicsPath ChamferedRect(RectangleF r, float cut)
        {
            return ChamferPath(r, cut, 0f, cut, 0f);
        }

        // ROG tiles: signature 45-degree cut on the top-right corner (crisp slash)
        public static GraphicsPath ChamferedTile(RectangleF r, float cut)
        {
            return ChamferPath(r, 0f, cut, 0f, 0f);
        }

        // Buttons / pills / chips: 45-degree cuts on top-left and bottom-right corners
        public static GraphicsPath ChamferedChip(RectangleF r, float cut)
        {
            return ChamferPath(r, cut, 0f, cut, 0f);
        }

        public static void FillRounded(Graphics g, RectangleF r, float radius, Color fill)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = RoundedRect(r, radius))
            using (SolidBrush b = new SolidBrush(fill))
            {
                g.FillPath(b, p);
            }
        }

        public static void StrokeRounded(Graphics g, RectangleF r, float radius, Color stroke, float width)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = RoundedRect(r, radius))
            using (Pen pen = new Pen(stroke, width))
            {
                pen.Alignment = PenAlignment.Center;
                g.DrawPath(pen, p);
            }
        }

        public static void FillChamfered(Graphics g, RectangleF r, float cut, Color fill)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = ChamferedRect(r, cut))
            using (SolidBrush b = new SolidBrush(fill))
            {
                g.FillPath(b, p);
            }
        }

        public static void StrokeChamfered(Graphics g, RectangleF r, float cut, Color stroke, float width)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = ChamferedRect(r, cut))
            using (Pen pen = new Pen(stroke, width))
            {
                pen.LineJoin = LineJoin.Miter;
                g.DrawPath(pen, p);
            }
        }

        public static void FillChamferedTile(Graphics g, RectangleF r, float cut, Color fill)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = ChamferedTile(r, cut))
            using (SolidBrush b = new SolidBrush(fill))
            {
                g.FillPath(b, p);
            }
        }

        public static void StrokeChamferedTile(Graphics g, RectangleF r, float cut, Color stroke, float width)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = ChamferedTile(r, cut))
            using (Pen pen = new Pen(stroke, width))
            {
                pen.LineJoin = LineJoin.Miter;
                g.DrawPath(pen, p);
            }
        }

        public static void FillChamferedTileGradient(Graphics g, RectangleF r, float cut, Color top, Color bottom)
        {
            if (r.Width <= 0f || r.Height <= 0f) return;
            using (GraphicsPath p = ChamferedTile(r, cut))
            using (LinearGradientBrush lb = new LinearGradientBrush(r, top, bottom, LinearGradientMode.Vertical))
            {
                g.FillPath(lb, p);
            }
        }

        // Subtle 45-degree tactical carbon micro-lines backdrop (~3% opacity)
        public static void PaintCarbonBackdrop(Graphics g, RectangleF r)
        {
            if (g == null || r.Width <= 4f || r.Height <= 4f) return;
            GraphicsState st = g.Save();
            try
            {
                g.SetClip(r);
                float step = SF(13f);
                if (step < 4f) step = 4f;
                using (Pen p = new Pen(Color.FromArgb(8, 255, 255, 255), SF(1f)))
                {
                    float x = r.X - r.Height;
                    while (x < r.Right)
                    {
                        g.DrawLine(p, x, r.Bottom, x + r.Height, r.Y);
                        x += step;
                    }
                }
            }
            finally
            {
                g.Restore(st);
            }
        }

        public static void DrawCardSurface(Graphics g, RectangleF bounds, bool hover, bool pressed, bool active, Color accent)
        {
            float cut = SF(8f);
            RectangleF r = new RectangleF(bounds.X + 0.75f, bounds.Y + 0.75f, bounds.Width - 1.5f, bounds.Height - 1.5f);
            if (r.Width <= 3f || r.Height <= 3f) return;
            using (GraphicsPath p = ChamferedTile(r, cut))
            {
                if (active)
                {
                    // Iconic ROG Ally active tile: crimson tinted gradient + glowing red slash
                    using (LinearGradientBrush lb = new LinearGradientBrush(r, ActiveTop, ActiveBottom, LinearGradientMode.Vertical))
                    {
                        g.FillPath(lb, p);
                    }
                    using (Pen glow = new Pen(WithAlpha(CrimsonBright, 46), SF(4.5f)))
                    {
                        glow.LineJoin = LineJoin.Miter;
                        g.DrawPath(glow, p);
                    }
                    using (Pen pen = new Pen(CrimsonBright, SF(1.5f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, p);
                    }
                    using (Pen slash = new Pen(CrimsonBright, SF(2.4f)))
                    {
                        slash.StartCap = LineCap.Flat;
                        slash.EndCap = LineCap.Flat;
                        g.DrawLine(slash,
                            r.Right - cut - SF(2.0f), r.Y + SF(1.5f),
                            r.Right - SF(1.5f), r.Y + cut + SF(2.0f));
                    }
                }
                else
                {
                    Color bg = pressed ? SurfacePressed : (hover ? SurfaceHover : Tile);
                    using (SolidBrush b = new SolidBrush(bg))
                    {
                        g.FillPath(b, p);
                    }
                    using (Pen pen = new Pen(hover ? BorderHi : Border, SF(1f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, p);
                    }
                }
            }
        }

        // ROG card / panel surface: 45-degree top-left & bottom-right chamfer + slash accent
        public static void DrawPanelSurface(Graphics g, RectangleF bounds, Color accent, bool showSlash)
        {
            float cut = SF(12f);
            RectangleF r = new RectangleF(bounds.X + 0.75f, bounds.Y + 0.75f, bounds.Width - 1.5f, bounds.Height - 1.5f);
            if (r.Width <= 4f || r.Height <= 4f) return;
            using (GraphicsPath p = ChamferedRect(r, cut))
            {
                using (SolidBrush b = new SolidBrush(Panel))
                {
                    g.FillPath(b, p);
                }
                using (Pen pen = new Pen(Border, SF(1f)))
                {
                    pen.LineJoin = LineJoin.Miter;
                    g.DrawPath(pen, p);
                }
            }
            if (showSlash)
            {
                PointF[] sl = new PointF[]
                {
                    new PointF(r.X + SF(14f), r.Y + 0.5f),
                    new PointF(r.X + SF(52f), r.Y + 0.5f),
                    new PointF(r.X + SF(44f), r.Y + SF(4.5f)),
                    new PointF(r.X + SF(6f), r.Y + SF(4.5f))
                };
                using (SolidBrush sb = new SolidBrush(accent))
                {
                    g.FillPolygon(sb, sl);
                }
            }
        }

        public static void DrawText(Graphics g, string text, Font font, RectangleF rect, Color color, TextFormatFlags flags)
        {
            if (text == null) text = "";
            Rectangle r = new Rectangle((int)Math.Round(rect.X), (int)Math.Round(rect.Y), (int)Math.Round(rect.Width), (int)Math.Round(rect.Height));
            if (r.Width <= 0 || r.Height <= 0) return;
            TextRenderer.DrawText(g, text, font, r, color, flags | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding);
        }

        public static Size MeasureText(string text, Font font)
        {
            if (text == null) text = "";
            return TextRenderer.MeasureText(text, font, new Size(4096, 512), TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
        }

        public static void DrawPill(Graphics g, RectangleF r, string text, Font font, Color bg, Color border, Color fg, Color dotColor)
        {
            if (r.Width <= 2f || r.Height <= 2f) return;
            float cut = SF(6f);
            using (GraphicsPath p = ChamferedChip(r, cut))
            {
                using (SolidBrush b = new SolidBrush(bg)) g.FillPath(b, p);
                using (Pen pen = new Pen(border, SF(1f))) { pen.LineJoin = LineJoin.Miter; g.DrawPath(pen, p); }
            }
            float tx = r.X + SF(10f);
            if (dotColor != Color.Empty)
            {
                float d = SF(6f);
                using (SolidBrush db = new SolidBrush(dotColor))
                {
                    g.FillEllipse(db, r.X + SF(8f), r.Y + (r.Height - d) / 2f, d, d);
                }
                tx = r.X + SF(18f);
            }
            RectangleF tr = new RectangleF(tx, r.Y, r.Right - tx - SF(8f), r.Height);
            DrawText(g, text, font, tr, fg, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }

        public static float MeasurePillWidth(string text, Font font, bool hasDot)
        {
            Size sz = MeasureText(text, font);
            return sz.Width + SF(hasDot ? 26f : 16f);
        }

        // ---------------------------------------------------------------- vector glyphs
        public static void DrawGlyph(Graphics g, RectangleF r, ArmouryGlyph glyph, Color color, float stroke)
        {
            if (glyph == ArmouryGlyph.None) return;
            float w = r.Width;
            float h = r.Height;
            if (w < 6f || h < 6f) return;
            float cx = r.X + w / 2f;
            float cy = r.Y + h / 2f;
            float m = Math.Min(w, h);
            float sw = stroke > 0.5f ? stroke : Math.Max(1.2f, m * 0.085f);

            using (Pen pen = new Pen(color, sw))
            using (SolidBrush br = new SolidBrush(color))
            {
                pen.StartCap = LineCap.Round;
                pen.EndCap = LineCap.Round;
                pen.LineJoin = LineJoin.Round;

                if (glyph == ArmouryGlyph.Gauge)
                {
                    float rad = m * 0.36f;
                    g.DrawArc(pen, cx - rad, cy - rad, rad * 2f, rad * 2f, 145f, 250f);
                    float ang = 145f + 250f * 0.68f;
                    double a = ang * Math.PI / 180.0;
                    g.DrawLine(pen, cx, cy, cx + (float)Math.Cos(a) * rad * 0.72f, cy + (float)Math.Sin(a) * rad * 0.72f);
                    float d = sw * 1.7f;
                    g.FillEllipse(br, cx - d / 2f, cy - d / 2f, d, d);
                    return;
                }
                if (glyph == ArmouryGlyph.Monitor || glyph == ArmouryGlyph.Display)
                {
                    float bw = m * 0.72f;
                    float bh = m * 0.50f;
                    RectangleF sr = new RectangleF(cx - bw / 2f, cy - bh * 0.62f, bw, bh);
                    using (GraphicsPath p = RoundedRect(sr, sw * 1.2f)) g.DrawPath(pen, p);
                    if (glyph == ArmouryGlyph.Display)
                    {
                        PointF p1 = new PointF(sr.X + bw * 0.16f, cy);
                        PointF p2 = new PointF(sr.X + bw * 0.38f, cy - bh * 0.22f);
                        PointF p3 = new PointF(sr.X + bw * 0.58f, cy + bh * 0.18f);
                        PointF p4 = new PointF(sr.X + bw * 0.84f, cy - bh * 0.12f);
                        g.DrawLines(pen, new PointF[] { p1, p2, p3, p4 });
                    }
                    g.DrawLine(pen, cx, sr.Bottom, cx, sr.Bottom + m * 0.10f);
                    g.DrawLine(pen, cx - bw * 0.20f, sr.Bottom + m * 0.10f, cx + bw * 0.20f, sr.Bottom + m * 0.10f);
                    return;
                }
                if (glyph == ArmouryGlyph.Battery)
                {
                    float bw = m * 0.66f;
                    float bh = m * 0.40f;
                    RectangleF brr = new RectangleF(cx - bw * 0.56f, cy - bh / 2f, bw, bh);
                    using (GraphicsPath p = RoundedRect(brr, sw * 1.1f)) g.DrawPath(pen, p);
                    RectangleF cap = new RectangleF(brr.Right + sw * 0.7f, cy - bh * 0.22f, sw * 1.6f, bh * 0.44f);
                    FillRounded(g, cap, sw * 0.5f, color);
                    RectangleF fill = new RectangleF(brr.X + sw * 1.6f, brr.Y + sw * 1.5f, brr.Width * 0.56f, brr.Height - sw * 3.0f);
                    FillRounded(g, fill, sw * 0.6f, WithAlpha(color, 210));
                    PointF[] bolt = new PointF[]
                    {
                        new PointF(cx + bw * 0.05f, cy - bh * 0.42f),
                        new PointF(cx - bw * 0.14f, cy + bh * 0.02f),
                        new PointF(cx + bw * 0.02f, cy + bh * 0.02f),
                        new PointF(cx - bw * 0.08f, cy + bh * 0.44f),
                        new PointF(cx + bw * 0.16f, cy - bh * 0.06f),
                        new PointF(cx + bw * 0.01f, cy - bh * 0.06f)
                    };
                    g.FillPolygon(br, bolt);
                    return;
                }
                if (glyph == ArmouryGlyph.Keyboard)
                {
                    RectangleF kr = new RectangleF(cx - m * 0.40f, cy - m * 0.27f, m * 0.80f, m * 0.54f);
                    using (GraphicsPath p = RoundedRect(kr, sw * 1.4f)) g.DrawPath(pen, p);
                    float kd = sw * 1.15f;
                    for (int row = 0; row < 2; row++)
                    {
                        float ky = kr.Y + kr.Height * (0.28f + row * 0.22f);
                        for (int col = 0; col < 4; col++)
                        {
                            float kx = kr.X + kr.Width * (0.18f + col * 0.21f);
                            g.FillEllipse(br, kx - kd / 2f, ky - kd / 2f, kd, kd);
                        }
                    }
                    g.DrawLine(pen, kr.X + kr.Width * 0.28f, kr.Bottom - kr.Height * 0.18f, kr.Right - kr.Width * 0.28f, kr.Bottom - kr.Height * 0.18f);
                    return;
                }
                if (glyph == ArmouryGlyph.Audio)
                {
                    // v3.7.0.0 SE: headphones glyph for the customizable audio EQ tile
                    float rad = m * 0.30f;
                    g.DrawArc(pen, cx - rad, cy - rad * 1.12f, rad * 2f, rad * 2.05f, 180f, 180f);
                    RectangleF lc = new RectangleF(cx - rad - sw * 0.75f, cy - rad * 0.06f, sw * 3.4f, m * 0.34f);
                    RectangleF rc = new RectangleF(cx + rad - sw * 2.65f, cy - rad * 0.06f, sw * 3.4f, m * 0.34f);
                    FillRounded(g, lc, sw * 1.3f, color);
                    FillRounded(g, rc, sw * 1.3f, color);
                    return;
                }
                if (glyph == ArmouryGlyph.Speaker || glyph == ArmouryGlyph.VolumeMute)
                {
                    PointF[] sp = new PointF[]
                    {
                        new PointF(cx - m * 0.34f, cy - m * 0.10f),
                        new PointF(cx - m * 0.18f, cy - m * 0.10f),
                        new PointF(cx + m * 0.01f, cy - m * 0.28f),
                        new PointF(cx + m * 0.01f, cy + m * 0.28f),
                        new PointF(cx - m * 0.18f, cy + m * 0.10f),
                        new PointF(cx - m * 0.34f, cy + m * 0.10f)
                    };
                    using (GraphicsPath spPath = new GraphicsPath())
                    {
                        spPath.AddPolygon(sp);
                        spPath.CloseFigure();
                        g.DrawPath(pen, spPath);
                    }
                    if (glyph == ArmouryGlyph.VolumeMute)
                    {
                        g.DrawLine(pen, cx + m * 0.12f, cy - m * 0.10f, cx + m * 0.30f, cy + m * 0.10f);
                        g.DrawLine(pen, cx + m * 0.30f, cy - m * 0.10f, cx + m * 0.12f, cy + m * 0.10f);
                    }
                    else
                    {
                        g.DrawArc(pen, cx - m * 0.04f, cy - m * 0.17f, m * 0.30f, m * 0.34f, -50f, 100f);
                        g.DrawArc(pen, cx - m * 0.06f, cy - m * 0.27f, m * 0.48f, m * 0.54f, -48f, 96f);
                    }
                    return;
                }
                if (glyph == ArmouryGlyph.Moon)
                {
                    float rad = m * 0.34f;
                    using (GraphicsPath moon = new GraphicsPath())
                    {
                        moon.AddArc(cx - rad, cy - rad, rad * 2f, rad * 2f, 35f, 290f);
                        moon.AddArc(cx - rad * 0.52f, cy - rad * 1.12f, rad * 1.85f, rad * 1.85f, 295f, -245f);
                        moon.CloseFigure();
                        g.FillPath(br, moon);
                    }
                    float sd = sw * 1.3f;
                    g.FillEllipse(br, cx + rad * 0.72f, cy - rad * 0.82f, sd, sd);
                    return;
                }
                if (glyph == ArmouryGlyph.Sun)
                {
                    float rad = m * 0.17f;
                    g.DrawEllipse(pen, cx - rad, cy - rad, rad * 2f, rad * 2f);
                    for (int i = 0; i < 8; i++)
                    {
                        double a = i * Math.PI / 4.0;
                        float r1 = m * 0.27f;
                        float r2 = m * 0.39f;
                        g.DrawLine(pen,
                            cx + (float)Math.Cos(a) * r1, cy + (float)Math.Sin(a) * r1,
                            cx + (float)Math.Cos(a) * r2, cy + (float)Math.Sin(a) * r2);
                    }
                    return;
                }
                if (glyph == ArmouryGlyph.Swap)
                {
                    float bw = m * 0.62f;
                    float bh = m * 0.42f;
                    g.DrawArc(pen, cx - bw / 2f, cy - bh * 0.72f, bw, bh, 195f, 135f);
                    g.DrawLine(pen, cx + bw * 0.28f, cy - bh * 0.28f, cx + bw * 0.44f, cy - bh * 0.12f);
                    g.DrawLine(pen, cx + bw * 0.44f, cy - bh * 0.12f, cx + bw * 0.22f, cy - bh * 0.02f);
                    g.DrawArc(pen, cx - bw / 2f, cy - bh * 0.18f, bw, bh, 15f, 135f);
                    g.DrawLine(pen, cx - bw * 0.28f, cy + bh * 0.28f, cx - bw * 0.44f, cy + bh * 0.12f);
                    g.DrawLine(pen, cx - bw * 0.44f, cy + bh * 0.12f, cx - bw * 0.22f, cy + bh * 0.02f);
                    return;
                }
                if (glyph == ArmouryGlyph.Shield)
                {
                    PointF[] poly = new PointF[]
                    {
                        new PointF(cx, cy - m * 0.38f),
                        new PointF(cx + m * 0.33f, cy - m * 0.24f),
                        new PointF(cx + m * 0.29f, cy + m * 0.12f),
                        new PointF(cx, cy + m * 0.39f),
                        new PointF(cx - m * 0.29f, cy + m * 0.12f),
                        new PointF(cx - m * 0.33f, cy - m * 0.24f)
                    };
                    g.DrawPolygon(pen, poly);
                    g.DrawLines(pen, new PointF[]
                    {
                        new PointF(cx - m * 0.12f, cy + m * 0.01f),
                        new PointF(cx - m * 0.02f, cy + m * 0.11f),
                        new PointF(cx + m * 0.15f, cy - m * 0.10f)
                    });
                    return;
                }
                if (glyph == ArmouryGlyph.Wave)
                {
                    float[] hs = new float[] { 0.34f, 0.72f, 0.95f, 0.62f, 0.42f };
                    float step = m * 0.18f;
                    float x0 = cx - step * 2f;
                    for (int i = 0; i < hs.Length; i++)
                    {
                        float bh = m * 0.72f * hs[i];
                        float bx = x0 + i * step;
                        g.DrawLine(pen, bx, cy - bh / 2f, bx, cy + bh / 2f);
                    }
                    return;
                }
                if (glyph == ArmouryGlyph.Hud)
                {
                    float bw = m * 0.74f;
                    float bh = m * 0.52f;
                    RectangleF hr = new RectangleF(cx - bw / 2f, cy - bh / 2f, bw, bh);
                    using (GraphicsPath p = RoundedRect(hr, sw * 1.3f)) g.DrawPath(pen, p);
                    RectangleF bar = new RectangleF(hr.X + bw * 0.14f, hr.Bottom - bh * 0.36f, bw * 0.46f, bh * 0.16f);
                    FillRounded(g, bar, bh * 0.08f, color);
                    float d = sw * 1.3f;
                    g.FillEllipse(br, hr.Right - bw * 0.24f, hr.Bottom - bh * 0.36f - d * 0.15f, d, d);
                    return;
                }
                if (glyph == ArmouryGlyph.Lock)
                {
                    float bw = m * 0.50f;
                    float bh = m * 0.38f;
                    RectangleF lr = new RectangleF(cx - bw / 2f, cy - bh * 0.12f, bw, bh);
                    using (GraphicsPath p = RoundedRect(lr, sw * 1.1f)) g.DrawPath(pen, p);
                    g.DrawArc(pen, cx - bw * 0.32f, cy - bh * 0.95f, bw * 0.64f, bh * 1.15f, 180f, 180f);
                    float kd = sw * 1.3f;
                    g.FillEllipse(br, cx - kd / 2f, lr.Y + lr.Height * 0.34f, kd, kd);
                    return;
                }
                if (glyph == ArmouryGlyph.Power)
                {
                    PointF[] bolt = new PointF[]
                    {
                        new PointF(cx + m * 0.06f, cy - m * 0.40f),
                        new PointF(cx - m * 0.24f, cy + m * 0.04f),
                        new PointF(cx - m * 0.02f, cy + m * 0.04f),
                        new PointF(cx - m * 0.12f, cy + m * 0.40f),
                        new PointF(cx + m * 0.24f, cy - m * 0.08f),
                        new PointF(cx + m * 0.02f, cy - m * 0.08f)
                    };
                    g.FillPolygon(br, bolt);
                    return;
                }
                if (glyph == ArmouryGlyph.Chip)
                {
                    float s = m * 0.46f;
                    RectangleF cr = new RectangleF(cx - s / 2f, cy - s / 2f, s, s);
                    using (GraphicsPath p = RoundedRect(cr, sw * 0.9f)) g.DrawPath(pen, p);
                    float inner = s * 0.42f;
                    g.DrawRectangle(pen, cx - inner / 2f, cy - inner / 2f, inner, inner);
                    for (int i = 0; i < 3; i++)
                    {
                        float off = s * (0.22f + i * 0.28f) - s / 2f;
                        g.DrawLine(pen, cx + off, cr.Y - m * 0.13f, cx + off, cr.Y);
                        g.DrawLine(pen, cx + off, cr.Bottom, cx + off, cr.Bottom + m * 0.13f);
                        g.DrawLine(pen, cr.X - m * 0.13f, cy + off, cr.X, cy + off);
                        g.DrawLine(pen, cr.Right, cy + off, cr.Right + m * 0.13f, cy + off);
                    }
                    return;
                }
                if (glyph == ArmouryGlyph.Sliders)
                {
                    float bw = m * 0.76f;
                    float[] ys = new float[] { cy - m * 0.22f, cy, cy + m * 0.22f };
                    float[] kxs = new float[] { 0.30f, 0.68f, 0.44f };
                    for (int i = 0; i < 3; i++)
                    {
                        float x1 = cx - bw / 2f;
                        float x2 = cx + bw / 2f;
                        g.DrawLine(pen, x1, ys[i], x2, ys[i]);
                        float kx = x1 + bw * kxs[i];
                        float kd = sw * 2.3f;
                        g.FillEllipse(br, kx - kd / 2f, ys[i] - kd / 2f, kd, kd);
                    }
                    return;
                }
                if (glyph == ArmouryGlyph.Grid)
                {
                    float gs = m * 0.30f;
                    float gap = m * 0.10f;
                    RectangleF q1 = new RectangleF(cx - gs - gap / 2f, cy - gs - gap / 2f, gs, gs);
                    RectangleF q2 = new RectangleF(cx + gap / 2f, cy - gs - gap / 2f, gs, gs);
                    RectangleF q3 = new RectangleF(cx - gs - gap / 2f, cy + gap / 2f, gs, gs);
                    RectangleF q4 = new RectangleF(cx + gap / 2f, cy + gap / 2f, gs, gs);
                    using (GraphicsPath p1 = RoundedRect(q1, sw * 0.8f)) g.DrawPath(pen, p1);
                    using (GraphicsPath p2 = RoundedRect(q2, sw * 0.8f)) g.DrawPath(pen, p2);
                    using (GraphicsPath p3 = RoundedRect(q3, sw * 0.8f)) g.DrawPath(pen, p3);
                    using (GraphicsPath p4 = RoundedRect(q4, sw * 0.8f)) g.DrawPath(pen, p4);
                    return;
                }
                if (glyph == ArmouryGlyph.System)
                {
                    float rad = m * 0.34f;
                    g.DrawArc(pen, cx - rad, cy - rad, rad * 2f, rad * 2f, -58f, 296f);
                    g.DrawLine(pen, cx, cy - rad * 1.12f, cx, cy - rad * 0.12f);
                    return;
                }
                if (glyph == ArmouryGlyph.Export)
                {
                    float bw = m * 0.52f;
                    float bh = m * 0.66f;
                    RectangleF er = new RectangleF(cx - bw * 0.74f, cy - bh / 2f, bw, bh);
                    using (GraphicsPath p = RoundedRect(er, sw * 1.0f)) g.DrawPath(pen, p);
                    float ax = cx + bw * 0.26f;
                    g.DrawLine(pen, cx - m * 0.04f, cy + m * 0.04f, ax, cy - m * 0.18f);
                    g.DrawLine(pen, ax, cy - m * 0.18f, ax - m * 0.15f, cy - m * 0.18f);
                    g.DrawLine(pen, ax, cy - m * 0.18f, ax, cy - m * 0.03f);
                    return;
                }
                if (glyph == ArmouryGlyph.External)
                {
                    float s = m * 0.56f;
                    g.DrawLines(pen, new PointF[]
                    {
                        new PointF(cx - s * 0.20f, cy - s * 0.48f),
                        new PointF(cx - s * 0.48f, cy - s * 0.48f),
                        new PointF(cx - s * 0.48f, cy + s * 0.48f),
                        new PointF(cx + s * 0.48f, cy + s * 0.48f),
                        new PointF(cx + s * 0.48f, cy + s * 0.20f)
                    });
                    g.DrawLine(pen, cx - s * 0.06f, cy + s * 0.06f, cx + s * 0.50f, cy - s * 0.50f);
                    g.DrawLine(pen, cx + s * 0.50f, cy - s * 0.50f, cx + s * 0.16f, cy - s * 0.50f);
                    g.DrawLine(pen, cx + s * 0.50f, cy - s * 0.50f, cx + s * 0.50f, cy - s * 0.16f);
                    return;
                }
                if (glyph == ArmouryGlyph.Close)
                {
                    float s = m * 0.28f;
                    g.DrawLine(pen, cx - s, cy - s, cx + s, cy + s);
                    g.DrawLine(pen, cx + s, cy - s, cx - s, cy + s);
                    return;
                }
                if (glyph == ArmouryGlyph.Minimize)
                {
                    float s = m * 0.28f;
                    g.DrawLine(pen, cx - s, cy, cx + s, cy);
                    return;
                }
                if (glyph == ArmouryGlyph.Rotate)
                {
                    float rad = m * 0.30f;
                    g.DrawArc(pen, cx - rad, cy - rad, rad * 2f, rad * 2f, -40f, 288f);
                    float ax = cx + rad * 0.72f;
                    float ay = cy - rad * 0.72f;
                    g.DrawLine(pen, ax - m * 0.17f, ay, ax + m * 0.03f, ay);
                    g.DrawLine(pen, ax + m * 0.03f, ay, ax + m * 0.03f, ay + m * 0.18f);
                    return;
                }
                if (glyph == ArmouryGlyph.Layers)
                {
                    float w2 = m * 0.34f;
                    float h2 = m * 0.17f;
                    g.DrawPolygon(pen, new PointF[]
                    {
                        new PointF(cx, cy - m * 0.36f),
                        new PointF(cx + w2, cy - m * 0.17f),
                        new PointF(cx, cy + m * 0.02f),
                        new PointF(cx - w2, cy - m * 0.17f)
                    });
                    g.DrawLines(pen, new PointF[]
                    {
                        new PointF(cx - w2, cy + m * 0.08f),
                        new PointF(cx, cy + m * 0.27f),
                        new PointF(cx + w2, cy + m * 0.08f)
                    });
                    g.DrawLines(pen, new PointF[]
                    {
                        new PointF(cx - w2, cy + m * 0.23f),
                        new PointF(cx, cy + m * 0.42f),
                        new PointF(cx + w2, cy + m * 0.23f)
                    });
                    return;
                }
                if (glyph == ArmouryGlyph.Taskbar)
                {
                    float bw = m * 0.78f;
                    float bh = m * 0.28f;
                    RectangleF bar = new RectangleF(cx - bw / 2f, cy - bh * 0.35f, bw, bh);
                    using (GraphicsPath p = RoundedRect(bar, sw * 1.1f)) g.DrawPath(pen, p);
                    float d = sw * 1.2f;
                    g.FillEllipse(br, bar.X + bar.Width * 0.18f - d / 2f, bar.Y + bar.Height * 0.5f - d / 2f, d, d);
                    g.FillEllipse(br, bar.X + bar.Width * 0.42f - d / 2f, bar.Y + bar.Height * 0.5f - d / 2f, d, d);
                    g.FillEllipse(br, bar.X + bar.Width * 0.66f - d / 2f, bar.Y + bar.Height * 0.5f - d / 2f, d, d);
                    g.DrawLines(pen, new PointF[]
                    {
                        new PointF(cx - m * 0.11f, cy - m * 0.25f),
                        new PointF(cx, cy - m * 0.37f),
                        new PointF(cx + m * 0.11f, cy - m * 0.25f)
                    });
                    return;
                }
                if (glyph == ArmouryGlyph.Edit)
                {
                    // v3.7.2.0 SE: crisp diagonal pencil (body + pointed tip + eraser collar)
                    PointF p1 = new PointF(cx + m * 0.33f, cy - m * 0.15f);
                    PointF p2 = new PointF(cx + m * 0.15f, cy - m * 0.33f);
                    PointF p3 = new PointF(cx - m * 0.33f, cy + m * 0.15f);
                    PointF tip = new PointF(cx - m * 0.46f, cy + m * 0.46f);
                    PointF p4 = new PointF(cx - m * 0.15f, cy + m * 0.33f);
                    g.DrawPolygon(pen, new PointF[] { p1, p2, p3, tip, p4 });
                    g.DrawLine(pen, cx + m * 0.26f, cy - m * 0.08f, cx + m * 0.08f, cy - m * 0.26f);
                    return;
                }
                if (glyph == ArmouryGlyph.Screenshot)
                {
                    // Crisp 4-corner capture viewfinder + center lens dot
                    float vr = m * 0.38f;
                    float leg = m * 0.18f;
                    // Top-left corner
                    g.DrawLines(pen, new PointF[] { new PointF(cx - vr, cy - vr + leg), new PointF(cx - vr, cy - vr), new PointF(cx - vr + leg, cy - vr) });
                    // Top-right corner
                    g.DrawLines(pen, new PointF[] { new PointF(cx + vr - leg, cy - vr), new PointF(cx + vr, cy - vr), new PointF(cx + vr, cy - vr + leg) });
                    // Bottom-left corner
                    g.DrawLines(pen, new PointF[] { new PointF(cx - vr, cy + vr - leg), new PointF(cx - vr, cy + vr), new PointF(cx - vr + leg, cy + vr) });
                    // Bottom-right corner
                    g.DrawLines(pen, new PointF[] { new PointF(cx + vr - leg, cy + vr), new PointF(cx + vr, cy + vr), new PointF(cx + vr, cy + vr - leg) });
                    // Center shutter circle
                    float cr = m * 0.13f;
                    g.DrawEllipse(pen, cx - cr, cy - cr, cr * 2f, cr * 2f);
                    return;
                }
            }
        }
    }

    // =========================================================================
    // 2. ROG SE BACKEND POLICY HELPERS (SM8550Perf / Monitor)
    // =========================================================================

    internal static class ArmouryPerfPolicy
    {
        private const string KeyPath = @"SYSTEM\CurrentControlSet\Services\SM8550Perf\Parameters";
        private const string ValueName = "ThermalProfile";
        public const int ProfilePowerSave = 0;
        public const int ProfileBalanced = 1;
        public const int ProfilePerformance = 2;

        // v3.3.0.0 SE: real hardware prime caps (SM8550Perf IOCTL_PERF_SET_PRIME_CAP)
        public const uint PrimeCapSilentKhz = 1800000u;   // X4 <= 1.80 GHz
        public const uint PrimeCapDailyKhz = 2800000u;    // X4 <= 2.80 GHz
        public const uint PrimeCapTurboKhz = 0u;          // uncapped (3.30 GHz)

        // v3.4.0.0 SE: ALL 3 modes stay on S0ix-native Balanced (381b4222-...).
        // Legacy High Performance scheme breaks Modern Standby and can hang Win11 Settings.
        private const string BalancedPlanGuid = "381b4222-f694-41f0-9685-ff5bb260df2e";

        // Windows 11 Modern Standby overlay power mode GUIDs (PowerSetActiveOverlayScheme)
        private const string OverlayPowerSaverGuid = "961cc777-2547-4f9d-8174-7d86181b8a7a"; // Better Battery
        private const string OverlayBalancedGuid = "00000000-0000-0000-0000-000000000000";   // Balanced default
        private const string OverlayBestPerfGuid = "ded574b5-45a0-4f42-8737-46345c09c238";   // Best Performance

        public static uint PrimeCapKhz(int profile)
        {
            if (profile == ProfilePowerSave) return PrimeCapSilentKhz;
            if (profile == ProfilePerformance) return PrimeCapTurboKhz;
            return PrimeCapDailyKhz;
        }

        public static int ReadProfile(int fallback)
        {
            fallback = Utils.ClampInt(fallback, 0, 2);
            try
            {
                using (RegistryKey k = Registry.LocalMachine.OpenSubKey(KeyPath, false))
                {
                    if (k == null) return fallback;
                    object v = k.GetValue(ValueName);
                    if (v == null) return fallback;
                    return Utils.ClampInt(Utils.RegToInt(v, fallback), 0, 2);
                }
            }
            catch { return fallback; }
        }

        public static bool WriteProfile(int profile, out string error)
        {
            error = null;
            profile = Utils.ClampInt(profile, 0, 2);
            try
            {
                using (RegistryKey k = Registry.LocalMachine.CreateSubKey(KeyPath))
                {
                    if (k == null)
                    {
                        error = "cannot open SM8550Perf Parameters key";
                        return false;
                    }
                    k.SetValue(ValueName, profile, RegistryValueKind.DWord);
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

        // v3.3.0.0 SE: push the profile to the SM8550Perf driver via DeviceIoControl.
        // SET_THERMAL_PROFILE also notifies Adreno750 through \Callback\WinShengThermalProfile.
        public static bool ApplyHardwareProfile(int profile, out string error)
        {
            error = null;
            profile = Utils.ClampInt(profile, 0, 2);
            string err1;
            string err2;
            bool ok1 = Sm8550PerfDevice.SetThermalProfile(profile, out err1);
            bool ok2 = Sm8550PerfDevice.SetPrimeCapKhz(PrimeCapKhz(profile), out err2);
            if (ok1 && ok2) return true;
            if (!ok1) error = err1;
            else error = err2;
            return false;
        }

        // v3.4.0.0 SE: keep EVERY profile on S0ix-native Balanced (no High Perf scheme flip).
        public static string PowerSchemeGuid(int profile)
        {
            return BalancedPlanGuid;
        }

        // v3.4.0.0 SE: Windows 11 Modern Standby overlay power mode (S0ix-safe, no scheme switch).
        //   省电(0) -> Better Battery {961cc777-...}
        //   性能(1) -> Balanced default {00000000-...}
        //   增强(2) -> Best Performance {ded574b5-...}
        public static string OverlaySchemeGuid(int profile)
        {
            if (profile == ProfilePowerSave) return OverlayPowerSaverGuid;
            if (profile == ProfilePerformance) return OverlayBestPerfGuid;
            return OverlayBalancedGuid;
        }

        public static string OverlayLabel(int profile)
        {
            if (profile == ProfilePowerSave) return "BetterBattery";
            if (profile == ProfilePerformance) return "BestPerformance";
            return "Balanced";
        }

        public static bool ApplyWindowsPowerPlan(int profile)
        {
            try
            {
                Guid g = new Guid(PowerSchemeGuid(profile));
                uint rc = Native.PowerSetActiveScheme(IntPtr.Zero, ref g);
                // Overlay API may be unavailable on older builds: ignore non-zero rc gracefully,
                // keeping Balanced + SM8550Perf IOCTLs active.
                try
                {
                    Guid ov = new Guid(OverlaySchemeGuid(profile));
                    uint orc = Native.PowerSetActiveOverlayScheme(ref ov);
                    if (orc != 0u) AppLog.Write("PowerSetActiveOverlayScheme(" + OverlayLabel(profile) + ") rc=" + orc + " (ignored; Balanced active)");
                }
                catch { }
                return rc == 0u;
            }
            catch { return false; }
        }

        public static string ShortLabel(int profile)
        {
            if (profile == ProfilePowerSave) return "\u7701\u7535";
            if (profile == ProfilePerformance) return "\u589e\u5f3a";
            return "\u6027\u80fd";
        }

        public static string CardTitle(int profile)
        {
            if (profile == ProfilePowerSave) return "\u9759\u97f3\u7701\u7535";
            if (profile == ProfilePerformance) return "\u6e38\u620f\u72c2\u66b4";
            return "\u65e5\u5e38\u5747\u8861";
        }

        // Real hardware spec subtitle shown on each mode pill / segmented card
        public static string ModeSubtitle(int profile)
        {
            if (profile == ProfilePowerSave) return "X4 \u22641.8G \u00b7 \u7eed\u822a\u4f18\u5148";
            if (profile == ProfilePerformance) return "X4 3.3G \u00b7 \u6ee1\u8840\u6027\u80fd";
            return "X4 \u22642.8G \u00b7 \u65e5\u5e38\u5747\u8861";
        }

        public static string Description(int profile)
        {
            if (profile == ProfilePowerSave) return "ThermalProfile=0 \u00b7 Prime\u22641.80GHz \u00b7 Balanced \u00b7 \u6700\u4f73\u80fd\u6548\u53e0\u52a0";
            if (profile == ProfilePerformance) return "ThermalProfile=2 \u00b7 Prime \u65e0\u9650(3.30GHz) \u00b7 Balanced \u00b7 \u6700\u4f73\u6027\u80fd\u53e0\u52a0 \u00b7 GPU 903MHz";
            return "ThermalProfile=1 \u00b7 Prime\u22642.80GHz \u00b7 Balanced \u00b7 \u9ed8\u8ba4\u53e0\u52a0";
        }

        public static string ShortDescription(int profile)
        {
            if (profile == ProfilePowerSave) return "X4 \u22641.8G \u00b7 \u4f4e\u6e29\u9759\u97f3";
            if (profile == ProfilePerformance) return "X4 3.3G\u6ee1\u8840 \u00b7 GPU 903MHz";
            return "X4 \u22642.8G \u00b7 \u65e5\u7528\u5747\u8861";
        }

        public static string Tag(int profile)
        {
            if (profile == ProfilePowerSave) return "0 \u00b7 ECO";
            if (profile == ProfilePerformance) return "2 \u00b7 MAX";
            return "1 \u00b7 BAL";
        }

        // v3.7.6.0 SE: Adreno 750 OPP ceiling per SM8550Perf thermal profile
        // (hw.c AdrenoThermalTable: 0 -> 500MHz / 1 -> 720MHz / 2 -> 903MHz).
        public static int GpuCapMhz(int profile)
        {
            if (profile == ProfilePowerSave) return 500;
            if (profile == ProfilePerformance) return 903;
            return 720;
        }

        // v3.7.6.0 SE: active profile CPU/GPU frequency cap summary shown live
        // right beside the 省电 / 均衡 / 性能 selector.
        public static string CapSummary(int profile)
        {
            if (profile == ProfilePowerSave) return "CPU X4 \u22641.80GHz \u00b7 GPU \u2264500MHz";
            if (profile == ProfilePerformance) return "CPU X4 \u22643.30GHz \u00b7 GPU \u2264903MHz";
            return "CPU X4 \u22642.80GHz \u00b7 GPU \u2264720MHz";
        }
    }

    // =========================================================================
    // v3.3.0.0 SE: SM8550Perf driver IOCTL client
    //   IOCTL_PERF_GET_STATUS        = 0x80002000 -> PERF_STATUS_OUT (68 bytes)
    //   IOCTL_PERF_SET_PRIME_CAP     = 0x80002018 (in: ULONG cap_khz)
    //   IOCTL_PERF_GET_PRIME_CAP     = 0x8000201C (out: ULONG cap_khz)
    //   IOCTL_PERF_SET_THERMAL_PROFILE = 0x80002020 (in: ULONG 0..2)
    //   IOCTL_PERF_GET_THERMAL_PROFILE = 0x80002024 (out: ULONG 0..2)
    // =========================================================================
    internal sealed class Sm8550PerfStatus
    {
        public bool Valid = false;
        public int MaxTempMc = 0;
        public int ThermalZone = 0;
        public uint X4Khz = 0u;
        public uint A720HKhz = 0u;
        public uint A720LKhz = 0u;
        public uint A520Khz = 0u;
        public uint L3Khz = 0u;
    }

    internal static class Sm8550PerfDevice
    {
        public const uint IOCTL_PERF_GET_STATUS = 0x80002000u;
        public const uint IOCTL_PERF_SET_PRIME_CAP = 0x80002018u;
        public const uint IOCTL_PERF_GET_PRIME_CAP = 0x8000201Cu;
        public const uint IOCTL_PERF_SET_THERMAL_PROFILE = 0x80002020u;
        public const uint IOCTL_PERF_GET_THERMAL_PROFILE = 0x80002024u;
        // PERF_STATUS_OUT: LONG max_temp_mc, ULONG thermal_zone, ULONG lut_count[5],
        //                  ULONG current_level[5], ULONG current_freq_khz[5]
        public const int PERF_STATUS_OUT_SIZE = 68;
        private const string DevicePath = @"\\.\SM8550Perf";

        private static IntPtr OpenDevice()
        {
            try
            {
                return Native.CreateFileW(DevicePath, Native.GENERIC_READ | Native.GENERIC_WRITE, Native.FILE_SHARE_READ_WRITE, IntPtr.Zero, Native.OPEN_EXISTING, 0u, IntPtr.Zero);
            }
            catch { return new IntPtr(-1); }
        }

        private static bool Ioctl(uint code, byte[] inBuf, int inLen, byte[] outBuf, int outLen, out int lastError)
        {
            lastError = 0;
            IntPtr h = OpenDevice();
            if (h == new IntPtr(-1) || h == IntPtr.Zero)
            {
                try { lastError = Marshal.GetLastWin32Error(); } catch { }
                return false;
            }
            try
            {
                uint returned;
                bool ok = Native.DeviceIoControlRaw(h, code, inBuf, inLen, outBuf, outLen, out returned, IntPtr.Zero);
                if (!ok) { try { lastError = Marshal.GetLastWin32Error(); } catch { } }
                return ok;
            }
            catch { return false; }
            finally { try { Native.CloseHandle(h); } catch { } }
        }

        public static bool SetThermalProfile(int profile, out string error)
        {
            error = null;
            byte[] inBuf = BitConverter.GetBytes((uint)Utils.ClampInt(profile, 0, 2));
            int lastErr;
            bool ok = Ioctl(IOCTL_PERF_SET_THERMAL_PROFILE, inBuf, 4, null, 0, out lastErr);
            if (!ok) error = "SM8550Perf SET_THERMAL_PROFILE failed (" + lastErr + ")";
            return ok;
        }

        public static bool SetPrimeCapKhz(uint capKhz, out string error)
        {
            error = null;
            byte[] inBuf = BitConverter.GetBytes(capKhz);
            int lastErr;
            bool ok = Ioctl(IOCTL_PERF_SET_PRIME_CAP, inBuf, 4, null, 0, out lastErr);
            if (!ok) error = "SM8550Perf SET_PRIME_CAP failed (" + lastErr + ")";
            return ok;
        }

        public static bool GetThermalProfile(out int profile)
        {
            profile = -1;
            byte[] outBuf = new byte[4];
            int lastErr;
            if (!Ioctl(IOCTL_PERF_GET_THERMAL_PROFILE, null, 0, outBuf, 4, out lastErr)) return false;
            profile = (int)BitConverter.ToUInt32(outBuf, 0);
            return true;
        }

        public static bool GetPrimeCapKhz(out uint capKhz)
        {
            capKhz = 0u;
            byte[] outBuf = new byte[4];
            int lastErr;
            if (!Ioctl(IOCTL_PERF_GET_PRIME_CAP, null, 0, outBuf, 4, out lastErr)) return false;
            capKhz = BitConverter.ToUInt32(outBuf, 0);
            return true;
        }

        // Authoritative PERF_STATUS_OUT parser:
        //   off 0  : LONG  max_temp_mc (milli-degC)
        //   off 4  : ULONG thermal_zone
        //   off 8  : ULONG lut_count[5]
        //   off 28 : ULONG current_level[5]
        //   off 48 : ULONG current_freq_khz[5]  D0=L3, D1=A520, D2=A720-L, D3=X4, D4=A720-H
        public static Sm8550PerfStatus GetStatus()
        {
            Sm8550PerfStatus st = new Sm8550PerfStatus();
            byte[] outBuf = new byte[PERF_STATUS_OUT_SIZE];
            int lastErr;
            if (!Ioctl(IOCTL_PERF_GET_STATUS, null, 0, outBuf, PERF_STATUS_OUT_SIZE, out lastErr)) return st;
            st.MaxTempMc = BitConverter.ToInt32(outBuf, 0);
            st.ThermalZone = (int)BitConverter.ToUInt32(outBuf, 4);
            st.L3Khz = BitConverter.ToUInt32(outBuf, 48);
            st.A520Khz = BitConverter.ToUInt32(outBuf, 48 + 4);
            st.A720LKhz = BitConverter.ToUInt32(outBuf, 48 + 8);
            st.X4Khz = BitConverter.ToUInt32(outBuf, 48 + 12);
            st.A720HKhz = BitConverter.ToUInt32(outBuf, 48 + 16);
            st.Valid = true;
            return st;
        }
    }

    internal static class ArmourySystemMonitor
    {
        private static ulong s_prevIdle;
        private static ulong s_prevKernel;
        private static ulong s_prevUser;
        private static bool s_hasPrev;

        private static ulong FileTimeToU64(FILETIME ft)
        {
            return ((ulong)ft.dwHighDateTime << 32) | (ulong)ft.dwLowDateTime;
        }

        public static int ReadCpuPercent()
        {
            try
            {
                FILETIME idleFt;
                FILETIME kernelFt;
                FILETIME userFt;
                if (!Native.GetSystemTimes(out idleFt, out kernelFt, out userFt)) return -1;
                ulong idle = FileTimeToU64(idleFt);
                ulong kernel = FileTimeToU64(kernelFt);
                ulong user = FileTimeToU64(userFt);
                if (!s_hasPrev)
                {
                    s_prevIdle = idle;
                    s_prevKernel = kernel;
                    s_prevUser = user;
                    s_hasPrev = true;
                    return -1;
                }
                ulong di = idle >= s_prevIdle ? (idle - s_prevIdle) : 0ul;
                ulong dk = kernel >= s_prevKernel ? (kernel - s_prevKernel) : 0ul;
                ulong du = user >= s_prevUser ? (user - s_prevUser) : 0ul;
                s_prevIdle = idle;
                s_prevKernel = kernel;
                s_prevUser = user;
                ulong total = dk + du;
                if (total == 0ul || di > total) return 0;
                double busy = (double)(total - di) * 100.0 / (double)total;
                return Utils.ClampInt((int)Math.Round(busy), 0, 100);
            }
            catch { return -1; }
        }

        public static int ReadRamPercent()
        {
            try
            {
                MEMORYSTATUSEX ms = new MEMORYSTATUSEX();
                ms.dwLength = (uint)Marshal.SizeOf(typeof(MEMORYSTATUSEX));
                if (!Native.GlobalMemoryStatusEx(ref ms)) return -1;
                return Utils.ClampInt((int)ms.dwMemoryLoad, 0, 100);
            }
            catch { return -1; }
        }
    }

    internal sealed class ArmouryHudSnapshot
    {
        public int Mode = 0;
        public int Corner = 0;
        public int OpacityPct = 90;
        public int InsetPx = 36;
        public bool GpuValid = false;
        public bool GpuHasFreq = false;
        public bool GpuHasTemp = false;
        public int GpuMhz = 0;
        public int GpuTempC = 0;
        public int CpuPct = -1;
        public int RamPct = -1;
        // v3.3.0.0 SE: full real-time hardware telemetry (CPU %/MHz/W, GPU %/MHz/W, system W)
        public int GpuPct = -1;
        public double GpuPowerW = 0.0;
        public int CpuMhz = 0;
        public int CpuTempC = -1;
        public double CpuPowerW = 0.0;
        public double SystemPowerW = 0.0;
        public bool SystemPowerValid = false;
        public int CurW = 0;
        public int CurH = 0;
        public int CurHz = 60;
        public int BattPct = -1;
        public bool BattAc = false;
        public bool BattWmiOk = false;
        public double BattChargeW = 0.0;
        public double BattDischargeW = 0.0;
        public bool QcomOk = false;
        public uint UsbMv = 0u;
        public uint UsbMa = 0u;
        public uint UsbMw = 0u;
        public uint FcMode = 0u;
        public uint PowerMaxW = 0u;
        public bool Sc8547 = false;
        public int BattTempDeciC = 0;
        public bool PogoAttached = false;
        public int PogoBatt = -1;
        public bool BleBridging = false;
        public int BleFrames = 0;
        // v3.2.0.0 SE: 80% battery health protection / bypass live badge
        public bool ChargeLimitEnable = false;
        public bool ChargeLimitActive = false;
        public bool ChargeLimitBypassOnce = false;
        public uint ChargeLimitPct = 80u;
    }

    // =========================================================================
    // 3. HOTKEY MESSAGE WINDOW
    //    Ctrl+Alt+Space  : toggle Command Center SE (legacy)
    //    Win+Alt+C       : toggle Command Center SE       (v3.3.0.0 SE)
    //    Win+Alt+R       : toggle Auto-Rotation lock      (v3.3.0.0 SE)
    //    Win+Alt+B       : toggle 80% Battery Bypass      (v3.3.0.0 SE)
    // =========================================================================

    internal sealed class ArmouryHotkeyWindow : NativeWindow
    {
        public const int WM_HOTKEY = 0x0312;
        public const int HotkeyIdQuick = 0x5345;
        public const int HotkeyIdWinAltC = 0x534C;
        public const int HotkeyIdWinAltR = 0x534D;
        public const int HotkeyIdWinAltB = 0x534E;
        public const int HotkeyIdBleVoice = 0x534F;
        public const int HotkeyIdBleLock  = 0x5350;
        public const int HotkeyIdBleShot  = 0x5351;
        private readonly Action onHotkey;
        private bool registered = false;
        private bool regWinAltC = false;
        private bool regWinAltR = false;
        private bool regWinAltB = false;
        private bool regBleVoice = false;
        private bool regBleLock  = false;
        private bool regBleShot  = false;

        public bool Registered { get { return registered; } }
        public bool WinAltRegistered { get { return regWinAltC && regWinAltR && regWinAltB; } }
        public bool BleHotkeysRegistered { get { return regBleVoice && regBleLock; } }
        public Action OnToggleAutoRotate;
        public Action OnToggleBatteryBypass;
        public Action OnBleVoiceKey;
        public Action OnBleScreenshotKey;
        public Action OnBleLockKey;

        public ArmouryHotkeyWindow(Action callback)
        {
            onHotkey = callback;
        }

        public bool RegisterCtrlAltSpace()
        {
            try
            {
                CreateParams cp = new CreateParams();
                cp.Caption = "CaihongArmouryHotkeyWindow";
                cp.Parent = new IntPtr(-3); // HWND_MESSAGE
                CreateHandle(cp);
                registered = Native.RegisterHotKey(this.Handle, HotkeyIdQuick, Native.MOD_CONTROL | Native.MOD_ALT | Native.MOD_NOREPEAT, Native.VK_SPACE);
                if (!registered) AppLog.Write("Global hotkey Ctrl+Alt+Space unavailable (already taken); ignoring");
                return registered;
            }
            catch (Exception ex)
            {
                AppLog.Write("RegisterHotKey error: " + ex.Message);
                registered = false;
                return false;
            }
        }

        // v3.3.0.0 SE: Win+Alt+C / Win+Alt+R / Win+Alt+B (toggleable)
        public bool SetWinAltHotkeys(bool enabled)
        {
            try
            {
                if (enabled)
                {
                    if (this.Handle == IntPtr.Zero)
                    {
                        CreateParams cp = new CreateParams();
                        cp.Caption = "CaihongArmouryHotkeyWindow";
                        cp.Parent = new IntPtr(-3);
                        CreateHandle(cp);
                    }
                    uint mod = Native.MOD_WIN | Native.MOD_ALT | Native.MOD_NOREPEAT;
                    if (!regWinAltC) regWinAltC = Native.RegisterHotKey(this.Handle, HotkeyIdWinAltC, mod, Native.VK_C);
                    if (!regWinAltR) regWinAltR = Native.RegisterHotKey(this.Handle, HotkeyIdWinAltR, mod, Native.VK_R);
                    if (!regWinAltB) regWinAltB = Native.RegisterHotKey(this.Handle, HotkeyIdWinAltB, mod, Native.VK_B);
                    bool ok = regWinAltC && regWinAltR && regWinAltB;
                    if (!ok) AppLog.Write("Win+Alt hotkeys partial: C=" + regWinAltC + " R=" + regWinAltR + " B=" + regWinAltB);
                    return ok;
                }
                if (this.Handle != IntPtr.Zero)
                {
                    if (regWinAltC) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltC);
                    if (regWinAltR) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltR);
                    if (regWinAltB) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltB);
                }
                regWinAltC = false;
                regWinAltR = false;
                regWinAltB = false;
                return true;
            }
            catch (Exception ex)
            {
                AppLog.Write("Win+Alt RegisterHotKey error: " + ex.Message);
                return false;
            }
        }

        // OnePlus Pad Pro BLE keyboard special top-row keys:
        //   F13 (0x7C) -> Voice Typing (Win+H)
        //   F24 (0x87) -> Lock Screen (LockWorkStation)
        //   PrintScreen (0x2C) -> Snipping Tool fallback if Explorer has not claimed it yet
        // In wired Pogo mode CaihongPogo.sys translates these at kernel HID level, so no double fire.
        public bool RegisterBleKeyboardHotkeys()
        {
            try
            {
                if (this.Handle == IntPtr.Zero)
                {
                    CreateParams cp = new CreateParams();
                    cp.Caption = "CaihongArmouryHotkeyWindow";
                    cp.Parent = new IntPtr(-3);
                    CreateHandle(cp);
                }
                if (!regBleVoice) regBleVoice = Native.RegisterHotKey(this.Handle, HotkeyIdBleVoice, Native.MOD_NOREPEAT, Native.VK_F13);
                if (!regBleLock)  regBleLock  = Native.RegisterHotKey(this.Handle, HotkeyIdBleLock,  Native.MOD_NOREPEAT, Native.VK_F24);
                if (!regBleShot)  regBleShot  = Native.RegisterHotKey(this.Handle, HotkeyIdBleShot,  Native.MOD_NOREPEAT, Native.VK_SNAPSHOT);
                AppLog.Write("BLE keyboard hotkeys registered: Voice(F13)=" + regBleVoice + " Lock(F24)=" + regBleLock + " ShotFallback(PrtScr)=" + regBleShot);
                return regBleVoice && regBleLock;
            }
            catch (Exception ex)
            {
                AppLog.Write("BLE RegisterHotKey error: " + ex.Message);
                return false;
            }
        }

        public void UnregisterHotkey()
        {
            try
            {
                if (this.Handle != IntPtr.Zero)
                {
                    if (registered) Native.UnregisterHotKey(this.Handle, HotkeyIdQuick);
                    if (regWinAltC) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltC);
                    if (regWinAltR) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltR);
                    if (regWinAltB) Native.UnregisterHotKey(this.Handle, HotkeyIdWinAltB);
                    if (regBleVoice) Native.UnregisterHotKey(this.Handle, HotkeyIdBleVoice);
                    if (regBleLock)  Native.UnregisterHotKey(this.Handle, HotkeyIdBleLock);
                    if (regBleShot)  Native.UnregisterHotKey(this.Handle, HotkeyIdBleShot);
                }
            }
            catch { }
            registered = false;
            regWinAltC = false;
            regWinAltR = false;
            regWinAltB = false;
            regBleVoice = false;
            regBleLock = false;
            regBleShot = false;
            try { DestroyHandle(); } catch { }
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WM_HOTKEY)
            {
                int id = m.WParam.ToInt32();
                try
                {
                    if (id == HotkeyIdQuick || id == HotkeyIdWinAltC)
                    {
                        if (onHotkey != null) onHotkey();
                    }
                    else if (id == HotkeyIdWinAltR)
                    {
                        if (OnToggleAutoRotate != null) OnToggleAutoRotate();
                    }
                    else if (id == HotkeyIdWinAltB)
                    {
                        if (OnToggleBatteryBypass != null) OnToggleBatteryBypass();
                    }
                    else if (id == HotkeyIdBleVoice)
                    {
                        if (OnBleVoiceKey != null) OnBleVoiceKey();
                    }
                    else if (id == HotkeyIdBleShot)
                    {
                        if (OnBleScreenshotKey != null) OnBleScreenshotKey();
                    }
                    else if (id == HotkeyIdBleLock)
                    {
                        if (OnBleLockKey != null) OnBleLockKey();
                    }
                }
                catch { }
            }
            base.WndProc(ref m);
        }
    }

// =========================================================================
    // 4. TOUCH-FIRST ROG SE CUSTOM WINFORMS + GDI+ CONTROLS (CHAMFERED EDITION)
    // =========================================================================

    internal sealed class ArmouryPillButton : Control
    {
        public enum PillKind
        {
            Normal,
            Accent,
            Ghost,
            WindowBtn,
            CloseBtn
        }

        private PillKind _kind = PillKind.Normal;
        private ArmouryGlyph _glyph = ArmouryGlyph.None;
        private bool _hover = false;
        private bool _pressed = false;
        private bool _selected = false;

        public PillKind Kind
        {
            get { return _kind; }
            set { if (_kind != value) { _kind = value; Invalidate(); } }
        }

        public ArmouryGlyph Glyph
        {
            get { return _glyph; }
            set { if (_glyph != value) { _glyph = value; Invalidate(); } }
        }

        public bool Selected
        {
            get { return _selected; }
            set { if (_selected != value) { _selected = value; Invalidate(); } }
        }

        public ArmouryPillButton()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool fire = _pressed && e.Button == MouseButtons.Left && ClientRectangle.Contains(e.Location);
            _pressed = false;
            Invalidate();
            base.OnMouseUp(e);
            if (fire && Enabled) OnClick(EventArgs.Empty);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) && Enabled)
            {
                e.Handled = true;
                OnClick(EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            if (Width <= 2 || Height <= 2) return;

            RectangleF r = new RectangleF(1f, 1f, Width - 2f, Height - 2f);
            float cut = ArmouryTheme.SF((_kind == PillKind.WindowBtn || _kind == PillKind.CloseBtn) ? 5f : 7f);

            Color bg;
            Color border;
            Color fg;
            Color glow = Color.Empty;

            if (!Enabled)
            {
                bg = ArmouryTheme.Tile;
                border = ArmouryTheme.Border;
                fg = ArmouryTheme.TextSub;
            }
            else if (_kind == PillKind.Accent)
            {
                bg = _pressed ? ArmouryTheme.CrimsonDark : (_hover ? Color.FromArgb(255, 44, 76) : ArmouryTheme.Crimson);
                border = ArmouryTheme.CrimsonBright;
                fg = ArmouryTheme.TextMain;
                glow = ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 42);
            }
            else if (_kind == PillKind.CloseBtn)
            {
                bg = _pressed ? ArmouryTheme.CrimsonDark : (_hover ? ArmouryTheme.CrimsonBright : ArmouryTheme.Tile);
                border = _hover ? ArmouryTheme.CrimsonBright : ArmouryTheme.Border;
                fg = ArmouryTheme.TextMain;
            }
            else if (_kind == PillKind.Ghost)
            {
                bg = _pressed ? ArmouryTheme.SurfacePressed : (_hover ? ArmouryTheme.SurfaceHover : ArmouryTheme.Panel);
                border = _hover ? ArmouryTheme.BorderHi : ArmouryTheme.Border;
                fg = (_hover || _selected) ? ArmouryTheme.TextMain : ArmouryTheme.TextSub;
            }
            else
            {
                bg = _pressed ? ArmouryTheme.SurfacePressed : (_hover ? ArmouryTheme.SurfaceHover : ArmouryTheme.Tile);
                border = (_hover || _selected) ? ArmouryTheme.CrimsonBright : ArmouryTheme.Border;
                fg = ArmouryTheme.TextMain;
            }

            using (GraphicsPath p = ArmouryTheme.ChamferedChip(r, cut))
            {
                if (glow != Color.Empty)
                {
                    using (Pen gp = new Pen(glow, ArmouryTheme.SF(4f)))
                    {
                        gp.LineJoin = LineJoin.Miter;
                        g.DrawPath(gp, p);
                    }
                }
                using (SolidBrush b = new SolidBrush(bg)) g.FillPath(b, p);
                using (Pen pen = new Pen(border, ArmouryTheme.SF(1f)))
                {
                    pen.LineJoin = LineJoin.Miter;
                    g.DrawPath(pen, p);
                }
            }

            RectangleF textRect = new RectangleF(r.X + ArmouryTheme.SF(6f), r.Y, r.Width - ArmouryTheme.SF(12f), r.Height);
            if (_glyph != ArmouryGlyph.None && (Text == null || Text.Length == 0))
            {
                float gs = Math.Min(r.Height * 0.52f, ArmouryTheme.SF(16f));
                RectangleF gr = new RectangleF(r.X + (r.Width - gs) / 2f, r.Y + (r.Height - gs) / 2f, gs, gs);
                ArmouryTheme.DrawGlyph(g, gr, _glyph, fg, ArmouryTheme.SF(1.8f));
            }
            else if (_glyph != ArmouryGlyph.None)
            {
                Font tf = Font;
                Size tsz = ArmouryTheme.MeasureText(Text, tf);
                float gs = Math.Min(r.Height * 0.46f, ArmouryTheme.SF(15f));
                float gap = ArmouryTheme.SF(5f);
                float total = gs + gap + tsz.Width;
                float startX = r.X + Math.Max(ArmouryTheme.SF(5f), (r.Width - total) / 2f);
                float gy = r.Y + (r.Height - gs) / 2f;
                ArmouryTheme.DrawGlyph(g, new RectangleF(startX, gy, gs, gs), _glyph, fg, ArmouryTheme.SF(1.6f));
                RectangleF tr2 = new RectangleF(startX + gs + gap, r.Y, Math.Max(4f, r.Right - (startX + gs + gap) - ArmouryTheme.SF(4f)), r.Height);
                ArmouryTheme.DrawText(g, Text, tf, tr2, fg, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }
            else
            {
                ArmouryTheme.DrawText(g, Text, Font, textRect, fg, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }
        }
    }

    internal sealed class ArmouryToggleSwitch : Control
    {
        private bool _checked = false;
        private bool _hover = false;
        private Color _accent = ArmouryTheme.Crimson;

        public event EventHandler CheckedChanged;

        public bool Checked
        {
            get { return _checked; }
            set { if (_checked != value) { _checked = value; Invalidate(); } }
        }

        public Color AccentColor
        {
            get { return _accent; }
            set { if (_accent != value) { _accent = value; Invalidate(); } }
        }

        public ArmouryToggleSwitch()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE: disable standard click; OnMouseUp toggles _checked and raises CheckedChanged exactly once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }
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
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            float w = Width;
            float h = Height;
            if (w <= 2f || h <= 2f) return;
            float rad = h / 2f;

            Color track;
            if (!Enabled) track = _checked ? ArmouryTheme.Blend(ArmouryTheme.Tile, _accent, 0.35f) : ArmouryTheme.SurfacePressed;
            else if (_checked) track = _hover ? ArmouryTheme.Blend(_accent, ArmouryTheme.TextMain, 0.16f) : _accent;
            else track = _hover ? ArmouryTheme.BorderHi : ArmouryTheme.SurfaceHover;

            RectangleF tr = new RectangleF(1f, 1f, w - 2f, h - 2f);
            if (_checked)
            {
                using (Pen glow = new Pen(ArmouryTheme.WithAlpha(_accent, 48), ArmouryTheme.SF(3.5f)))
                {
                    g.DrawEllipse(glow, 0.5f, 0.5f, w - 1f, h - 1f);
                }
            }
            ArmouryTheme.FillRounded(g, tr, rad, track);
            ArmouryTheme.StrokeRounded(g, tr, rad, _checked ? ArmouryTheme.Blend(_accent, ArmouryTheme.TextMain, 0.35f) : ArmouryTheme.Border, ArmouryTheme.SF(1f));

            float pad = Math.Max(2.5f, h * 0.14f);
            float d = h - pad * 2f;
            float kx = _checked ? (w - pad - d) : pad;
            using (SolidBrush kb = new SolidBrush(Enabled ? ArmouryTheme.TextMain : ArmouryTheme.TextSub))
            {
                g.FillEllipse(kb, kx, pad, d, d);
            }
        }
    }

    internal sealed class ArmourySlider : Control
    {
        private int _min = 0;
        private int _max = 100;
        private int _step = 1;
        private int _value = 0;
        private bool _dragging = false;
        private bool _hover = false;
        private Color _accent = ArmouryTheme.Crimson;

        public event EventHandler ValueChanged;

        public int Minimum { get { return _min; } set { _min = value; if (_value < _min) _value = _min; Invalidate(); } }
        public int Maximum { get { return _max; } set { _max = value; if (_value > _max) _value = _max; Invalidate(); } }
        public int Step { get { return _step; } set { _step = value < 1 ? 1 : value; } }
        public bool Dragging { get { return _dragging; } }

        public int Value
        {
            get { return _value; }
            set
            {
                int v = ClampAndSnap(value);
                if (v != _value)
                {
                    _value = v;
                    Invalidate();
                    EventHandler h = ValueChanged;
                    if (h != null) h(this, EventArgs.Empty);
                }
            }
        }

        public Color AccentColor
        {
            get { return _accent; }
            set { if (_accent != value) { _accent = value; Invalidate(); } }
        }

        public ArmourySlider()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        public void SetValueSilent(int value)
        {
            int v = ClampAndSnap(value);
            if (v != _value)
            {
                _value = v;
                Invalidate();
            }
        }

        private int ClampAndSnap(int value)
        {
            if (value < _min) value = _min;
            if (value > _max) value = _max;
            if (_step > 1)
            {
                int steps = (int)Math.Round((double)(value - _min) / (double)_step);
                value = _min + steps * _step;
                if (value > _max) value = _max;
                if (value < _min) value = _min;
            }
            return value;
        }

        private void UpdateFromX(int x)
        {
            float pad = ArmouryTheme.SF(10f);
            float usable = Math.Max(1f, Width - pad * 2f);
            float f = (x - pad) / usable;
            if (f < 0f) f = 0f;
            if (f > 1f) f = 1f;
            int raw = _min + (int)Math.Round(f * (_max - _min));
            Value = raw;
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left && Enabled)
            {
                _dragging = true;
                UpdateFromX(e.X);
            }
            base.OnMouseDown(e);
        }
        protected override void OnMouseMove(MouseEventArgs e)
        {
            if (_dragging && Enabled) UpdateFromX(e.X);
            base.OnMouseMove(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            if (_dragging) { _dragging = false; Invalidate(); }
            base.OnMouseUp(e);
        }

        protected override void OnMouseWheel(MouseEventArgs e)
        {
            if (Enabled)
            {
                int delta = e.Delta > 0 ? _step : -_step;
                Value = _value + delta;
            }
            base.OnMouseWheel(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            if (Width <= 12 || Height <= 8) return;

            float pad = ArmouryTheme.SF(10f);
            float trackH = ArmouryTheme.SF(5f);
            float cy = Height / 2f;
            RectangleF track = new RectangleF(pad, cy - trackH / 2f, Width - pad * 2f, trackH);
            ArmouryTheme.FillRounded(g, track, trackH / 2f, Color.FromArgb(35, 40, 55));

            float frac = (_max > _min) ? ((float)(_value - _min) / (float)(_max - _min)) : 0f;
            if (frac < 0f) frac = 0f;
            if (frac > 1f) frac = 1f;
            float fillW = track.Width * frac;
            if (fillW > 1f)
            {
                RectangleF fill = new RectangleF(track.X, track.Y, Math.Max(trackH, fillW), track.Height);
                RectangleF gr = new RectangleF(fill.X - ArmouryTheme.SF(1f), fill.Y - ArmouryTheme.SF(3f), fill.Width + ArmouryTheme.SF(2f), fill.Height + ArmouryTheme.SF(6f));
                ArmouryTheme.FillRounded(g, gr, trackH, ArmouryTheme.WithAlpha(_accent, 42));
                using (LinearGradientBrush lb = new LinearGradientBrush(
                    new RectangleF(0f, 0f, Math.Max(2f, Width), Math.Max(2f, Height)),
                    ArmouryTheme.Blend(_accent, ArmouryTheme.TextMain, 0.28f),
                    _accent,
                    LinearGradientMode.Horizontal))
                using (GraphicsPath fp = ArmouryTheme.RoundedRect(fill, trackH / 2f))
                {
                    g.FillPath(lb, fp);
                }
            }

            float thumbX = track.X + fillW;
            float thumbR = ArmouryTheme.SF(_dragging ? 10.5f : (_hover ? 9.5f : 8.5f));
            using (SolidBrush glow = new SolidBrush(ArmouryTheme.WithAlpha(_accent, _hover || _dragging ? 90 : 45)))
            {
                g.FillEllipse(glow, thumbX - thumbR - ArmouryTheme.SF(3f), cy - thumbR - ArmouryTheme.SF(3f), (thumbR + ArmouryTheme.SF(3f)) * 2f, (thumbR + ArmouryTheme.SF(3f)) * 2f);
            }
            using (SolidBrush tb = new SolidBrush(ArmouryTheme.TextMain))
            {
                g.FillEllipse(tb, thumbX - thumbR, cy - thumbR, thumbR * 2f, thumbR * 2f);
            }
            using (SolidBrush inner = new SolidBrush(_accent))
            {
                float ir = thumbR * 0.48f;
                g.FillEllipse(inner, thumbX - ir, cy - ir, ir * 2f, ir * 2f);
            }
        }
    }

    // Zero-flicker panel base: WM_ERASEBKGND is never used, OnPaintBackground is a
    // hard no-op, and the solid surface is cleared on the double-buffered back-buffer
    // at the start of OnPaint before any Paint handlers draw on top.
    internal class BufferedPanel : Panel
    {
        private Color _surface = ArmouryTheme.Bg;

        public Color SurfaceColor
        {
            get { return _surface; }
            set
            {
                if (_surface != value)
                {
                    _surface = value;
                    BackColor = value;
                    Invalidate();
                }
            }
        }

        public BufferedPanel()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            UpdateStyles();
            BackColor = _surface;
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            // Intentionally no-op: eliminates WM_ERASEBKGND background erase flicker.
            // SurfaceColor is cleared on the back-buffer at the start of OnPaint.
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            if (Width > 0 && Height > 0)
            {
                e.Graphics.Clear(_surface);
            }
            base.OnPaint(e);
        }
    }

    // Double-buffered label: telemetry status text repaints cleanly with zero erase flash.
    internal sealed class BufferedLabel : Label
    {
        public BufferedLabel()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            UpdateStyles();
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            // no-op: background filled on the back-buffer inside OnPaint
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            if (Width > 0 && Height > 0)
            {
                e.Graphics.Clear(BackColor);
            }
            base.OnPaint(e);
        }
    }

    internal sealed class ArmouryCardPanel : BufferedPanel
    {
        private string _title = "";
        private string _subtitle = "";
        private string _badgeText = "";
        private Color _accent = ArmouryTheme.CrimsonBright;
        private bool _showAccentStrip = true;

        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public string Subtitle { get { return _subtitle; } set { string v = value == null ? "" : value; if (_subtitle != v) { _subtitle = v; Invalidate(); } } }
        public string BadgeText { get { return _badgeText; } set { string v = value == null ? "" : value; if (_badgeText != v) { _badgeText = v; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }
        public bool ShowAccentStrip { get { return _showAccentStrip; } set { if (_showAccentStrip != value) { _showAccentStrip = value; Invalidate(); } } }

        // Raised after the chamfered card surface + title have been painted,
        // allowing owners to overlay custom readouts (e.g. slider % values).
        public event PaintEventHandler AfterPaint;

        public ArmouryCardPanel()
        {
            BackColor = ArmouryTheme.Panel;
            DoubleBuffered = true;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width <= 4 || Height <= 4) return;

            ArmouryTheme.DrawPanelSurface(g, new RectangleF(0f, 0f, Width, Height), _accent, _showAccentStrip);

            if (_title.Length > 0)
            {
                Font tf = Ui.MakeFont(10.2f, true);
                float tw = Width - ArmouryTheme.SF(32f);
                if (_badgeText.Length > 0)
                {
                    Font bf = Ui.MakeFont(8.0f, true);
                    Size bsz = ArmouryTheme.MeasureText(_badgeText, bf);
                    float bx = Width - ArmouryTheme.SF(18f) - bsz.Width;
                    ArmouryTheme.DrawText(g, _badgeText, bf, new RectangleF(bx, ArmouryTheme.SF(10f), bsz.Width, ArmouryTheme.SF(18f)), ArmouryTheme.TextSub, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
                    tw = bx - ArmouryTheme.SF(24f);
                }
                ArmouryTheme.DrawText(g, _title, tf, new RectangleF(ArmouryTheme.SF(18f), ArmouryTheme.SF(9f), tw, ArmouryTheme.SF(22f)), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }
            if (_subtitle.Length > 0)
            {
                Font sf = Ui.MakeFont(7.6f, false);
                ArmouryTheme.DrawText(g, _subtitle, sf, new RectangleF(ArmouryTheme.SF(18f), ArmouryTheme.SF(29f), Width - ArmouryTheme.SF(36f), ArmouryTheme.SF(16f)), ArmouryTheme.TextSub, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }
            PaintEventHandler after = AfterPaint;
            if (after != null) after(this, e);
        }
    }

    // Minimalist ROG Ally tactile tile: ONLY 3 clean elements
    //   1. centered 26dp geometric vector icon (2.0f stroke)
    //   2. crisp 9.5pt Semibold title (2-4 chars)
    //   3. compact 8.5pt active value badge at bottom
    internal sealed class ArmouryTileButton : Control
    {
        private ArmouryGlyph _glyph = ArmouryGlyph.Gauge;
        private string _title = "";
        private string _valueText = "";
        private bool _active = false;
        private Color _accent = ArmouryTheme.CrimsonBright;
        private bool _hover = false;
        private bool _pressed = false;

        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public string ValueText { get { return _valueText; } set { if (_valueText != value) { _valueText = value == null ? "" : value; Invalidate(); } } }
        public bool Active { get { return _active; } set { if (_active != value) { _active = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryTileButton()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool fire = _pressed && e.Button == MouseButtons.Left && ClientRectangle.Contains(e.Location);
            _pressed = false;
            Invalidate();
            base.OnMouseUp(e);
            if (fire && Enabled) OnClick(EventArgs.Empty);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) && Enabled)
            {
                e.Handled = true;
                OnClick(EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width <= 8 || Height <= 8) return;

            ArmouryTheme.DrawCardSurface(g, new RectangleF(0f, 0f, Width, Height), _hover && Enabled, _pressed && Enabled, _active, _accent);

            // 1. Centered minimalist geometric vector icon (26dp, 2.0f stroke)
            float iconSize = ArmouryTheme.SF(26f);
            float iconX = (Width - iconSize) / 2f;
            float iconY = ArmouryTheme.SF(10f);
            Color iconColor = _active ? ArmouryTheme.TextMain : (_hover ? ArmouryTheme.TextMain : ArmouryTheme.TextSub);
            if (_active)
            {
                using (SolidBrush halo = new SolidBrush(ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 30)))
                {
                    g.FillEllipse(halo, iconX - ArmouryTheme.SF(4f), iconY - ArmouryTheme.SF(4f), iconSize + ArmouryTheme.SF(8f), iconSize + ArmouryTheme.SF(8f));
                }
            }
            ArmouryTheme.DrawGlyph(g, new RectangleF(iconX, iconY, iconSize, iconSize), _glyph, iconColor, ArmouryTheme.SF(2.0f));

            // 2. Short crisp title (9.5pt Semibold)
            Font tf = Ui.MakeFont(9.5f, true);
            float titleY = iconY + iconSize + ArmouryTheme.SF(3f);
            RectangleF titleRect = new RectangleF(ArmouryTheme.SF(4f), titleY, Width - ArmouryTheme.SF(8f), ArmouryTheme.SF(18f));
            ArmouryTheme.DrawText(g, _title, tf, titleRect, ArmouryTheme.TextMain, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // 3. Compact active value badge (8.5pt) at bottom
            float badgeH = ArmouryTheme.SF(19f);
            float badgeY = Height - ArmouryTheme.SF(10f) - badgeH;
            Font vf = Ui.MakeFont(8.5f, true);
            string vt = _valueText == null ? "" : _valueText;
            Size vsz = ArmouryTheme.MeasureText(vt, vf);
            float badgeW = Math.Min(Width - ArmouryTheme.SF(16f), Math.Max(ArmouryTheme.SF(36f), vsz.Width + ArmouryTheme.SF(16f)));
            float badgeX = (Width - badgeW) / 2f;
            RectangleF br = new RectangleF(badgeX, badgeY, badgeW, badgeH);
            float bCut = ArmouryTheme.SF(4f);
            if (_active)
            {
                ArmouryTheme.FillChamferedTile(g, br, bCut, ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 34));
                ArmouryTheme.StrokeChamferedTile(g, br, bCut, ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 165), ArmouryTheme.SF(1f));
            }
            else
            {
                ArmouryTheme.FillChamferedTile(g, br, bCut, Color.FromArgb(16, 18, 25));
                ArmouryTheme.StrokeChamferedTile(g, br, bCut, ArmouryTheme.WithAlpha(ArmouryTheme.Border, 220), ArmouryTheme.SF(1f));
            }
            Color vc = _active ? ArmouryTheme.TextMain : ArmouryTheme.TextSub;
            ArmouryTheme.DrawText(g, vt, vf, new RectangleF(br.X + ArmouryTheme.SF(3f), br.Y, br.Width - ArmouryTheme.SF(6f), br.Height), vc,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    internal sealed class ArmourySegmentCard : Control
    {
        private string _title = "";
        private string _description = "";
        private string _tag = "";
        private bool _selected = false;
        private Color _accent = ArmouryTheme.CrimsonBright;
        private ArmouryGlyph _glyph = ArmouryGlyph.None;
        private bool _hover = false;
        private bool _pressed = false;
        private bool _compact = false;

        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public string Description { get { return _description; } set { string v = value == null ? "" : value; if (_description != v) { _description = v; Invalidate(); } } }
        public string TagText { get { return _tag; } set { string v = value == null ? "" : value; if (_tag != v) { _tag = v; Invalidate(); } } }
        public bool Selected { get { return _selected; } set { if (_selected != value) { _selected = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }
        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public bool Compact { get { return _compact; } set { if (_compact != value) { _compact = value; Invalidate(); } } }

        public ArmourySegmentCard()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool fire = _pressed && e.Button == MouseButtons.Left && ClientRectangle.Contains(e.Location);
            _pressed = false;
            Invalidate();
            base.OnMouseUp(e);
            if (fire && Enabled) OnClick(EventArgs.Empty);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) && Enabled)
            {
                e.Handled = true;
                OnClick(EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            if (Width <= 8 || Height <= 8) return;

            ArmouryTheme.DrawCardSurface(g, new RectangleF(0f, 0f, Width, Height), _hover && Enabled, _pressed && Enabled, _selected, _accent);

            if (_selected)
            {
                RectangleF strip = new RectangleF(ArmouryTheme.SF(2f), ArmouryTheme.SF(10f), ArmouryTheme.SF(3.5f), Height - ArmouryTheme.SF(20f));
                ArmouryTheme.FillRounded(g, strip, ArmouryTheme.SF(1.5f), _accent);
            }

            float left = ArmouryTheme.SF(14f);
            if (_glyph != ArmouryGlyph.None && !_compact)
            {
                float gs = ArmouryTheme.SF(17f);
                ArmouryTheme.DrawGlyph(g, new RectangleF(ArmouryTheme.SF(12f), ArmouryTheme.SF(11f), gs, gs), _glyph, _selected ? ArmouryTheme.TextMain : ArmouryTheme.TextSub, ArmouryTheme.SF(1.5f));
                left = ArmouryTheme.SF(35f);
            }

            // Right-side selection indicator (always reserved so layout never jumps)
            float cd = ArmouryTheme.SF(13f);
            float cx = Width - ArmouryTheme.SF(12f) - cd;
            float cy = _compact ? ((Height - cd) / 2f) : ArmouryTheme.SF(10f);
            float rightPad = ArmouryTheme.SF(12f) + cd + ArmouryTheme.SF(10f);
            if (_tag.Length > 0)
            {
                Font tagF = Ui.MakeFont(7.0f, true);
                Size tsz = ArmouryTheme.MeasureText(_tag, tagF);
                float pillW = tsz.Width + ArmouryTheme.SF(12f);
                float pillX = Width - ArmouryTheme.SF(12f) - cd - ArmouryTheme.SF(8f) - pillW;
                RectangleF pillR = new RectangleF(pillX, ArmouryTheme.SF(9f), pillW, ArmouryTheme.SF(18f));
                ArmouryTheme.FillChamferedTile(g, pillR, ArmouryTheme.SF(4f), ArmouryTheme.WithAlpha(_accent, _selected ? 96 : 44));
                ArmouryTheme.DrawText(g, _tag, tagF, pillR, ArmouryTheme.TextMain, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
                rightPad += pillW + ArmouryTheme.SF(8f);
            }

            if (_selected)
            {
                RectangleF sr = new RectangleF(cx, cy, cd, cd);
                using (GraphicsPath sp = ArmouryTheme.ChamferedTile(sr, ArmouryTheme.SF(4f)))
                using (LinearGradientBrush lb = new LinearGradientBrush(new RectangleF(sr.X, sr.Y, Math.Max(2f, sr.Width), Math.Max(2f, sr.Height)), ArmouryTheme.CrimsonBright, ArmouryTheme.Crimson, LinearGradientMode.Vertical))
                {
                    g.FillPath(lb, sp);
                }
                using (Pen cp = new Pen(ArmouryTheme.TextMain, ArmouryTheme.SF(1.7f)))
                {
                    cp.StartCap = LineCap.Round;
                    cp.EndCap = LineCap.Round;
                    g.DrawLines(cp, new PointF[]
                    {
                        new PointF(cx + cd * 0.23f, cy + cd * 0.52f),
                        new PointF(cx + cd * 0.43f, cy + cd * 0.72f),
                        new PointF(cx + cd * 0.78f, cy + cd * 0.29f)
                    });
                }
            }
            else
            {
                ArmouryTheme.StrokeChamferedTile(g, new RectangleF(cx + 0.6f, cy + 0.6f, cd - 1.2f, cd - 1.2f), ArmouryTheme.SF(3.5f), ArmouryTheme.WithAlpha(ArmouryTheme.TextSub, 120), ArmouryTheme.SF(1.2f));
            }

            float titleY = _compact ? ((Height - ArmouryTheme.SF(20f)) / 2f) : ArmouryTheme.SF(9f);
            float titleH = _compact ? ArmouryTheme.SF(20f) : ArmouryTheme.SF(22f);
            float titleW = Width - left - rightPad;
            if (titleW < ArmouryTheme.SF(20f)) titleW = ArmouryTheme.SF(20f);
            ArmouryTheme.DrawText(g, _title, Ui.MakeFont(_compact ? 8.8f : 9.7f, true), new RectangleF(left, titleY, titleW, titleH), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            if (_description.Length > 0)
            {
                float dy = _compact ? ArmouryTheme.SF(28f) : ArmouryTheme.SF(32f);
                float dh = Height - dy - ArmouryTheme.SF(6f);
                if (dh < ArmouryTheme.SF(14f)) dh = ArmouryTheme.SF(14f);
                Color dc = ArmouryTheme.TextSub;
                ArmouryTheme.DrawText(g, _description, Ui.MakeFont(7.4f, false), new RectangleF(left, dy, Width - left - ArmouryTheme.SF(12f), dh), dc, TextFormatFlags.Left | TextFormatFlags.Top | TextFormatFlags.WordBreak | TextFormatFlags.EndEllipsis);
            }
        }
    }

    // ROG Ally hero 3-way operating mode card (\u9759\u97f3 \u7701\u7535 / \u6027\u80fd \u5747\u8861 / \u589e\u5f3a \u72c2\u66b4)
    internal sealed class ArmouryModeCard : Control
    {
        private string _title = "";
        private string _subTitle = "";
        private ArmouryGlyph _glyph = ArmouryGlyph.Gauge;
        private bool _selected = false;
        private bool _hover = false;
        private bool _pressed = false;
        private Color _accent = ArmouryTheme.CrimsonBright;

        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public string SubTitle { get { return _subTitle; } set { string v = value == null ? "" : value; if (_subTitle != v) { _subTitle = v; Invalidate(); } } }
        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public bool Selected { get { return _selected; } set { if (_selected != value) { _selected = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryModeCard()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool fire = _pressed && e.Button == MouseButtons.Left && ClientRectangle.Contains(e.Location);
            _pressed = false;
            Invalidate();
            base.OnMouseUp(e);
            if (fire && Enabled) OnClick(EventArgs.Empty);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if ((e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) && Enabled)
            {
                e.Handled = true;
                OnClick(EventArgs.Empty);
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width <= 8 || Height <= 8) return;

            float cut = ArmouryTheme.SF(10f);
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            using (GraphicsPath p = ArmouryTheme.ChamferedTile(r, cut))
            {
                if (_selected)
                {
                    using (LinearGradientBrush lb = new LinearGradientBrush(r, ArmouryTheme.ActiveTop, ArmouryTheme.ActiveBottom, LinearGradientMode.Vertical))
                    {
                        g.FillPath(lb, p);
                    }
                    using (Pen glow = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 48), ArmouryTheme.SF(5f)))
                    {
                        glow.LineJoin = LineJoin.Miter;
                        g.DrawPath(glow, p);
                    }
                    using (Pen pen = new Pen(ArmouryTheme.CrimsonBright, ArmouryTheme.SF(1.5f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, p);
                    }
                    using (Pen slash = new Pen(ArmouryTheme.CrimsonBright, ArmouryTheme.SF(2.6f)))
                    {
                        slash.StartCap = LineCap.Flat;
                        slash.EndCap = LineCap.Flat;
                        g.DrawLine(slash,
                            r.Right - cut - ArmouryTheme.SF(2f), r.Y + ArmouryTheme.SF(1.5f),
                            r.Right - ArmouryTheme.SF(1.5f), r.Y + cut + ArmouryTheme.SF(2f));
                    }
                }
                else
                {
                    Color bg = _pressed ? ArmouryTheme.SurfacePressed : (_hover ? ArmouryTheme.SurfaceHover : ArmouryTheme.Tile);
                    using (SolidBrush b = new SolidBrush(bg))
                    {
                        g.FillPath(b, p);
                    }
                    using (Pen pen = new Pen(_hover ? ArmouryTheme.BorderHi : ArmouryTheme.Border, ArmouryTheme.SF(1f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, p);
                    }
                }
            }

            // Icon plate (large 52dp chamfered square)
            float plate = ArmouryTheme.SF(52f);
            RectangleF pr = new RectangleF(ArmouryTheme.SF(16f), (Height - plate) / 2f, plate, plate);
            using (GraphicsPath pp = ArmouryTheme.ChamferedTile(pr, ArmouryTheme.SF(9f)))
            {
                if (_selected)
                {
                    using (LinearGradientBrush lb = new LinearGradientBrush(pr, ArmouryTheme.CrimsonBright, ArmouryTheme.Crimson, LinearGradientMode.ForwardDiagonal))
                    {
                        g.FillPath(lb, pp);
                    }
                    using (Pen pen = new Pen(ArmouryTheme.Blend(ArmouryTheme.CrimsonBright, ArmouryTheme.TextMain, 0.35f), ArmouryTheme.SF(1.3f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, pp);
                    }
                }
                else
                {
                    using (SolidBrush b = new SolidBrush(ArmouryTheme.PanelHi)) g.FillPath(b, pp);
                    using (Pen pen = new Pen(ArmouryTheme.Border, ArmouryTheme.SF(1f)))
                    {
                        pen.LineJoin = LineJoin.Miter;
                        g.DrawPath(pen, pp);
                    }
                }
            }
            float gs = ArmouryTheme.SF(30f);
            Color ic = _selected ? ArmouryTheme.TextMain : (_hover ? ArmouryTheme.TextMain : ArmouryTheme.TextSub);
            ArmouryTheme.DrawGlyph(g, new RectangleF(pr.X + (plate - gs) / 2f, pr.Y + (plate - gs) / 2f, gs, gs), _glyph, ic, ArmouryTheme.SF(2.2f));

            // Title + subtitle
            float tx = pr.Right + ArmouryTheme.SF(14f);
            float tw = Width - tx - ArmouryTheme.SF(14f);
            ArmouryTheme.DrawText(g, _title, Ui.MakeFont(12.6f, true), new RectangleF(tx, (Height / 2f) - ArmouryTheme.SF(25f), tw, ArmouryTheme.SF(28f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            Color sc = ArmouryTheme.TextSub;
            ArmouryTheme.DrawText(g, _subTitle, Ui.MakeFont(7.7f, false), new RectangleF(tx, (Height / 2f) + ArmouryTheme.SF(4f), tw, ArmouryTheme.SF(18f)), sc,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    // Overview quick-toggle strip card: chamfered tile with mini switch
    internal sealed class ArmouryQuickToggle : Control
    {
        private string _title = "";
        private ArmouryGlyph _glyph = ArmouryGlyph.Gauge;
        private bool _checked = false;
        private bool _hover = false;
        private bool _pressed = false;
        private Color _accent = ArmouryTheme.CrimsonBright;

        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public bool Checked { get { return _checked; } set { if (_checked != value) { _checked = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryQuickToggle()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; _pressed = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            if (e.Button == MouseButtons.Left) { _pressed = true; Invalidate(); }
            base.OnMouseDown(e);
        }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool fire = _pressed && e.Button == MouseButtons.Left && ClientRectangle.Contains(e.Location);
            _pressed = false;
            Invalidate();
            base.OnMouseUp(e);
            if (fire && Enabled) OnClick(EventArgs.Empty);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width <= 8 || Height <= 8) return;

            ArmouryTheme.DrawCardSurface(g, new RectangleF(0f, 0f, Width, Height), _hover && Enabled, _pressed && Enabled, _checked, _accent);

            float gs = ArmouryTheme.SF(20f);
            float gx = ArmouryTheme.SF(14f);
            float gy = (Height - gs) / 2f;
            Color ic = _checked ? ArmouryTheme.TextMain : ArmouryTheme.TextSub;
            ArmouryTheme.DrawGlyph(g, new RectangleF(gx, gy, gs, gs), _glyph, ic, ArmouryTheme.SF(1.7f));

            float swW = ArmouryTheme.SF(34f);
            float swH = ArmouryTheme.SF(18f);
            float swX = Width - ArmouryTheme.SF(13f) - swW;
            float swY = (Height - swH) / 2f;
            RectangleF tr = new RectangleF(swX, swY, swW, swH);
            float rad = swH / 2f;
            if (_checked)
            {
                ArmouryTheme.FillRounded(g, tr, rad, _accent);
                ArmouryTheme.StrokeRounded(g, tr, rad, ArmouryTheme.Blend(_accent, ArmouryTheme.TextMain, 0.3f), ArmouryTheme.SF(1f));
            }
            else
            {
                ArmouryTheme.FillRounded(g, tr, rad, Color.FromArgb(18, 20, 28));
                ArmouryTheme.StrokeRounded(g, tr, rad, _hover ? ArmouryTheme.BorderHi : ArmouryTheme.Border, ArmouryTheme.SF(1f));
            }
            float pad = Math.Max(2f, swH * 0.14f);
            float kd = swH - pad * 2f;
            float kx = _checked ? (swW - pad - kd) : pad;
            using (SolidBrush kb = new SolidBrush(_checked ? ArmouryTheme.TextMain : ArmouryTheme.TextSub))
            {
                g.FillEllipse(kb, swX + kx, swY + pad, kd, kd);
            }

            float tx = gx + gs + ArmouryTheme.SF(10f);
            float tw = swX - tx - ArmouryTheme.SF(8f);
            if (tw < ArmouryTheme.SF(20f)) tw = ArmouryTheme.SF(20f);
            ArmouryTheme.DrawText(g, _title, Ui.MakeFont(9.0f, true), new RectangleF(tx, 0f, tw, Height), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    // Section header label: crimson slanted bar + bold title
    internal sealed class ArmourySectionLabel : Control
    {
        public ArmourySectionLabel()
        {
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width <= 8 || Height <= 4) return;

            float barW = ArmouryTheme.SF(4.5f);
            float barH = Math.Min(Height - ArmouryTheme.SF(4f), ArmouryTheme.SF(15f));
            float barY = (Height - barH) / 2f;
            PointF[] slash = new PointF[]
            {
                new PointF(ArmouryTheme.SF(3f), barY + ArmouryTheme.SF(2.5f)),
                new PointF(ArmouryTheme.SF(3f) + barW, barY),
                new PointF(ArmouryTheme.SF(3f) + barW, barY + barH - ArmouryTheme.SF(2.5f)),
                new PointF(ArmouryTheme.SF(3f), barY + barH)
            };
            using (SolidBrush sb = new SolidBrush(ArmouryTheme.CrimsonBright)) g.FillPolygon(sb, slash);
            ArmouryTheme.DrawText(g, Text, Ui.MakeFont(9.4f, true), new RectangleF(ArmouryTheme.SF(14f), 0f, Width - ArmouryTheme.SF(14f), Height), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    internal sealed class ArmouryArcGauge : Control
    {
        private float _fraction = 0f;
        private string _valueText = "--";
        private string _labelText = "";
        private Color _accent = ArmouryTheme.CrimsonBright;

        public float Fraction { get { return _fraction; } set { float f = value; if (f < 0f) f = 0f; if (f > 1f) f = 1f; if (Math.Abs(_fraction - f) > 0.002f) { _fraction = f; Invalidate(); } } }
        public string ValueText { get { return _valueText; } set { if (_valueText != value) { _valueText = value == null ? "" : value; Invalidate(); } } }
        public string LabelText { get { return _labelText; } set { if (_labelText != value) { _labelText = value == null ? "" : value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryArcGauge()
        {
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            float m = Math.Min(Width, Height);
            if (m < 20f) return;
            float cx = Width / 2f;
            float cy = Height / 2f;
            float stroke = Math.Max(4f, m * 0.085f);
            float rad = m / 2f - stroke - ArmouryTheme.SF(2f);
            float size = rad * 2f;
            RectangleF arcRect = new RectangleF(cx - rad, cy - rad, size, size);

            using (Pen bgPen = new Pen(Color.FromArgb(35, 40, 55), stroke))
            {
                bgPen.StartCap = LineCap.Round;
                bgPen.EndCap = LineCap.Round;
                g.DrawArc(bgPen, arcRect, 135f, 270f);
            }
            if (_fraction > 0.005f)
            {
                float sweep = 270f * _fraction;
                using (LinearGradientBrush lb = new LinearGradientBrush(new RectangleF(0f, 0f, Math.Max(2f, Width), Math.Max(2f, Height)), ArmouryTheme.CrimsonBright, _accent, LinearGradientMode.ForwardDiagonal))
                using (Pen fgPen = new Pen(lb, stroke))
                {
                    fgPen.StartCap = LineCap.Round;
                    fgPen.EndCap = LineCap.Round;
                    g.DrawArc(fgPen, arcRect, 135f, sweep);
                }
                using (Pen gp = new Pen(ArmouryTheme.WithAlpha(_accent, 55), stroke * 1.85f))
                {
                    gp.StartCap = LineCap.Round;
                    gp.EndCap = LineCap.Round;
                    g.DrawArc(gp, arcRect, 135f, sweep);
                }
            }

            float vSize = m * 0.21f;
            Font vf = Ui.MakeFont(Math.Max(8.5f, vSize / 1.15f), true);
            ArmouryTheme.DrawText(g, _valueText, vf, new RectangleF(cx - rad * 0.95f, cy - rad * 0.42f, rad * 1.9f, rad * 0.64f), ArmouryTheme.TextMain, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            if (_labelText.Length > 0)
            {
                ArmouryTheme.DrawText(g, _labelText, Ui.MakeFont(7.0f, true), new RectangleF(cx - rad * 0.95f, cy + rad * 0.16f, rad * 1.9f, ArmouryTheme.SF(16f)), ArmouryTheme.TextSub, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            }
        }
    }

    // Big clean telemetry hero card: 26pt bold number + sleek circular crimson arc gauge
    internal sealed class ArmouryHeroGaugeCard : Control
    {
        private ArmouryGlyph _glyph = ArmouryGlyph.Gauge;
        private string _title = "";
        private string _headline = "--";
        private string _subValue = "";
        private string _line1 = "";
        private string _line2 = "";
        private string _line3 = "";
        private float _fraction = 0f;
        private Color _accent = ArmouryTheme.CrimsonBright;

        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public string Title { get { return _title; } set { string v = value == null ? "" : value; if (_title != v) { _title = v; Invalidate(); } } }
        public string Headline { get { return _headline; } set { if (_headline != value) { _headline = value == null ? "" : value; Invalidate(); } } }
        public string SubValue { get { return _subValue; } set { if (_subValue != value) { _subValue = value == null ? "" : value; Invalidate(); } } }
        public string Line1 { get { return _line1; } set { if (_line1 != value) { _line1 = value == null ? "" : value; Invalidate(); } } }
        public string Line2 { get { return _line2; } set { if (_line2 != value) { _line2 = value == null ? "" : value; Invalidate(); } } }
        public string Line3 { get { return _line3; } set { if (_line3 != value) { _line3 = value == null ? "" : value; Invalidate(); } } }
        public float Fraction { get { return _fraction; } set { float f = value; if (f < 0f) f = 0f; if (f > 1f) f = 1f; if (Math.Abs(_fraction - f) > 0.002f) { _fraction = f; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryHeroGaugeCard()
        {
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        private static bool HasCjk(string s)
        {
            if (string.IsNullOrEmpty(s)) return false;
            for (int i = 0; i < s.Length; i++)
            {
                if (s[i] >= '\u2E80') return true;
            }
            return false;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width < 60 || Height < 60) return;
            // v3.5.0.0 SE: compact 144dp telemetry hero layout (2 detail lines) for the
            // Overview CPU / GPU / Battery & Power band, tall legacy layout kept for >=170dp.
            bool compact = Height < ArmouryTheme.SF(170f);

            float cut = ArmouryTheme.SF(12f);
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            using (GraphicsPath p = ArmouryTheme.ChamferedRect(r, cut))
            {
                using (LinearGradientBrush lb = new LinearGradientBrush(r, ArmouryTheme.PanelHi, ArmouryTheme.Panel, LinearGradientMode.Vertical))
                {
                    g.FillPath(lb, p);
                }
                using (Pen pen = new Pen(ArmouryTheme.Border, ArmouryTheme.SF(1f)))
                {
                    pen.LineJoin = LineJoin.Miter;
                    g.DrawPath(pen, p);
                }
            }
            // Accent slash at top-left edge
            PointF[] sl = new PointF[]
            {
                new PointF(r.X + ArmouryTheme.SF(14f), r.Y + 0.5f),
                new PointF(r.X + ArmouryTheme.SF(58f), r.Y + 0.5f),
                new PointF(r.X + ArmouryTheme.SF(50f), r.Y + ArmouryTheme.SF(4.5f)),
                new PointF(r.X + ArmouryTheme.SF(6f), r.Y + ArmouryTheme.SF(4.5f))
            };
            using (SolidBrush sb = new SolidBrush(_accent)) g.FillPolygon(sb, sl);

            // Header: glyph + title
            float gs = ArmouryTheme.SF(15f);
            ArmouryTheme.DrawGlyph(g, new RectangleF(r.X + ArmouryTheme.SF(14f), r.Y + ArmouryTheme.SF(13f), gs, gs), _glyph, ArmouryTheme.TextSub, ArmouryTheme.SF(1.7f));
            ArmouryTheme.DrawText(g, _title, Ui.MakeFont(8.6f, true), new RectangleF(r.X + ArmouryTheme.SF(34f), r.Y + ArmouryTheme.SF(11f), Width - ArmouryTheme.SF(48f), ArmouryTheme.SF(19f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // Headline: 26pt bold numeric telemetry (18pt when CJK status text; compact 22pt)
            bool cjk = HasCjk(_headline);
            Font hf = ArmouryTheme.MakeDisplayFont(cjk ? (compact ? 16f : 18f) : (compact ? 22f : 25.5f), true);
            float hlW = Width - ArmouryTheme.SF(24f);
            if (!cjk) hlW = Math.Max(ArmouryTheme.SF(80f), Width - ArmouryTheme.SF(104f));
            float hlY = r.Y + ArmouryTheme.SF(compact ? 28f : 34f);
            float hlH = ArmouryTheme.SF(compact ? 36f : 40f);
            ArmouryTheme.DrawText(g, _headline, hf, new RectangleF(r.X + ArmouryTheme.SF(14f), hlY, hlW, hlH), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // Right circular crimson arc gauge for numeric headline cards
            if (!cjk)
            {
                float gd = ArmouryTheme.SF(compact ? 54f : 66f);
                float gx = r.Right - ArmouryTheme.SF(14f) - gd;
                float gy = r.Y + ArmouryTheme.SF(compact ? 29f : 35f);
                PaintMiniArc(g, new RectangleF(gx, gy, gd, gd));
            }

            // SubValue badge
            Font bf = Ui.MakeFont(compact ? 7.8f : 8.0f, true);
            string sv = _subValue == null ? "" : _subValue;
            if (sv.Length > 0)
            {
                Size sz = ArmouryTheme.MeasureText(sv, bf);
                float bw = Math.Min(Width - ArmouryTheme.SF(28f), sz.Width + ArmouryTheme.SF(16f));
                float bh = ArmouryTheme.SF(compact ? 20f : 21f);
                float by = r.Y + ArmouryTheme.SF(compact ? 67f : 78f);
                RectangleF br = new RectangleF(r.X + ArmouryTheme.SF(14f), by, bw, bh);
                float bcut = ArmouryTheme.SF(4f);
                ArmouryTheme.FillChamferedTile(g, br, bcut, ArmouryTheme.WithAlpha(_accent, 34));
                ArmouryTheme.StrokeChamferedTile(g, br, bcut, ArmouryTheme.WithAlpha(_accent, 160), ArmouryTheme.SF(1f));
                ArmouryTheme.DrawText(g, sv, bf, new RectangleF(br.X + ArmouryTheme.SF(4f), br.Y, br.Width - ArmouryTheme.SF(8f), br.Height), ArmouryTheme.TextMain,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }

            // Detail lines (compact shows Line1 + Line2 only)
            float y0 = r.Y + ArmouryTheme.SF(compact ? 91f : 105f);
            float lineH = ArmouryTheme.SF(compact ? 17.5f : 21f);
            ArmouryTheme.DrawText(g, _line1, Ui.MakeFont(compact ? 7.4f : 7.6f, false), new RectangleF(r.X + ArmouryTheme.SF(14f), y0, Width - ArmouryTheme.SF(28f), lineH), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            ArmouryTheme.DrawText(g, _line2, Ui.MakeFont(compact ? 7.3f : 7.5f, false), new RectangleF(r.X + ArmouryTheme.SF(14f), y0 + lineH, Width - ArmouryTheme.SF(28f), lineH), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            if (!compact)
            {
                ArmouryTheme.DrawText(g, _line3, Ui.MakeFont(7.5f, false), new RectangleF(r.X + ArmouryTheme.SF(14f), y0 + lineH * 2f, Width - ArmouryTheme.SF(28f), lineH), ArmouryTheme.TextSub,
                    TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }

            // Bottom accent progress bar
            float barY = r.Bottom - ArmouryTheme.SF(compact ? 9f : 14f);
            float barX = r.X + ArmouryTheme.SF(14f);
            float barW = Width - ArmouryTheme.SF(28f);
            float barH = ArmouryTheme.SF(3.5f);
            RectangleF barBg = new RectangleF(barX, barY, barW, barH);
            ArmouryTheme.FillRounded(g, barBg, barH / 2f, Color.FromArgb(35, 40, 55));
            if (_fraction > 0.004f)
            {
                RectangleF barFg = new RectangleF(barX, barY, Math.Max(barH, barW * _fraction), barH);
                ArmouryTheme.FillRounded(g, barFg, barH / 2f, _accent);
            }
        }

        private void PaintMiniArc(Graphics g, RectangleF rect)
        {
            float m = Math.Min(rect.Width, rect.Height);
            if (m < 18f) return;
            float cx = rect.X + rect.Width / 2f;
            float cy = rect.Y + rect.Height / 2f;
            float stroke = Math.Max(3f, m * 0.085f);
            float rad = m / 2f - stroke - 1f;
            if (rad < 4f) return;
            RectangleF arcRect = new RectangleF(cx - rad, cy - rad, rad * 2f, rad * 2f);
            using (Pen bgPen = new Pen(Color.FromArgb(35, 40, 55), stroke))
            {
                bgPen.StartCap = LineCap.Round;
                bgPen.EndCap = LineCap.Round;
                g.DrawArc(bgPen, arcRect, 135f, 270f);
            }
            if (_fraction > 0.005f)
            {
                float sweep = 270f * _fraction;
                using (LinearGradientBrush lb = new LinearGradientBrush(rect, ArmouryTheme.CrimsonBright, _accent, LinearGradientMode.ForwardDiagonal))
                using (Pen fgPen = new Pen(lb, stroke))
                {
                    fgPen.StartCap = LineCap.Round;
                    fgPen.EndCap = LineCap.Round;
                    g.DrawArc(fgPen, arcRect, 135f, sweep);
                }
            }
            int pct = (int)Math.Round(_fraction * 100f);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            ArmouryTheme.DrawText(g, pct + "%", ArmouryTheme.MakeDisplayFont(7.8f, true),
                new RectangleF(cx - rad * 0.85f, cy - rad * 0.42f, rad * 1.7f, rad * 0.84f), ArmouryTheme.TextMain,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
        }
    }

    internal sealed class ArmouryTelemetryStat : Control
    {
        private string _label = "";
        private string _value = "--";
        private string _unit = "";
        private Color _accent = ArmouryTheme.CrimsonBright;

        public string Label { get { return _label; } set { string v = value == null ? "" : value; if (_label != v) { _label = v; Invalidate(); } } }
        public string Value { get { return _value; } set { if (_value != value) { _value = value == null ? "" : value; Invalidate(); } } }
        public string Unit { get { return _unit; } set { if (_unit != value) { _unit = value == null ? "" : value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryTelemetryStat()
        {
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Panel);
            if (Width < 20 || Height < 20) return;
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            ArmouryTheme.FillChamferedTile(g, r, ArmouryTheme.SF(5f), Color.FromArgb(16, 18, 25));
            ArmouryTheme.StrokeChamferedTile(g, r, ArmouryTheme.SF(5f), ArmouryTheme.Border, ArmouryTheme.SF(1f));
            ArmouryTheme.DrawText(g, _label, Ui.MakeFont(7.2f, true), new RectangleF(r.X + ArmouryTheme.SF(10f), r.Y + ArmouryTheme.SF(4f), r.Width - ArmouryTheme.SF(20f), ArmouryTheme.SF(14f)), ArmouryTheme.TextSub, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            float valH = r.Height - ArmouryTheme.SF(22f);
            float unitW = 0f;
            if (_unit.Length > 0)
            {
                Font uf = Ui.MakeFont(7.2f, true);
                Size usz = ArmouryTheme.MeasureText(_unit, uf);
                unitW = usz.Width + ArmouryTheme.SF(4f);
                ArmouryTheme.DrawText(g, _unit, uf, new RectangleF(r.Right - unitW - ArmouryTheme.SF(9f), r.Y + ArmouryTheme.SF(19f), unitW, valH), ArmouryTheme.TextSub, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            }
            ArmouryTheme.DrawText(g, _value, ArmouryTheme.MakeDisplayFont(10.8f, true), new RectangleF(r.X + ArmouryTheme.SF(10f), r.Y + ArmouryTheme.SF(18f), r.Width - ArmouryTheme.SF(20f) - unitW, valH), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    // v3.7.6.0 SE: live performance profile strip placed directly beside the
    // 省电 / 均衡 / 性能 selector on Overview and Page 1 性能与电源.
    // Left: active profile + CPU/GPU frequency cap summary.
    // Right: live whole-system power draw (W) from QcomPower telemetry + batt/USB split.
    internal sealed class ArmouryPerfLiveStrip : Control
    {
        private string _modeText = "";
        private string _powerText = "--W";
        private string _powerDetail = "";
        private bool _powerValid = false;
        private Color _accent = ArmouryTheme.CrimsonBright;

        public string ModeText { get { return _modeText; } set { string v = value == null ? "" : value; if (_modeText != v) { _modeText = v; Invalidate(); } } }
        public string PowerText { get { return _powerText; } set { string v = value == null ? "" : value; if (_powerText != v) { _powerText = v; Invalidate(); } } }
        public string PowerDetail { get { return _powerDetail; } set { string v = value == null ? "" : value; if (_powerDetail != v) { _powerDetail = v; Invalidate(); } } }
        public bool PowerValid { get { return _powerValid; } set { if (_powerValid != value) { _powerValid = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryPerfLiveStrip()
        {
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.Bg);
            if (Width < 40 || Height < 16) return;
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            ArmouryTheme.FillChamferedTile(g, r, ArmouryTheme.SF(5f), Color.FromArgb(16, 18, 25));
            ArmouryTheme.StrokeChamferedTile(g, r, ArmouryTheme.SF(5f), ArmouryTheme.Border, ArmouryTheme.SF(1f));

            RectangleF slash = new RectangleF(r.X + ArmouryTheme.SF(8f), r.Y + ArmouryTheme.SF(8f), ArmouryTheme.SF(3f), r.Height - ArmouryTheme.SF(16f));
            using (SolidBrush sb = new SolidBrush(_accent)) g.FillRectangle(sb, slash);

            Font modeFont = Ui.MakeFont(8.2f, true);
            Font powerFont = ArmouryTheme.MakeDisplayFont(10.2f, true);
            Font detailFont = Ui.MakeFont(7.0f, false);

            string detailStr = _powerDetail == null ? "" : _powerDetail;
            Size detailSz = detailStr.Length > 0 ? ArmouryTheme.MeasureText(detailStr, detailFont) : Size.Empty;
            Size powerSz = ArmouryTheme.MeasureText(_powerText, powerFont);
            float pad = ArmouryTheme.SF(10f);
            float detailW = detailStr.Length > 0 ? detailSz.Width + ArmouryTheme.SF(10f) : 0f;
            float powerW = powerSz.Width + ArmouryTheme.SF(4f);
            float rightBlockW = detailW + powerW;
            float leftX = slash.Right + ArmouryTheme.SF(8f);
            float leftRight = r.Right - pad - rightBlockW - ArmouryTheme.SF(10f);
            float leftW = Math.Max(ArmouryTheme.SF(40f), leftRight - leftX);
            ArmouryTheme.DrawText(g, _modeText, modeFont, new RectangleF(leftX, r.Y, leftW, r.Height), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            if (detailStr.Length > 0)
            {
                ArmouryTheme.DrawText(g, detailStr, detailFont, new RectangleF(r.Right - pad - rightBlockW, r.Y, detailW, r.Height), ArmouryTheme.TextSub, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            }
            Color pc = _powerValid ? _accent : ArmouryTheme.TextSub;
            ArmouryTheme.DrawText(g, _powerText, powerFont, new RectangleF(r.Right - pad - powerW, r.Y, powerW, r.Height), pc, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
        }
    }

    // Top horizontal navigation tab with glowing ROG Red bottom indicator bar
    internal sealed class ArmouryNavButton : Control
    {
        private ArmouryGlyph _glyph = ArmouryGlyph.Grid;
        private string _label = "";
        private bool _selected = false;
        private bool _hover = false;
        private Color _accent = ArmouryTheme.CrimsonBright;

        public ArmouryGlyph Glyph { get { return _glyph; } set { if (_glyph != value) { _glyph = value; Invalidate(); } } }
        public string LabelText { get { return _label; } set { string v = value == null ? "" : value; if (_label != v) { _label = v; Invalidate(); } } }
        public bool Selected { get { return _selected; } set { if (_selected != value) { _selected = value; Invalidate(); } } }
        public Color AccentColor { get { return _accent; } set { if (_accent != value) { _accent = value; Invalidate(); } } }

        public ArmouryNavButton()
        {
            Cursor = Cursors.Hand;
            TabStop = false;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            // v3.5.0.0 SE critical fix: disable standard click so ONLY manual OnMouseUp/OnKeyDown fires OnClick once
            SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);
        }

        protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (e.Button == MouseButtons.Left && Enabled && ClientRectangle.Contains(e.Location)) OnClick(EventArgs.Empty);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            g.Clear(Parent != null ? Parent.BackColor : ArmouryTheme.HeaderBg);
            if (Width < 12 || Height < 12) return;

            if (_hover && !_selected)
            {
                RectangleF hr = new RectangleF(ArmouryTheme.SF(4f), ArmouryTheme.SF(7f), Width - ArmouryTheme.SF(8f), Height - ArmouryTheme.SF(14f));
                ArmouryTheme.FillChamferedTile(g, hr, ArmouryTheme.SF(5f), ArmouryTheme.WithAlpha(ArmouryTheme.SurfaceHover, 165));
            }
            if (_selected)
            {
                RectangleF wash = new RectangleF(0f, Height * 0.40f, Width, Height * 0.60f);
                using (LinearGradientBrush lb = new LinearGradientBrush(wash, ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 0), ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 46), LinearGradientMode.Vertical))
                {
                    g.FillRectangle(lb, wash);
                }
            }

            Color fg = _selected ? ArmouryTheme.TextMain : (_hover ? ArmouryTheme.TextMain : ArmouryTheme.TextSub);
            Font f = Ui.MakeFont(9.6f, true);
            Size tsz = ArmouryTheme.MeasureText(_label, f);
            float gs = ArmouryTheme.SF(14f);
            float gap = ArmouryTheme.SF(5f);
            float total = gs + gap + tsz.Width;
            float startX = (Width - total) / 2f;
            float midY = (Height - ArmouryTheme.SF(3f)) / 2f;
            ArmouryTheme.DrawGlyph(g, new RectangleF(startX, midY - gs / 2f, gs, gs), _glyph, fg, ArmouryTheme.SF(1.7f));
            ArmouryTheme.DrawText(g, _label, f, new RectangleF(startX + gs + gap, 0f, tsz.Width + ArmouryTheme.SF(4f), midY * 2f), fg,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);

            if (_selected)
            {
                float barW = Width - ArmouryTheme.SF(26f);
                float barH = ArmouryTheme.SF(3f);
                float bx = ArmouryTheme.SF(13f);
                float by = Height - barH - ArmouryTheme.SF(1f);
                using (Pen glow = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 72), ArmouryTheme.SF(6f)))
                {
                    glow.StartCap = LineCap.Round;
                    glow.EndCap = LineCap.Round;
                    g.DrawLine(glow, bx, by + barH / 2f, bx + barW, by + barH / 2f);
                }
                using (LinearGradientBrush lb = new LinearGradientBrush(new RectangleF(0f, 0f, Math.Max(2f, Width), Math.Max(2f, Height)), ArmouryTheme.CrimsonBright, ArmouryTheme.Crimson, LinearGradientMode.Horizontal))
                using (Pen barPen = new Pen(lb, barH))
                {
                    barPen.StartCap = LineCap.Flat;
                    barPen.EndCap = LineCap.Flat;
                    g.DrawLine(barPen, bx, by + barH / 2f, bx + barW, by + barH / 2f);
                }
            }
        }
    }

// =========================================================================
    // 5. DARK CONTEXT MENU RENDERER FOR ROG SE FLOATING OVERLAY
    // =========================================================================

    internal sealed class DarkArmouryMenuRenderer : ToolStripProfessionalRenderer
    {
        public DarkArmouryMenuRenderer() : base(new DarkArmouryColorTable())
        {
            RoundedEdges = false;
        }

        protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
        {
            Rectangle r = new Rectangle(4, 1, e.Item.Width - 8, e.Item.Height - 2);
            if (e.Item.Selected && e.Item.Enabled)
            {
                ArmouryTheme.FillChamferedTile(e.Graphics, r, 5f, ArmouryTheme.Blend(ArmouryTheme.SurfaceHover, ArmouryTheme.CrimsonBright, 0.18f));
            }
            else if (!e.Item.Enabled)
            {
                ArmouryTheme.FillChamferedTile(e.Graphics, r, 5f, ArmouryTheme.Panel);
            }
        }

        protected override void OnRenderToolStripBackground(ToolStripRenderEventArgs e)
        {
            using (SolidBrush b = new SolidBrush(ArmouryTheme.Panel))
            {
                e.Graphics.FillRectangle(b, e.AffectedBounds);
            }
        }

        protected override void OnRenderToolStripBorder(ToolStripRenderEventArgs e)
        {
            RectangleF r = new RectangleF(0.5f, 0.5f, e.ToolStrip.Width - 1f, e.ToolStrip.Height - 1f);
            ArmouryTheme.StrokeChamfered(e.Graphics, r, 6f, ArmouryTheme.Border, 1f);
        }

        protected override void OnRenderSeparator(ToolStripSeparatorRenderEventArgs e)
        {
            int y = e.Item.Height / 2;
            using (Pen p = new Pen(ArmouryTheme.Border, 1f))
            {
                e.Graphics.DrawLine(p, 8, y, e.Item.Width - 8, y);
            }
        }

        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            e.TextColor = e.Item.Enabled ? ArmouryTheme.TextMain : ArmouryTheme.TextSub;
            base.OnRenderItemText(e);
        }

        private sealed class DarkArmouryColorTable : ProfessionalColorTable
        {
            public override Color ToolStripDropDownBackground { get { return ArmouryTheme.Panel; } }
            public override Color MenuBorder { get { return ArmouryTheme.Border; } }
            public override Color MenuItemBorder { get { return Color.Transparent; } }
            public override Color MenuItemSelected { get { return ArmouryTheme.SurfaceHover; } }
            public override Color MenuItemSelectedGradientBegin { get { return ArmouryTheme.SurfaceHover; } }
            public override Color MenuItemSelectedGradientEnd { get { return ArmouryTheme.SurfaceHover; } }
            public override Color MenuItemPressedGradientBegin { get { return ArmouryTheme.SurfacePressed; } }
            public override Color MenuItemPressedGradientEnd { get { return ArmouryTheme.SurfacePressed; } }
            public override Color ImageMarginGradientBegin { get { return ArmouryTheme.Panel; } }
            public override Color ImageMarginGradientMiddle { get { return ArmouryTheme.Panel; } }
            public override Color ImageMarginGradientEnd { get { return ArmouryTheme.Panel; } }
            public override Color SeparatorDark { get { return ArmouryTheme.Border; } }
            public override Color SeparatorLight { get { return ArmouryTheme.Border; } }
        }
    }

    // =========================================================================
    // 6. MODULE A: ROG ALLY LEFT-DOCKED COMMAND CENTER SE (3x4 TACTILE TILES)
    // =========================================================================

    internal sealed class CommandCenterOverlayForm : Form
    {
        public const int LogicalWidth = 410;
        public const int LogicalHeight = 660;
        public const int LogicalHeader = 56;
        private const int WM_NCLBUTTONDOWN = 0x00A1;
        private const int HTCAPTION = 2;

        private readonly ControlCenterContext ctx;
        private ArmouryPillButton btnDashboard;
        private ArmouryPillButton btnEditTiles;
        private ArmouryPillButton btnClose;
        private ToolTip editTilesTip;
        private ArmouryTileButton[] tiles = new ArmouryTileButton[12];
        private ArmouryCardPanel bottomCard;
        private ArmouryPillButton btnMute;
        private ArmouryPillButton btnScreenshot;
        private ArmouryPillButton btnScreenLock;
        private ArmouryPillButton btnDiag;
        private ArmouryPillButton btnFullConsole;
        private ArmourySlider sliderBright;
        private ArmourySlider sliderVol;
        private ContextMenuStrip tileMenu;
        // v3.2.0.0 SE overlay quick toggles (battery health protection)
        private ToolStripMenuItem tileBattProtect;
        private ToolStripMenuItem tileBattBypass;
        // v3.6.0.0 SE overlay system menu toggle (native E-Bank Mode + live U-Key)
        private ToolStripMenuItem tileEBankMode;
        private bool syncing = false;
        private bool menuOpen = false;
        private bool allowClose = false;
        private bool regionReady = false;
        private int lastRegionW = 0;
        private int lastRegionH = 0;

        public DateTime LastDeactivateHideUtc = DateTime.MinValue;

        private string statusCompact = "85% \u00b7 15.8W";
        private string brightPctText = "50%";
        private string volText = "65%";
        // v3.3.0.0 SE: bottom telemetry bar text (CPU % / MHz / W, GPU % / MHz / W, whole-system W)
        private string telemetryCpuText = "CPU --%";
        private string telemetryGpuText = "GPU --%";
        private string telemetrySysText = "\u6574\u673a --W";

        public CommandCenterOverlayForm(ControlCenterContext context)
        {
            ctx = context;
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            KeyPreview = true;
            DoubleBuffered = true;
            BackColor = ArmouryTheme.Bg;
            ForeColor = ArmouryTheme.TextMain;
            Text = "ARMOURY CRATE SE \u00b7 Command Center";
            TopMost = true;
            AllowTransparency = true;
            Opacity = 0.95;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            Font = Ui.MakeFont(8.8f, false);
            ClientSize = new Size(Ui.S(LogicalWidth), Ui.S(LogicalHeight));
            BuildUi();
        }

        private void BuildUi()
        {
            // Compact console header buttons (right side)
            btnDashboard = new ArmouryPillButton();
            btnDashboard.Kind = ArmouryPillButton.PillKind.Ghost;
            btnDashboard.Glyph = ArmouryGlyph.None;
            btnDashboard.Text = "\u5b8c\u6574\u7248";
            btnDashboard.Font = Ui.MakeFont(8.2f, true);
            btnDashboard.Location = new Point(Ui.S(LogicalWidth - 12 - 28 - 6 - 64), Ui.S(13));
            btnDashboard.Size = new Size(Ui.S(64), Ui.S(30));
            btnDashboard.Click += delegate { OpenFullDashboard(); };
            Controls.Add(btnDashboard);

            btnClose = new ArmouryPillButton();
            btnClose.Kind = ArmouryPillButton.PillKind.CloseBtn;
            btnClose.Glyph = ArmouryGlyph.Close;
            btnClose.Text = "";
            btnClose.Location = new Point(Ui.S(LogicalWidth - 12 - 28), Ui.S(13));
            btnClose.Size = new Size(Ui.S(28), Ui.S(30));
            btnClose.Click += delegate { HideOverlay(); };
            Controls.Add(btnClose);

            // v3.7.2.0 SE: clean header pencil icon button -> tile customizer (no long-press!)
            btnEditTiles = new ArmouryPillButton();
            btnEditTiles.Kind = ArmouryPillButton.PillKind.WindowBtn;
            btnEditTiles.Glyph = ArmouryGlyph.Edit;
            btnEditTiles.Text = "";
            btnEditTiles.Location = new Point(Ui.S(LogicalWidth - 12 - 28 - 6 - 64 - 8 - 28), Ui.S(16));
            btnEditTiles.Size = new Size(Ui.S(28), Ui.S(24));
            btnEditTiles.Click += delegate { if (ctx != null) ctx.ShowOverlayCustomizer(); };
            editTilesTip = new ToolTip();
            editTilesTip.SetToolTip(btnEditTiles, "\u81ea\u5b9a\u4e49 3\u00d74 \u78c1\u8d34");
            Controls.Add(btnEditTiles);

            // 3x4 minimalist ROG Ally tactile tile grid (112x92dp chamfered tiles, 10dp gap)
            int x0 = 27;
            int y0 = 66;
            int tw = 112;
            int th = 92;
            int gx = 10;
            int gy = 10;
            for (int i = 0; i < 12; i++)
            {
                ArmouryTileButton t = new ArmouryTileButton();
                t.Title = OverlayTileCatalog.GetTitle(OverlayTileCatalog.DefaultIds[i]);
                t.Glyph = OverlayTileCatalog.GetGlyph(OverlayTileCatalog.DefaultIds[i]);
                t.AccentColor = ArmouryTheme.CrimsonBright;
                int col = i % 3;
                int row = i / 3;
                t.Location = new Point(Ui.S(x0 + col * (tw + gx)), Ui.S(y0 + row * (th + gy)));
                t.Size = new Size(Ui.S(tw), Ui.S(th));
                int idx = i;
                ArmouryTileButton anchor = t;
                // v3.7.2.0 SE: tiles are pure 1-tap controls — zero right-click / long-press menus
                t.Click += delegate { OnTileClick(idx, anchor); };
                Controls.Add(t);
                tiles[i] = t;
            }
            // v3.7.0.0 SE: tile Title / Glyph / Click / RefreshLive are all driven by
            // ctx.GetOverlayTileIds()[slot] (never hardcoded tile index switches).
            ApplyOverlayTileLayout(ctx != null ? ctx.GetOverlayTileIds() : OverlayTileCatalog.GetDefaultIds());

            // Bottom quick bar card: brightness + volume + 3 chamfered action pills
            bottomCard = new ArmouryCardPanel();
            bottomCard.ShowAccentStrip = false;
            bottomCard.Title = "";
            bottomCard.Subtitle = "";
            bottomCard.Location = new Point(Ui.S(14), Ui.S(478));
            bottomCard.Size = new Size(Ui.S(382), Ui.S(132));
            bottomCard.AfterPaint += delegate(object s, PaintEventArgs pe) { PaintBottomCard(pe.Graphics); };
            Controls.Add(bottomCard);

            // Row A: sleek thin brightness bar
            sliderBright = new ArmourySlider();
            sliderBright.Minimum = 5;
            sliderBright.Maximum = 100;
            sliderBright.Step = 1;
            sliderBright.AccentColor = ArmouryTheme.CrimsonBright;
            sliderBright.Location = new Point(Ui.S(36), Ui.S(10));
            sliderBright.Size = new Size(Ui.S(292), Ui.S(30));
            sliderBright.ValueChanged += delegate
            {
                if (syncing) return;
                brightPctText = sliderBright.Value + "%";
                if (ctx != null) ctx.SetManualBrightnessFromUser(sliderBright.Value);
                if (bottomCard != null) bottomCard.Invalidate();
            };
            bottomCard.Controls.Add(sliderBright);

            // Row B: mute icon button + sleek thin volume bar
            btnMute = new ArmouryPillButton();
            btnMute.Kind = ArmouryPillButton.PillKind.Normal;
            btnMute.Glyph = ArmouryGlyph.Speaker;
            btnMute.Text = "";
            btnMute.Location = new Point(Ui.S(10), Ui.S(46));
            btnMute.Size = new Size(Ui.S(30), Ui.S(30));
            btnMute.Click += delegate { if (ctx != null) { ctx.ToggleVolumeMute(); RefreshLive(); } };
            bottomCard.Controls.Add(btnMute);

            sliderVol = new ArmourySlider();
            sliderVol.Minimum = 0;
            sliderVol.Maximum = 100;
            sliderVol.Step = 5;
            sliderVol.AccentColor = ArmouryTheme.CrimsonBright;
            sliderVol.Location = new Point(Ui.S(46), Ui.S(46));
            sliderVol.Size = new Size(Ui.S(282), Ui.S(30));
            sliderVol.ValueChanged += delegate
            {
                if (syncing) return;
                if (ctx != null) ctx.SetVolumePct(sliderVol.Value);
                volText = sliderVol.Value + "%";
                if (bottomCard != null) bottomCard.Invalidate();
            };
            bottomCard.Controls.Add(sliderVol);

            // Row C: 4 crisp chamfered footer action pills (Screenshot / Lock / Export / Full Panel)
            btnScreenshot = MakeFooterPill("\u622a\u56fe", 10, 86);
            btnScreenshot.Glyph = ArmouryGlyph.Screenshot;
            btnScreenshot.Click += delegate
            {
                HideOverlay();
                if (ctx != null) ctx.TriggerOverlayScreenshot();
            };
            btnScreenLock = MakeFooterPill("\u606f\u5c4f\u9501\u5c4f", 102, 86);
            btnScreenLock.Click += delegate
            {
                if (ctx != null)
                {
                    ctx.LockScreen();
                    ctx.MonitorOff();
                }
            };
            btnDiag = MakeFooterPill("\u5bfc\u51fa\u8bca\u65ad", 194, 86);
            btnDiag.Glyph = ArmouryGlyph.Export;
            btnDiag.Click += delegate
            {
                HideOverlay();
                if (ctx != null) ctx.ExportStatusReport();
            };
            btnFullConsole = MakeFooterPill("\u5b8c\u6574\u9762\u677f \u2197", 286, 86);
            btnFullConsole.Kind = ArmouryPillButton.PillKind.Accent;
            btnFullConsole.Click += delegate { OpenFullDashboard(); };
        }

        private ArmouryPillButton MakeFooterPill(string text, int x, int w)
        {
            ArmouryPillButton b = new ArmouryPillButton();
            b.Kind = ArmouryPillButton.PillKind.Normal;
            b.Text = text;
            b.Font = Ui.MakeFont(8.0f, true);
            b.Location = new Point(Ui.S(x), Ui.S(94));
            b.Size = new Size(Ui.S(w), Ui.S(32));
            bottomCard.Controls.Add(b);
            return b;
        }

        private void PaintBottomCard(Graphics g)
        {
            Font vf = ArmouryTheme.MakeDisplayFont(9.0f, true);

            // Sun icon + brightness % readout
            ArmouryTheme.DrawGlyph(g, new RectangleF(ArmouryTheme.SF(12f), ArmouryTheme.SF(17f), ArmouryTheme.SF(16f), ArmouryTheme.SF(16f)), ArmouryGlyph.Sun, ArmouryTheme.TextSub, ArmouryTheme.SF(1.6f));
            ArmouryTheme.DrawText(g, brightPctText, vf, new RectangleF(ArmouryTheme.SF(332f), ArmouryTheme.SF(10f), ArmouryTheme.SF(42f), ArmouryTheme.SF(30f)), ArmouryTheme.TextMain,
                TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);

            // Volume % readout
            ArmouryTheme.DrawText(g, volText, vf, new RectangleF(ArmouryTheme.SF(330f), ArmouryTheme.SF(46f), ArmouryTheme.SF(44f), ArmouryTheme.SF(30f)), ArmouryTheme.TextMain,
                TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);

            // Subtle divider before footer action pills
            using (Pen dp = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.Border, 220), ArmouryTheme.SF(1f)))
            {
                g.DrawLine(dp, ArmouryTheme.SF(10f), ArmouryTheme.SF(86f), Width - ArmouryTheme.SF(10f), ArmouryTheme.SF(86f));
            }
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            ArmouryTheme.ApplyDwmFrame(Handle);
            ApplyRoundedRegion(true);
        }

        private void ApplyRoundedRegion(bool force)
        {
            if (Width <= 0 || Height <= 0) return;
            if (!force && regionReady && lastRegionW == Width && lastRegionH == Height) return;
            try
            {
                float cut = ArmouryTheme.SF(14f);
                using (GraphicsPath p = ArmouryTheme.ChamferedRect(new RectangleF(0f, 0f, Width, Height), cut))
                {
                    Region old = Region;
                    Region = new Region(p);
                    if (old != null) old.Dispose();
                }
                regionReady = true;
                lastRegionW = Width;
                lastRegionH = Height;
            }
            catch { }
        }

        public void ShowOverlay()
        {
            if (allowClose) return;
            // v3.3.0.0 SE instant <50ms open: snapshot-only RefreshLive + non-blocking worker poke.
            if (ctx != null) ctx.PokeTelemetryWorker();
            RefreshLive();
            Rectangle wa = Screen.PrimaryScreen.WorkingArea;
            int w = Ui.S(LogicalWidth);
            int h = Ui.S(LogicalHeight);
            int safe = Ui.S(32);
            if (w > wa.Width - safe * 2) w = Math.Max(Ui.S(360), wa.Width - safe * 2);
            if (h > wa.Height - safe * 2) h = Math.Max(Ui.S(520), wa.Height - safe * 2);
            if (ClientSize.Width != w || ClientSize.Height != h) ClientSize = new Size(w, h);

            // ROG Ally Command Center docks cleanly on the LEFT edge of the screen,
            // 32px inside the working area so it clears the physical rounded corners.
            int px = wa.Left + safe;
            int py = wa.Top + safe;
            int maxX = Math.Max(px, wa.Right - safe - w);
            int maxY = Math.Max(py, wa.Bottom - safe - h);
            if (px > maxX) px = maxX;
            if (py > maxY) py = maxY;
            Location = new Point(px, py);
            ApplyRoundedRegion(true);
            if (!IsHandleCreated) CreateControl();
            if (!Visible) Show();
            try { Activate(); BringToFront(); } catch { }
        }

        public void HideOverlay()
        {
            menuOpen = false;
            if (tileMenu != null && tileMenu.Visible)
            {
                try { tileMenu.Close(); } catch { }
            }
            if (Visible) Visible = false;
        }

        public void CloseForExit()
        {
            allowClose = true;
            menuOpen = false;
            try { if (tileMenu != null) { tileMenu.Close(); tileMenu.Dispose(); tileMenu = null; } } catch { }
            try { if (editTilesTip != null) { editTilesTip.Dispose(); editTilesTip = null; } } catch { }
            try { if (IsHandleCreated) Close(); } catch { }
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (!allowClose)
            {
                e.Cancel = true;
                HideOverlay();
                return;
            }
            base.OnFormClosing(e);
        }

        protected override void OnDeactivate(EventArgs e)
        {
            base.OnDeactivate(e);
            if (allowClose || menuOpen) return;
            if (syncing) return;
            if (ctx != null && ctx.ModalDepth > 0) return;
            if (Visible)
            {
                LastDeactivateHideUtc = DateTime.UtcNow;
                HideOverlay();
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.KeyCode == Keys.Escape)
            {
                e.Handled = true;
                HideOverlay();
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button == MouseButtons.Left && e.Y <= Ui.S(LogicalHeader))
            {
                try
                {
                    Native.ReleaseCapture();
                    Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTCAPTION), IntPtr.Zero);
                }
                catch { }
            }
        }

        private void OpenFullDashboard()
        {
            HideOverlay();
            if (ctx != null) ctx.ShowArmouryDashboard();
        }

        private string TileIdAt(int slot)
        {
            if (slot < 0 || slot >= OverlayTileCatalog.SlotCount) return "";
            string[] ids = ctx != null ? ctx.GetOverlayTileIds() : OverlayTileCatalog.GetDefaultIds();
            if (slot < ids.Length) return ids[slot];
            return OverlayTileCatalog.DefaultIds[slot];
        }

        private void ApplyOverlayTileLayout(string[] ids)
        {
            if (ids == null) return;
            for (int i = 0; i < 12; i++)
            {
                ArmouryTileButton t = tiles[i];
                if (t == null) continue;
                string id = (i < ids.Length && ids[i] != null) ? ids[i] : OverlayTileCatalog.DefaultIds[i];
                t.Title = OverlayTileCatalog.GetTitle(id);
                t.Glyph = OverlayTileCatalog.GetGlyph(id);
                t.AccentColor = ArmouryTheme.CrimsonBright;
            }
        }

        private void OnTileClick(int idx, Control anchor)
        {
            if (ctx == null) return;
            string id = TileIdAt(idx);
            if (id == "perf") ctx.CyclePerfProfile();
            else if (id == "hz") ctx.CycleRefreshRateSmart();
            else if (id == "fastcharge") ctx.CycleFastChargePolicy();
            else if (id == "hud") ctx.CycleMonitorHudMode();
            else if (id == "night") ctx.CycleNightLightPreset();
            else if (id == "eq") ctx.CycleEqPreset();
            else if (id == "bt") ctx.RequestManualBtHandoff();
            else if (id == "swaplr") ctx.SetAutoSwapAudio(!ctx.Config.AutoSwapAudioOn180);
            else if (id == "rotate") ctx.ToggleAutoRotate();
            else if (id == "ebank") ctx.ToggleEBankMode();
            else if (id == "battprotect") ctx.ToggleChargeLimitEnabled();
            else if (id == "system") ShowSystemMenu(anchor);
            else if (id == "taskbar") ctx.SetAutoCollapseTaskbar(!ctx.Config.AutoCollapseTaskbarInTabletMode);
            else if (id == "autobright") ctx.SetAutoBrightnessEnabled(!ctx.Config.AutoBrightnessEnabled);
            else if (id == "screenshot")
            {
                HideOverlay();
                ctx.TriggerOverlayScreenshot();
                return;
            }
            RefreshLive();
        }

        private void OpenOverlayCustomizer()
        {
            menuOpen = false;
            if (ctx != null) ctx.ShowOverlayCustomizer();
            RefreshLive();
        }

        private void ShowSystemMenu(Control anchor)
        {
            if (anchor == null) return;
            if (tileMenu == null)
            {
                tileMenu = new ContextMenuStrip();
                tileMenu.Renderer = new DarkArmouryMenuRenderer();
                tileMenu.ShowImageMargin = false;
                tileMenu.ShowItemToolTips = true;
                tileMenu.BackColor = ArmouryTheme.Panel;
                tileMenu.ForeColor = ArmouryTheme.TextMain;
                tileMenu.Font = Ui.MakeFont(9.0f, false);
                tileMenu.Padding = new Padding(Ui.S(4));

                ToolStripMenuItem miExport = new ToolStripMenuItem("\u5bfc\u51fa\u72b6\u6001\u62a5\u544a");
                miExport.Click += delegate { HideOverlay(); if (ctx != null) ctx.ExportStatusReport(); };
                tileMenu.Items.Add(miExport);

                ToolStripMenuItem miReboot = new ToolStripMenuItem("\u6e05\u7406\u5e76\u91cd\u542f");
                miReboot.Click += delegate { if (ctx != null) ctx.ConfirmReboot(); };
                tileMenu.Items.Add(miReboot);

                tileMenu.Items.Add(new ToolStripSeparator());

                // v3.2.0.0 SE: 80% battery health protection quick toggles
                tileBattProtect = new ToolStripMenuItem("80% \u7535\u6c60\u5065\u5eb7\u4fdd\u62a4 (\u65c1\u8def\u4f9b\u7535)");
                tileBattProtect.Click += delegate
                {
                    if (ctx != null) ctx.ToggleChargeLimitEnabled();
                    RefreshLive();
                };
                tileMenu.Items.Add(tileBattProtect);

                tileBattBypass = new ToolStripMenuItem("\u5355\u6b21\u5173\u95ed (\u672c\u6b21\u5145\u81f3 100%)");
                tileBattBypass.Click += delegate
                {
                    if (ctx != null) ctx.ToggleChargeLimitBypassOnce();
                    RefreshLive();
                };
                tileMenu.Items.Add(tileBattBypass);

                // v3.6.0.0 SE: native E-Bank Mode (农/工/邮储) + live USB U-Key status
                tileEBankMode = new ToolStripMenuItem("\u7f51\u94f6\u529e\u516c\u6a21\u5f0f (\u519c/\u5de5/\u90ae\u50a8)");
                tileEBankMode.Click += delegate
                {
                    if (ctx != null) ctx.ToggleEBankMode();
                    RefreshLive();
                };
                tileMenu.Items.Add(tileEBankMode);

                tileMenu.Items.Add(new ToolStripSeparator());

                // v3.7.0.0 SE: open the 3x4 overlay tile customizer from the system menu
                ToolStripMenuItem miCustomize = new ToolStripMenuItem("\u81ea\u5b9a\u4e49 3\u00d74 \u78c1\u8d34\u2026");
                miCustomize.Click += delegate { OpenOverlayCustomizer(); };
                tileMenu.Items.Add(miCustomize);

                ToolStripMenuItem miDash = new ToolStripMenuItem("\u6253\u5f00\u5b8c\u6574\u5965\u521b\u63a7\u5236\u53f0 SE");
                miDash.Click += delegate { OpenFullDashboard(); };
                tileMenu.Items.Add(miDash);

                tileMenu.Closed += delegate
                {
                    menuOpen = false;
                    if (Visible && !allowClose) { try { Activate(); } catch { } }
                };
            }
            if (ctx != null)
            {
                if (tileBattProtect != null) tileBattProtect.Checked = ctx.ChargeLimitEnabledValue;
                if (tileBattBypass != null)
                {
                    tileBattBypass.Enabled = ctx.ChargeLimitEnabledValue;
                    tileBattBypass.Checked = ctx.ChargeLimitBypassOnceActive;
                }
                if (tileEBankMode != null)
                {
                    tileEBankMode.Checked = ctx.EBankModeActiveValue;
                    string ebText = "\u7f51\u94f6\u529e\u516c\u6a21\u5f0f (\u519c/\u5de5/\u90ae\u50a8) \u00b7 " + ctx.EBankSummaryValue;
                    if (tileEBankMode.Text != ebText) tileEBankMode.Text = ebText;
                }
            }
            menuOpen = true;
            try { tileMenu.Show(anchor, new Point(0, anchor.Height)); }
            catch { menuOpen = false; }
        }

        public void RefreshLive()
        {
            if (ctx == null || allowClose) return;
            // Dirty-check snapshots: only invalidate the header band or bottom card
            // when their rendered text actually changed (zero 1Hz blink).
            string prevStatus = statusCompact;
            string prevBright = brightPctText;
            string prevVol = volText;
            string prevCpu = telemetryCpuText;
            string prevGpu = telemetryGpuText;
            string prevSys = telemetrySysText;
            syncing = true;
            try
            {
                AppConfig cfg = ctx.Config;
                // v3.3.0.0 SE: read the in-memory immutable snapshot (zero blocking IO)
                LiveTelemetrySnapshot snap = ctx.Telemetry;
                telemetryCpuText = "CPU " + (snap.CpuPct >= 0 ? (snap.CpuPct + "%") : "--%")
                    + " \u00b7 " + (snap.CpuMhz > 0 ? ((snap.CpuMhz / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + "G") : "--")
                    + " \u00b7 " + snap.CpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W";
                telemetryGpuText = "GPU " + (snap.GpuPct >= 0 ? (snap.GpuPct + "%") : "--%")
                    + " \u00b7 " + (snap.GpuMhz > 0 ? (snap.GpuMhz + "M") : "--")
                    + " \u00b7 " + snap.GpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W";
                telemetrySysText = "\u6574\u673a " + (snap.SystemPowerValid ? (snap.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W") : "--W");

                // Header compact live status: "85% \u00b7 15.8W"
                int bp = ctx.BattPctValue;
                if (ctx.QcomPowerOk && ctx.QcomUsbPowerMw > 0u)
                {
                    double watts = ctx.QcomUsbPowerMw / 1000.0;
                    statusCompact = (bp >= 0 ? bp + "%" : "--%") + " \u00b7 " + watts.ToString("0.0", CultureInfo.InvariantCulture) + "W";
                }
                else if (bp >= 0)
                {
                    statusCompact = bp + "% \u00b7 " + (ctx.BattAcOnline ? "AC" : "DC");
                }
                else
                {
                    statusCompact = "--%";
                }

                // v3.7.0.0 SE: 3x4 tiles are dynamically bound to ctx.GetOverlayTileIds()[slot]
                string[] tileIds = ctx.GetOverlayTileIds();
                ApplyOverlayTileLayout(tileIds);
                for (int ti = 0; ti < 12 && ti < tileIds.Length; ti++)
                {
                    RefreshOverlayTileState(ti, tileIds[ti], cfg);
                }

                // Sliders
                if (!sliderBright.Dragging)
                {
                    int bright = cfg.ManualBrightness;
                    if (cfg.AutoBrightnessEnabled && ctx.AutoCurrentPct >= 0) bright = ctx.AutoCurrentPct;
                    if (ctx.CurrentBrightnessPctValue >= 0 && ctx.CurrentBrightnessPctValue <= 100 && cfg.AutoBrightnessEnabled) bright = ctx.CurrentBrightnessPctValue;
                    bright = Utils.ClampInt(bright, 5, 100);
                    brightPctText = bright + "%";
                    sliderBright.SetValueSilent(bright);
                }
                if (!sliderVol.Dragging)
                {
                    int v = Utils.ClampInt(ctx.VolumePctValue, 0, 100);
                    volText = ctx.VolumeMutedValue ? "\u9759\u97f3" : (v + "%");
                    sliderVol.SetValueSilent(v);
                }
                else
                {
                    volText = ctx.VolumeMutedValue ? "\u9759\u97f3" : (sliderVol.Value + "%");
                }
                btnMute.Glyph = ctx.VolumeMutedValue ? ArmouryGlyph.VolumeMute : ArmouryGlyph.Speaker;
                btnMute.Selected = ctx.VolumeMutedValue;
            }
            catch (Exception ex)
            {
                AppLog.Write("CommandCenterOverlay RefreshLive error: " + ex.Message);
            }
            finally
            {
                syncing = false;
            }
            // Dirty-checked invalidation: repaint ONLY what changed, and never flash.
            if (IsHandleCreated && !string.Equals(prevStatus, statusCompact, StringComparison.Ordinal))
            {
                Invalidate(new Rectangle(0, 0, ClientSize.Width, Ui.S(LogicalHeader + 4)));
            }
            bool bottomDirty = !string.Equals(prevBright, brightPctText, StringComparison.Ordinal)
                || !string.Equals(prevVol, volText, StringComparison.Ordinal);
            if (bottomDirty && bottomCard != null) bottomCard.Invalidate();
            bool telemetryDirty = !string.Equals(prevCpu, telemetryCpuText, StringComparison.Ordinal)
                || !string.Equals(prevGpu, telemetryGpuText, StringComparison.Ordinal)
                || !string.Equals(prevSys, telemetrySysText, StringComparison.Ordinal);
            if (telemetryDirty && IsHandleCreated)
            {
                Invalidate(new Rectangle(0, Ui.S(612), ClientSize.Width, Math.Max(1, ClientSize.Height - Ui.S(612))));
            }
        }

        // v3.7.0.0 SE: every slot's live state is resolved from its canonical tile ID.
        private void RefreshOverlayTileState(int slot, string id, AppConfig cfg)
        {
            if (slot < 0 || slot >= 12) return;
            ArmouryTileButton tile = tiles[slot];
            if (tile == null || cfg == null) return;
            string valueText = "--";
            bool active = false;
            if (id == "perf")
            {
                int pp = ctx.PerfProfileValue;
                valueText = ArmouryPerfPolicy.ShortLabel(pp);
                active = (pp != ArmouryPerfPolicy.ProfileBalanced);
            }
            else if (id == "hz")
            {
                // Refresh rate (Scenario Auto-Refresh > legacy Auto-DRR > manual Hz)
                int scMode = ctx.ScenarioRefreshModeValue;
                if (scMode != ScenarioRefresh.ModeOff)
                {
                    valueText = ScenarioRefresh.ModeShortLabel(scMode);
                    active = true;
                }
                else if (cfg.AutoDrrEnabled)
                {
                    valueText = "\u81ea\u52a8 DRR";
                    active = true;
                }
                else
                {
                    valueText = ctx.CurrentHz + "Hz";
                    active = (ctx.CurrentHz == 144);
                }
            }
            else if (id == "fastcharge")
            {
                // Fast charge policy + 80% battery health protection live badge
                int fc = ctx.FastChargePolicyValue;
                if (ctx.QcomChargeLimitActiveValue)
                {
                    valueText = "\u65c1\u8def\u4f9b\u7535";
                    active = true;
                }
                else if (ctx.ChargeLimitEnabledValue && ctx.ChargeLimitBypassOnceActive)
                {
                    valueText = "\u5355\u6b21\u76f4\u5145 100%";
                    active = true;
                }
                else if (ctx.QcomPowerOk && ctx.QcomUsbPowerMw > 1000u)
                {
                    valueText = QcomPowerState.FastChargeModeLabel(ctx.QcomFastChargeMode);
                    active = true;
                }
                else
                {
                    valueText = QcomPowerPolicy.ShortLabel(fc);
                    active = (fc == QcomPowerPolicy.ModeAuto);
                }
            }
            else if (id == "hud")
            {
                int hm = cfg.MonitorHudMode;
                valueText = hm == 1 ? "\u8ff7\u4f60\u6761" : (hm == 2 ? "\u8be6\u7ec6\u5361\u7247" : "\u5173\u95ed");
                active = (hm != 0);
            }
            else if (id == "night")
            {
                if (cfg.NightLightEnabled)
                {
                    valueText = cfg.NightLightKelvin + "K";
                    active = (cfg.NightLightKelvin < 6500);
                }
                else
                {
                    valueText = "6500K";
                    active = false;
                }
            }
            else if (id == "eq")
            {
                int eq = cfg.EqPreset;
                valueText = AudioTuning.EqLabel(eq);
                active = (eq != 0);
            }
            else if (id == "bt")
            {
                if (ctx.PogoAttached)
                {
                    valueText = "\u78c1\u5438 " + ctx.FormatKeyboardBattery(ctx.PogoBattRaw);
                    active = true;
                }
                else if (BleTouchpadBridge.IsBridging)
                {
                    valueText = "\u6865\u63a5\u4e2d";
                    active = true;
                }
                else
                {
                    valueText = "\u7b49\u5f85\u8fde\u63a5";
                    active = (BleTouchpadBridge.Running && ctx.BtConnectedValue);
                }
            }
            else if (id == "swaplr")
            {
                bool swapAuto = cfg.AutoSwapAudioOn180;
                valueText = swapAuto ? "180\u00b0 \u81ea\u52a8" : "\u5df2\u5173\u95ed";
                active = swapAuto;
            }
            else if (id == "rotate")
            {
                bool rot = ctx.AutoRotateOn;
                valueText = rot ? "\u81ea\u52a8\u65cb\u8f6c" : "\u5df2\u9501\u5b9a";
                active = !rot;
            }
            else if (id == "ebank")
            {
                // Live E-Bank Mode: busy lock / admin self-check / 5/5 运行 / connected U-Key badge.
                bool ebOn = ctx.EBankModeActiveValue;
                if (ctx.EBankBusyValue)
                {
                    valueText = "\u5207\u6362\u4e2d\u2026";
                    active = ebOn;
                }
                else
                {
                    string uk = ctx.EBankUKeySummaryValue;
                    if (!string.IsNullOrEmpty(uk) && uk != ArmouryEBankManager.UKeyNoneText)
                    {
                        valueText = uk;
                    }
                    else if (ebOn)
                    {
                        string svc = ctx.EBankServiceSummaryValue;
                        if (string.IsNullOrEmpty(svc)) svc = "\u8fd0\u884c\u4e2d";
                        valueText = svc.Replace("\u8fd0\u884c\u4e2d", "\u8fd0\u884c");
                    }
                    else if (!ctx.EBankAdminOkValue)
                    {
                        valueText = "\u9700\u7ba1\u7406\u5458";
                    }
                    else
                    {
                        valueText = "\u5df2\u4f11\u7720";
                    }
                    active = ebOn;
                }
            }
            else if (id == "battprotect")
            {
                // 80% battery health protection (QcomPower ChargeLimitEnable live toggle)
                if (ctx.QcomChargeLimitActiveValue)
                {
                    valueText = "80% \u65c1\u8def\u4e2d";
                    active = true;
                }
                else if (ctx.QcomChargeLimitBypassOnceValue || ctx.ChargeLimitBypassOnceActive)
                {
                    valueText = "\u5355\u6b21\u5145100%";
                    active = true;
                }
                else if (ctx.ChargeLimitEnabledValue)
                {
                    valueText = "80% \u4fdd\u62a4\u5f00";
                    active = true;
                }
                else
                {
                    valueText = "\u5df2\u5173 (100%)";
                    active = false;
                }
            }
            else if (id == "system")
            {
                valueText = "UEFI / \u5bfc\u51fa";
                active = false;
            }
            else if (id == "taskbar")
            {
                bool taskbarAuto = cfg.AutoCollapseTaskbarInTabletMode;
                valueText = taskbarAuto ? "\u5df2\u5f00\u542f" : "\u5df2\u5173\u95ed";
                active = taskbarAuto;
            }
            else if (id == "autobright")
            {
                bool autoBright = cfg.AutoBrightnessEnabled;
                valueText = autoBright ? "\u5df2\u5f00\u542f" : "\u5df2\u5173\u95ed";
                active = autoBright;
            }
            else if (id == "screenshot")
            {
                valueText = "\u533a\u57df / \u5b58\u684c\u9762";
                active = false;
            }
            tile.ValueText = valueText;
            tile.Active = active;
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            // Intentionally no-op: eliminates WM_ERASEBKGND erase flicker.
            // The solid #0A0B0E canvas is cleared on the back-buffer at the start of OnPaint.
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(ArmouryTheme.Bg);
            base.OnPaint(e);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

            // Matte dark carbon canvas with subtle 45-degree tactical micro-lines
            ArmouryTheme.PaintCarbonBackdrop(g, new RectangleF(0f, 0f, Width, Height));

            // Glowing ROG Red top-left accent notch
            PointF[] notch = new PointF[]
            {
                new PointF(0f, 0f),
                new PointF(ArmouryTheme.SF(62f), 0f),
                new PointF(0f, ArmouryTheme.SF(20f))
            };
            using (LinearGradientBrush nb = new LinearGradientBrush(new RectangleF(0f, 0f, ArmouryTheme.SF(72f), ArmouryTheme.SF(24f)), ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonDark, LinearGradientMode.ForwardDiagonal))
            {
                g.FillPolygon(nb, notch);
            }
            using (Pen nl = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 150), ArmouryTheme.SF(1.2f)))
            {
                g.DrawLine(nl, ArmouryTheme.SF(62f), 0f, 0f, ArmouryTheme.SF(20f));
            }

            // Sharp ROG-style red slash + "\u63a7\u5236\u4e2d\u5fc3 SE" title
            PointF[] slash = new PointF[]
            {
                new PointF(ArmouryTheme.SF(22f), ArmouryTheme.SF(18f)),
                new PointF(ArmouryTheme.SF(28f), ArmouryTheme.SF(18f)),
                new PointF(ArmouryTheme.SF(20f), ArmouryTheme.SF(41f)),
                new PointF(ArmouryTheme.SF(14f), ArmouryTheme.SF(41f))
            };
            using (SolidBrush sb = new SolidBrush(ArmouryTheme.CrimsonBright)) g.FillPolygon(sb, slash);
            ArmouryTheme.DrawText(g, "\u63a7\u5236\u4e2d\u5fc3 SE", Ui.MakeFont(12f, true), new RectangleF(ArmouryTheme.SF(36f), ArmouryTheme.SF(12f), ArmouryTheme.SF(112f), ArmouryTheme.SF(32f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);

            // Compact live status before the header buttons (v3.7.2.0 SE: reserves room for pencil button)
            float statusRight = btnEditTiles != null ? btnEditTiles.Left - ArmouryTheme.SF(8f) : (btnDashboard != null ? btnDashboard.Left - ArmouryTheme.SF(8f) : Width - ArmouryTheme.SF(110f));
            float statusX = ArmouryTheme.SF(148f);
            float statusW = Math.Max(ArmouryTheme.SF(40f), statusRight - statusX);
            ArmouryTheme.DrawText(g, statusCompact, ArmouryTheme.MakeDisplayFont(8.2f, true),
                new RectangleF(statusX, ArmouryTheme.SF(13f), statusW, ArmouryTheme.SF(30f)),
                ArmouryTheme.TextMain, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // Header bottom hairline + small ROG Red tick on the left
            using (Pen hp = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.Border, 200), ArmouryTheme.SF(1f)))
            {
                g.DrawLine(hp, ArmouryTheme.SF(14f), ArmouryTheme.SF(56f), Width - ArmouryTheme.SF(14f), ArmouryTheme.SF(56f));
            }
            using (Pen rp = new Pen(ArmouryTheme.CrimsonBright, ArmouryTheme.SF(2f)))
            {
                g.DrawLine(rp, ArmouryTheme.SF(14f), ArmouryTheme.SF(56f), ArmouryTheme.SF(78f), ArmouryTheme.SF(56f));
            }

            // v3.3.0.0 SE: bottom real-time telemetry bar (CPU % / MHz / W, GPU % / MHz / W, 整机功耗 W)
            RectangleF tbar = new RectangleF(ArmouryTheme.SF(14f), ArmouryTheme.SF(618f), Width - ArmouryTheme.SF(28f), ArmouryTheme.SF(34f));
            ArmouryTheme.FillChamferedTile(g, Rectangle.Round(tbar), 5f, ArmouryTheme.Panel);
            ArmouryTheme.StrokeChamfered(g, tbar, 5f, ArmouryTheme.WithAlpha(ArmouryTheme.Border, 220), 1f);
            Font tf = Ui.MakeFont(7.3f, true);
            float segW = (tbar.Width - ArmouryTheme.SF(12f)) / 3f;
            ArmouryTheme.DrawText(g, telemetryCpuText, tf,
                new RectangleF(tbar.X + ArmouryTheme.SF(6f), tbar.Y, segW, tbar.Height), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            ArmouryTheme.DrawText(g, telemetryGpuText, tf,
                new RectangleF(tbar.X + ArmouryTheme.SF(6f) + segW, tbar.Y, segW, tbar.Height), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
            ArmouryTheme.DrawText(g, telemetrySysText, tf,
                new RectangleF(tbar.X + ArmouryTheme.SF(6f) + segW * 2f, tbar.Y, segW, tbar.Height), ArmouryTheme.CrimsonBright,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

    // =========================================================================
    // 6.5 MODULE B2: ROG 3x4 QUICK COMMAND CENTER OVERLAY TILE CUSTOMIZER
    //   Borderless #0A0B0E modal dialog: 3x4 interactive preview grid (selected
    //   slot highlighted ROG red) + compact 4x4 palette of all 16 canonical
    //   tiles (click assigns / swaps immediately) + 恢复默认 / 完成并保存.
    // =========================================================================

    internal sealed class ArmouryOverlayCustomizerForm : Form
    {
        public const int LogicalWidth = 860;
        public const int LogicalHeight = 556;
        private const int WM_NCLBUTTONDOWN = 0x00A1;
        private const int HTCAPTION = 2;

        private readonly ControlCenterContext ctx;
        private readonly string[] working = new string[OverlayTileCatalog.SlotCount];
        private ArmouryTileButton[] slotTiles = new ArmouryTileButton[12];
        private ArmouryPillButton[] paletteButtons = new ArmouryPillButton[16];
        private ArmouryPillButton btnReset;
        private ArmouryPillButton btnSave;
        private ArmouryPillButton btnClose;
        private int selectedSlot = 0;
        private string hintText = "";
        private bool regionReady = false;
        private int lastRegionW = 0;
        private int lastRegionH = 0;

        public ArmouryOverlayCustomizerForm(ControlCenterContext context)
        {
            ctx = context;
            string[] ids = ctx != null ? ctx.GetOverlayTileIds() : OverlayTileCatalog.GetDefaultIds();
            for (int i = 0; i < OverlayTileCatalog.SlotCount; i++)
            {
                working[i] = (ids != null && i < ids.Length && ids[i] != null) ? ids[i] : OverlayTileCatalog.DefaultIds[i];
            }
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.CenterScreen;
            KeyPreview = true;
            DoubleBuffered = true;
            BackColor = ArmouryTheme.Bg;
            ForeColor = ArmouryTheme.TextMain;
            Text = "\u81ea\u5b9a\u4e49 3\u00d74 \u5feb\u6377\u78c1\u8d34";
            TopMost = true;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            Font = Ui.MakeFont(8.8f, false);
            ClientSize = new Size(Ui.S(LogicalWidth), Ui.S(LogicalHeight));
            BuildUi();
            RefreshCustomizerUi();
        }

        private void BuildUi()
        {
            // Borderless close button (top-right)
            btnClose = new ArmouryPillButton();
            btnClose.Kind = ArmouryPillButton.PillKind.CloseBtn;
            btnClose.Glyph = ArmouryGlyph.Close;
            btnClose.Text = "";
            btnClose.Location = new Point(Ui.S(LogicalWidth - 16 - 30), Ui.S(12));
            btnClose.Size = new Size(Ui.S(30), Ui.S(30));
            btnClose.Click += delegate { Close(); };
            Controls.Add(btnClose);

            // Left: 3x4 interactive preview grid (ArmouryTileButton, StandardClick=false)
            int gx0 = 24;
            int gy0 = 88;
            int tw = 112;
            int th = 88;
            int tgx = 10;
            int tgy = 8;
            for (int i = 0; i < 12; i++)
            {
                ArmouryTileButton t = new ArmouryTileButton();
                t.AccentColor = ArmouryTheme.CrimsonBright;
                int col = i % 3;
                int row = i / 3;
                t.Location = new Point(Ui.S(gx0 + col * (tw + tgx)), Ui.S(gy0 + row * (th + tgy)));
                t.Size = new Size(Ui.S(tw), Ui.S(th));
                int idx = i;
                t.Click += delegate { SelectSlot(idx); };
                Controls.Add(t);
                slotTiles[i] = t;
            }

            // Right: compact 4x4 palette of all 16 canonical tiles (ArmouryPillButton)
            int px0 = 400;
            int py0 = 88;
            int pw = 103;
            int ph = 38;
            int pgx = 8;
            int pgy = 8;
            for (int i = 0; i < OverlayTileCatalog.TileCount; i++)
            {
                string tid = OverlayTileCatalog.Ids[i];
                ArmouryPillButton b = new ArmouryPillButton();
                b.Kind = ArmouryPillButton.PillKind.Normal;
                b.Glyph = OverlayTileCatalog.GetGlyph(tid);
                b.Text = OverlayTileCatalog.GetTitle(tid);
                b.Font = Ui.MakeFont(7.6f, true);
                int col = i % 4;
                int row = i / 4;
                b.Location = new Point(Ui.S(px0 + col * (pw + pgx)), Ui.S(py0 + row * (ph + pgy)));
                b.Size = new Size(Ui.S(pw), Ui.S(ph));
                string capturedId = tid;
                b.Click += delegate { AssignTileToSlot(capturedId); };
                Controls.Add(b);
                paletteButtons[i] = b;
            }

            // Bottom action bar: 恢复默认 + 完成并保存
            btnReset = new ArmouryPillButton();
            btnReset.Kind = ArmouryPillButton.PillKind.Normal;
            btnReset.Glyph = ArmouryGlyph.Rotate;
            btnReset.Text = "\u6062\u590d\u9ed8\u8ba4";
            btnReset.Font = Ui.MakeFont(8.8f, true);
            btnReset.Location = new Point(Ui.S(528), Ui.S(494));
            btnReset.Size = new Size(Ui.S(136), Ui.S(40));
            btnReset.Click += delegate
            {
                for (int i = 0; i < OverlayTileCatalog.SlotCount; i++) working[i] = OverlayTileCatalog.DefaultIds[i];
                if (ctx != null) ctx.ResetOverlayTileIds();
                hintText = "\u5df2\u6062\u590d\u9ed8\u8ba4\u5e03\u5c40";
                RefreshCustomizerUi();
            };
            Controls.Add(btnReset);

            btnSave = new ArmouryPillButton();
            btnSave.Kind = ArmouryPillButton.PillKind.Accent;
            btnSave.Glyph = ArmouryGlyph.Grid;
            btnSave.Text = "\u5b8c\u6210\u5e76\u4fdd\u5b58";
            btnSave.Font = Ui.MakeFont(8.8f, true);
            btnSave.Location = new Point(Ui.S(676), Ui.S(494));
            btnSave.Size = new Size(Ui.S(160), Ui.S(40));
            btnSave.Click += delegate
            {
                if (ctx != null) ctx.SetOverlayTileIds(working);
                DialogResult = DialogResult.OK;
                Close();
            };
            Controls.Add(btnSave);
        }

        private void SelectSlot(int idx)
        {
            if (idx < 0 || idx >= OverlayTileCatalog.SlotCount) return;
            selectedSlot = idx;
            hintText = "";
            RefreshCustomizerUi();
        }

        private void AssignTileToSlot(string tileId)
        {
            tileId = OverlayTileCatalog.NormalizeId(tileId);
            if (tileId.Length == 0) return;
            int existing = -1;
            for (int i = 0; i < OverlayTileCatalog.SlotCount; i++)
            {
                if (working[i] == tileId) { existing = i; break; }
            }
            if (existing == selectedSlot) return;
            if (existing >= 0)
            {
                // Never allow duplicate tiles: swap the two slots immediately.
                string tmp = working[selectedSlot];
                working[selectedSlot] = tileId;
                working[existing] = tmp;
            }
            else
            {
                working[selectedSlot] = tileId;
            }
            hintText = "\u5df2\u66ff\u6362\u5230\u7b2c " + (selectedSlot + 1) + " \u683c";
            RefreshCustomizerUi();
        }

        private void RefreshCustomizerUi()
        {
            for (int i = 0; i < OverlayTileCatalog.SlotCount; i++)
            {
                ArmouryTileButton t = slotTiles[i];
                if (t == null) continue;
                string id = working[i];
                t.Title = OverlayTileCatalog.GetTitle(id);
                t.Glyph = OverlayTileCatalog.GetGlyph(id);
                t.ValueText = "\u683c " + (i + 1);
                t.Active = (i == selectedSlot);
            }
            string currentId = (selectedSlot >= 0 && selectedSlot < OverlayTileCatalog.SlotCount) ? working[selectedSlot] : "";
            for (int i = 0; i < OverlayTileCatalog.TileCount; i++)
            {
                ArmouryPillButton b = paletteButtons[i];
                if (b == null) continue;
                b.Selected = (OverlayTileCatalog.Ids[i] == currentId);
            }
            if (IsHandleCreated) Invalidate();
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            ArmouryTheme.ApplyDwmFrame(Handle);
            ApplyRoundedRegion(true);
        }

        private void ApplyRoundedRegion(bool force)
        {
            if (Width <= 0 || Height <= 0) return;
            if (!force && regionReady && lastRegionW == Width && lastRegionH == Height) return;
            try
            {
                float cut = ArmouryTheme.SF(14f);
                using (GraphicsPath p = ArmouryTheme.ChamferedRect(new RectangleF(0f, 0f, Width, Height), cut))
                {
                    Region old = Region;
                    Region = new Region(p);
                    if (old != null) old.Dispose();
                }
                regionReady = true;
                lastRegionW = Width;
                lastRegionH = Height;
            }
            catch { }
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            // Draggable borderless titlebar
            if (e.Button == MouseButtons.Left && e.Y <= Ui.S(54))
            {
                try
                {
                    Native.ReleaseCapture();
                    Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTCAPTION), IntPtr.Zero);
                }
                catch { }
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            if (e.KeyCode == Keys.Escape)
            {
                e.Handled = true;
                Close();
                return;
            }
            base.OnKeyDown(e);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(ArmouryTheme.Bg);
            base.OnPaint(e);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;
            ArmouryTheme.PaintCarbonBackdrop(g, new RectangleF(0f, 0f, Width, Height));

            // Glowing ROG Red top-left accent notch
            PointF[] notch = new PointF[]
            {
                new PointF(0f, 0f),
                new PointF(ArmouryTheme.SF(62f), 0f),
                new PointF(0f, ArmouryTheme.SF(20f))
            };
            using (LinearGradientBrush nb = new LinearGradientBrush(new RectangleF(0f, 0f, ArmouryTheme.SF(72f), ArmouryTheme.SF(24f)), ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonDark, LinearGradientMode.ForwardDiagonal))
            {
                g.FillPolygon(nb, notch);
            }
            using (Pen nl = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.CrimsonBright, 150), ArmouryTheme.SF(1.2f)))
            {
                g.DrawLine(nl, ArmouryTheme.SF(62f), 0f, 0f, ArmouryTheme.SF(20f));
            }

            // Sharp ROG-style red slash + title
            PointF[] slash = new PointF[]
            {
                new PointF(ArmouryTheme.SF(22f), ArmouryTheme.SF(16f)),
                new PointF(ArmouryTheme.SF(28f), ArmouryTheme.SF(16f)),
                new PointF(ArmouryTheme.SF(20f), ArmouryTheme.SF(39f)),
                new PointF(ArmouryTheme.SF(14f), ArmouryTheme.SF(39f))
            };
            using (SolidBrush sb = new SolidBrush(ArmouryTheme.CrimsonBright)) g.FillPolygon(sb, slash);
            ArmouryTheme.DrawText(g, "\u81ea\u5b9a\u4e49 3\u00d74 \u5feb\u6377\u78c1\u8d34", Ui.MakeFont(12f, true),
                new RectangleF(ArmouryTheme.SF(36f), ArmouryTheme.SF(10f), ArmouryTheme.SF(240f), ArmouryTheme.SF(32f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            ArmouryTheme.DrawText(g, "\u9009\u4e2d\u5de6\u4fa7\u683c\u5b50\uff0c\u518d\u70b9\u53f3\u4fa7\u78c1\u8d34\u5373\u53ef\u66ff\u6362\u6216\u4e92\u6362", Ui.MakeFont(8.4f, false),
                new RectangleF(ArmouryTheme.SF(282f), ArmouryTheme.SF(10f), ArmouryTheme.SF(506f), ArmouryTheme.SF(32f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // Header hairline + ROG Red tick
            using (Pen hp = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.Border, 200), ArmouryTheme.SF(1f)))
            {
                g.DrawLine(hp, ArmouryTheme.SF(14f), ArmouryTheme.SF(54f), Width - ArmouryTheme.SF(14f), ArmouryTheme.SF(54f));
            }
            using (Pen rp = new Pen(ArmouryTheme.CrimsonBright, ArmouryTheme.SF(2f)))
            {
                g.DrawLine(rp, ArmouryTheme.SF(14f), ArmouryTheme.SF(54f), ArmouryTheme.SF(92f), ArmouryTheme.SF(54f));
            }

            ArmouryTheme.DrawText(g, "\u2460 \u9009\u62e9\u8981\u66ff\u6362\u7684\u78c1\u8d34\u683c\uff083\u00d74 \u9884\u89c8\uff09", Ui.MakeFont(8.2f, true),
                new RectangleF(ArmouryTheme.SF(24f), ArmouryTheme.SF(62f), ArmouryTheme.SF(356f), ArmouryTheme.SF(20f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            ArmouryTheme.DrawText(g, "\u2461 \u70b9\u51fb\u78c1\u8d34\u5206\u914d\uff08\u5df2\u5728\u5176\u4ed6\u683c\u5219\u81ea\u52a8\u4e92\u6362\uff09", Ui.MakeFont(8.2f, true),
                new RectangleF(ArmouryTheme.SF(400f), ArmouryTheme.SF(62f), ArmouryTheme.SF(436f), ArmouryTheme.SF(20f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);

            using (Pen vp = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.Border, 170), ArmouryTheme.SF(1f)))
            {
                g.DrawLine(vp, ArmouryTheme.SF(390f), ArmouryTheme.SF(62f), ArmouryTheme.SF(390f), ArmouryTheme.SF(464f));
            }

            ArmouryTheme.DrawText(g, "\u53ef\u914d\u7f6e\u78c1\u8d34\uff08\u5171 16 \u79cd\uff09\uff1a\u70b9\u51fb\u4efb\u4e00\u78c1\u8d34\u5373\u53ef\u5199\u5165\u5df2\u9009\u683c\u5b50", Ui.MakeFont(7.8f, false),
                new RectangleF(ArmouryTheme.SF(400f), ArmouryTheme.SF(280f), ArmouryTheme.SF(436f), ArmouryTheme.SF(54f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.Top | TextFormatFlags.WordBreak);

            string currentId = (selectedSlot >= 0 && selectedSlot < OverlayTileCatalog.SlotCount) ? working[selectedSlot] : "";
            string summary = "\u5df2\u9009\u7b2c " + (selectedSlot + 1) + " \u683c \u00b7 \u5f53\u524d\uff1a" + OverlayTileCatalog.GetTitle(currentId);
            if (!string.IsNullOrEmpty(hintText)) summary = summary + " \u00b7 " + hintText;
            ArmouryTheme.DrawText(g, summary, Ui.MakeFont(8.6f, true),
                new RectangleF(ArmouryTheme.SF(24f), ArmouryTheme.SF(494f), ArmouryTheme.SF(480f), ArmouryTheme.SF(40f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }
    }

// =========================================================================
    // 7. MODULE C: REAL-TIME MONITOR HUD (CLICK-THROUGH 1Hz TELEMETRY OVERLAY)
    // =========================================================================

    internal sealed class RealTimeMonitorHudForm : Form
    {
        private const int WS_EX_TRANSPARENT = 0x00000020;
        private const int WS_EX_TOOLWINDOW = 0x00000080;
        private const int WS_EX_LAYERED = 0x00080000;
        private const int WS_EX_NOACTIVATE = 0x08000000;
        private const int WS_EX_TOPMOST = 0x00000008;

        private ArmouryHudSnapshot lastSnap;
        private int lastMode = 0;
        private int lastOpacity = -1;
        private int lastW = 0;
        private int lastH = 0;
        private int lastX = int.MinValue;
        private int lastY = int.MinValue;
        private bool allowClose = false;
        private bool regionReady = false;
        private int lastRegionW = 0;
        private int lastRegionH = 0;
        private int lastRegionMode = -1;
        private string lastRenderKey = "";   // dirty-check key: zero 1Hz HUD repaint when unchanged

        public RealTimeMonitorHudForm(ControlCenterContext context)
        {
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            TopMost = true;
            DoubleBuffered = true;
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            BackColor = Color.FromArgb(11, 13, 18);
            Opacity = 0.90;
            AllowTransparency = true;
            Cursor = Cursors.Default;
            Text = "Caihong Monitor HUD";
            ClientSize = new Size(Ui.S(448), Ui.S(26));
        }

        protected override bool ShowWithoutActivation
        {
            get { return true; }
        }

        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams cp = base.CreateParams;
                cp.ExStyle |= WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
                return cp;
            }
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            ArmouryTheme.ApplyDwmFrame(Handle);
        }

        private void ApplyRoundedRegion(int mode)
        {
            if (Width <= 0 || Height <= 0) return;
            if (regionReady && lastRegionW == Width && lastRegionH == Height && lastRegionMode == mode) return;
            try
            {
                using (GraphicsPath p = (mode == 1)
                    ? ArmouryTheme.ChamferedTile(new RectangleF(0f, 0f, Width, Height), ArmouryTheme.SF(6f))
                    : ArmouryTheme.ChamferedRect(new RectangleF(0f, 0f, Width, Height), ArmouryTheme.SF(10f)))
                {
                    Region old = Region;
                    Region = new Region(p);
                    if (old != null) old.Dispose();
                }
                regionReady = true;
                lastRegionW = Width;
                lastRegionH = Height;
                lastRegionMode = mode;
            }
            catch { }
        }

        public void CloseForExit()
        {
            allowClose = true;
            try { if (Visible) Hide(); } catch { }
            try { if (IsHandleCreated) Close(); } catch { }
        }

        public void UpdateSnapshot(ArmouryHudSnapshot snap)
        {
            if (snap == null || allowClose) return;
            lastSnap = snap;
            int mode = Utils.ClampInt(snap.Mode, 0, 2);
            if (mode <= 0)
            {
                if (Visible) Hide();
                lastMode = 0;
                return;
            }

            bool wasVisible = Visible;
            bool layoutChanged = false;
            Rectangle wa = Screen.PrimaryScreen.WorkingArea;
            int w;
            int h;
            if (mode == 1)
            {
                w = Ui.S(448);
                h = Ui.S(26);
            }
            else
            {
                w = Ui.S(302);
                h = Ui.S(182);
            }
            if (w > wa.Width - Ui.S(16)) w = Math.Max(Ui.S(160), wa.Width - Ui.S(16));
            if (h > wa.Height - Ui.S(16)) h = Math.Max(Ui.S(26), wa.Height - Ui.S(16));

            // Safe corner inset: never clipped by 3000x2120 physical rounded corners
            int inset = Math.Max(Ui.S(36), Utils.ClampInt(snap.InsetPx, 24, 140));
            int corner = Utils.ClampInt(snap.Corner, 0, 3);
            int x;
            int y;
            if (corner == 0) { x = wa.Left + inset; y = wa.Top + inset; }
            else if (corner == 1) { x = wa.Right - w - inset; y = wa.Top + inset; }
            else if (corner == 2) { x = wa.Left + inset; y = wa.Bottom - h - inset; }
            else { x = wa.Right - w - inset; y = wa.Bottom - h - inset; }

            int minX = wa.Left + Ui.S(8);
            int minY = wa.Top + Ui.S(8);
            int maxX = Math.Max(minX, wa.Right - Ui.S(8) - w);
            int maxY = Math.Max(minY, wa.Bottom - Ui.S(8) - h);
            if (x < minX) x = minX;
            if (x > maxX) x = maxX;
            if (y < minY) y = minY;
            if (y > maxY) y = maxY;

            int op = Utils.ClampInt(snap.OpacityPct, 35, 100);
            if (w != lastW || h != lastH)
            {
                ClientSize = new Size(w, h);
                lastW = w;
                lastH = h;
                layoutChanged = true;
                ApplyRoundedRegion(mode);
            }
            if (x != lastX || y != lastY)
            {
                Location = new Point(x, y);
                lastX = x;
                lastY = y;
            }
            if (op != lastOpacity)
            {
                try { Opacity = op / 100.0; } catch { }
                lastOpacity = op;
            }
            if (mode != lastMode)
            {
                lastMode = mode;
                layoutChanged = true;
                ApplyRoundedRegion(mode);
            }

            // Dirty-check the rendered HUD text before invalidating.
            string key = mode + "|" + w + "x" + h
                + "|" + (snap.GpuValid ? "1" : "0") + "|" + (snap.GpuHasFreq ? "1" : "0") + "|" + (snap.GpuHasTemp ? "1" : "0")
                + "|" + snap.GpuMhz + "|" + snap.GpuTempC + "|" + snap.CpuPct + "|" + snap.RamPct
                + "|" + snap.GpuPct + "|" + snap.CpuMhz + "|" + snap.CpuTempC
                + "|" + snap.CpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "|" + snap.GpuPowerW.ToString("0.0", CultureInfo.InvariantCulture)
                + "|" + snap.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "|" + (snap.SystemPowerValid ? "1" : "0")
                + "|" + snap.CurW + "x" + snap.CurH + "@" + snap.CurHz
                + "|" + snap.BattPct + "|" + (snap.BattAc ? "1" : "0") + "|" + (snap.BattWmiOk ? "1" : "0")
                + "|" + snap.BattChargeW.ToString("0.00", CultureInfo.InvariantCulture) + "|" + snap.BattDischargeW.ToString("0.00", CultureInfo.InvariantCulture)
                + "|" + (snap.QcomOk ? "1" : "0") + "|" + snap.UsbMv + "|" + snap.UsbMw + "|" + snap.FcMode + "|" + snap.PowerMaxW + "|" + (snap.Sc8547 ? "1" : "0")
                + "|" + (snap.ChargeLimitEnable ? "1" : "0") + "|" + (snap.ChargeLimitActive ? "1" : "0")
                + "|" + (snap.ChargeLimitBypassOnce ? "1" : "0") + "|" + snap.ChargeLimitPct;
            bool contentChanged = !string.Equals(lastRenderKey, key, StringComparison.Ordinal);
            if (!Visible) Show(); // ShowWithoutActivation => zero focus steal
            if (!wasVisible || layoutChanged || contentChanged)
            {
                lastRenderKey = key;
                Invalidate();
            }
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            // Intentionally no-op: eliminates WM_ERASEBKGND erase flicker on the layered HUD.
            // Solid #0B0D12 canvas is cleared on the back-buffer at the start of OnPaint.
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            g.Clear(BackColor);
            base.OnPaint(e);
            if (lastSnap == null || lastMode <= 0) return;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

            if (lastMode == 1) PaintMiniBar(g, lastSnap);
            else PaintDetailedCard(g, lastSnap);
        }

        private static string FormatGpu(ArmouryHudSnapshot s)
        {
            if (!s.GpuValid) return "GPU --";
            StringBuilder sb = new StringBuilder("GPU ");
            if (s.GpuPct >= 0) sb.Append(s.GpuPct).Append("% ");
            if (s.GpuHasFreq) sb.Append(s.GpuMhz).Append("M");
            else sb.Append("--");
            if (s.GpuHasTemp) sb.Append(" ").Append(s.GpuTempC).Append("\u00b0C");
            sb.Append(" ").Append(s.GpuPowerW.ToString("0.0", CultureInfo.InvariantCulture)).Append("W");
            return sb.ToString();
        }

        private static string FormatCpuCompact(ArmouryHudSnapshot s)
        {
            StringBuilder sb = new StringBuilder("CPU ");
            sb.Append(s.CpuPct >= 0 ? s.CpuPct.ToString(CultureInfo.InvariantCulture) : "--").Append("%");
            if (s.CpuMhz > 0) sb.Append(" ").Append((s.CpuMhz / 1000.0).ToString("0.0", CultureInfo.InvariantCulture)).Append("G");
            sb.Append(" ").Append(s.CpuPowerW.ToString("0.0", CultureInfo.InvariantCulture)).Append("W");
            return sb.ToString();
        }

        private static string FormatSystemW(ArmouryHudSnapshot s)
        {
            return s.SystemPowerValid ? ("\u6574\u673a " + s.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W") : "\u6574\u673a --W";
        }

        private static string FormatPowerCompact(ArmouryHudSnapshot s)
        {
            if (s.QcomOk && s.UsbMw > 0u)
            {
                double w = s.UsbMw / 1000.0;
                return w.ToString("0.0", CultureInfo.InvariantCulture) + "W " + QcomPowerState.FastChargeModeLabel(s.FcMode);
            }
            if (s.BattWmiOk)
            {
                double w = s.BattAc ? s.BattChargeW : s.BattDischargeW;
                if (w > 0.05) return w.ToString("0.0", CultureInfo.InvariantCulture) + "W " + (s.BattAc ? "AC" : "DC");
            }
            return s.BattAc ? "AC" : "DC";
        }

        // v3.1.0.0 SE: full USB power line for the detailed card, e.g.
        // "9.0V \u00b7 2.8A \u00b7 25.2W (PD 9V)" or "4.6V \u00b7 2.0A \u00b7 9.4W"
        private static string FormatPowerDetailed(ArmouryHudSnapshot s)
        {
            if (s.QcomOk && (s.UsbMv > 0u || s.UsbMa > 0u || s.UsbMw > 0u))
            {
                return QcomPowerState.FormatUsbPowerSummary(s.UsbMv, s.UsbMa, s.UsbMw, s.FcMode);
            }
            if (s.BattWmiOk)
            {
                double w = s.BattAc ? s.BattChargeW : s.BattDischargeW;
                if (w > 0.05) return w.ToString("0.0", CultureInfo.InvariantCulture) + "W " + (s.BattAc ? "AC" : "DC");
            }
            return s.BattAc ? "AC" : "DC";
        }

        // v3.2.0.0 SE: live 80% battery health protection / bypass badge for HUD
        //   "旁路供电中 (80%)" / "单次直充 100%" / "80% 保护已启用" / ""
        private static string FormatChargeLimitBadge(ArmouryHudSnapshot s)
        {
            if (!s.ChargeLimitEnable && !s.ChargeLimitActive) return "";
            return QcomPowerChargeLimit.StatusBadge(
                s.ChargeLimitEnable,
                s.ChargeLimitBypassOnce,
                s.ChargeLimitActive ? 1u : 0u,
                s.ChargeLimitBypassOnce ? 1u : 0u,
                s.ChargeLimitPct);
        }

        private void PaintMiniBar(Graphics g, ArmouryHudSnapshot s)
        {
            if (Width <= 4 || Height <= 4) return;
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            float cut = ArmouryTheme.SF(6f);
            using (GraphicsPath p = ArmouryTheme.ChamferedTile(r, cut))
            {
                using (SolidBrush b = new SolidBrush(Color.FromArgb(11, 13, 18))) g.FillPath(b, p);
                using (Pen pen = new Pen(ArmouryTheme.Border, ArmouryTheme.SF(1f)))
                {
                    pen.LineJoin = LineJoin.Miter;
                    g.DrawPath(pen, p);
                }
            }
            // 2px ROG Red #E6002E left accent edge (single accent, monochrome HUD)
            using (SolidBrush ab = new SolidBrush(ArmouryTheme.Crimson))
            {
                g.FillRectangle(ab, 1f, ArmouryTheme.SF(3.5f), ArmouryTheme.SF(2f), Height - ArmouryTheme.SF(7f));
            }

            string gpuText = FormatGpu(s);
            string cpuText = FormatCpuCompact(s);
            string hzText = s.CurHz + "Hz";
            string pwrText = FormatSystemW(s);
            string battText = s.BattPct >= 0 ? (s.BattPct + "%") : "--%";
            string clBadge = FormatChargeLimitBadge(s);
            if (clBadge.Length > 0) battText = battText + " " + clBadge;
            string full = gpuText + "  |  " + cpuText + "  |  " + hzText + "  |  " + pwrText + "  |  " + battText;
            Font f = ArmouryTheme.MakeMonoFont(8.3f, true);
            RectangleF tr = new RectangleF(ArmouryTheme.SF(12f), 0f, Width - ArmouryTheme.SF(20f), Height);
            ArmouryTheme.DrawText(g, full, f, tr, ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }

        private void DrawHudRow(Graphics g, float padL, float padR, float y, float rowH, string label, string value)
        {
            // Neutral monochrome tick (no per-row rainbow dots)
            float dot = ArmouryTheme.SF(4f);
            using (SolidBrush db = new SolidBrush(ArmouryTheme.BorderHi))
            {
                g.FillEllipse(db, padL, y + (rowH - dot) / 2f, dot, dot);
            }
            ArmouryTheme.DrawText(g, label, Ui.MakeFont(7.5f, true), new RectangleF(padL + ArmouryTheme.SF(10f), y, ArmouryTheme.SF(56f), rowH), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            float vw = ArmouryTheme.SF(188f);
            ArmouryTheme.DrawText(g, value, ArmouryTheme.MakeMonoFont(8.0f, true), new RectangleF(padR - vw, y, vw, rowH), ArmouryTheme.TextMain,
                TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);
        }

        private void PaintDetailedCard(Graphics g, ArmouryHudSnapshot s)
        {
            if (Width <= 8 || Height <= 8) return;
            RectangleF r = new RectangleF(0.75f, 0.75f, Width - 1.5f, Height - 1.5f);
            float cut = ArmouryTheme.SF(10f);
            using (GraphicsPath p = ArmouryTheme.ChamferedRect(r, cut))
            {
                using (SolidBrush b = new SolidBrush(Color.FromArgb(11, 13, 18))) g.FillPath(b, p);
                using (Pen pen = new Pen(ArmouryTheme.Border, ArmouryTheme.SF(1f)))
                {
                    pen.LineJoin = LineJoin.Miter;
                    g.DrawPath(pen, p);
                }
            }
            // Thin ROG Red #E6002E left accent edge (single accent, monochrome HUD)
            using (SolidBrush ab = new SolidBrush(ArmouryTheme.Crimson))
            {
                g.FillRectangle(ab, r.X + ArmouryTheme.SF(1f), r.Y + ArmouryTheme.SF(12f), ArmouryTheme.SF(2f), Height - ArmouryTheme.SF(24f));
            }

            // Header row
            Font hf = Ui.MakeFont(7.6f, true);
            ArmouryTheme.DrawText(g, "ARMOURY HUD", hf, new RectangleF(r.X + ArmouryTheme.SF(12f), r.Y + ArmouryTheme.SF(9f), ArmouryTheme.SF(130f), ArmouryTheme.SF(18f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            ArmouryTheme.DrawText(g, "SE \u00b7 1Hz LIVE", Ui.MakeFont(6.8f, true), new RectangleF(r.Right - ArmouryTheme.SF(96f), r.Y + ArmouryTheme.SF(9f), ArmouryTheme.SF(84f), ArmouryTheme.SF(18f)), ArmouryTheme.TextSub,
                TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            using (Pen dp = new Pen(ArmouryTheme.WithAlpha(ArmouryTheme.Border, 200), ArmouryTheme.SF(1f)))
            {
                g.DrawLine(dp, r.X + ArmouryTheme.SF(12f), r.Y + ArmouryTheme.SF(30f), r.Right - ArmouryTheme.SF(12f), r.Y + ArmouryTheme.SF(30f));
            }

            float rowH = ArmouryTheme.SF(22f);
            float y = r.Y + ArmouryTheme.SF(35f);
            float padL = r.X + ArmouryTheme.SF(14f);
            float padR = r.Right - ArmouryTheme.SF(14f);

            // Row 1: GPU (v3.3.0.0 SE: % · MHz · °C · W)
            string gpuVal;
            if (!s.GpuValid) gpuVal = "--";
            else
            {
                StringBuilder sb = new StringBuilder();
                sb.Append(s.GpuPct >= 0 ? (s.GpuPct + "%") : "--%");
                sb.Append(" \u00b7 ");
                if (s.GpuHasFreq) sb.Append(s.GpuMhz).Append("MHz");
                else sb.Append("--");
                if (s.GpuHasTemp) sb.Append(" \u00b7 ").Append(s.GpuTempC).Append("\u00b0C");
                sb.Append(" \u00b7 ").Append(s.GpuPowerW.ToString("0.0", CultureInfo.InvariantCulture)).Append("W");
                gpuVal = sb.ToString();
            }
            DrawHudRow(g, padL, padR, y, rowH, "GPU", gpuVal);
            y += rowH;

            // Row 2: CPU (v3.3.0.0 SE: % · MHz · W)
            string cpu = (s.CpuPct >= 0 ? (s.CpuPct + "%") : "--%")
                + " \u00b7 " + (s.CpuMhz > 0 ? ((s.CpuMhz / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + "GHz") : "--")
                + " \u00b7 " + s.CpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W";
            DrawHudRow(g, padL, padR, y, rowH, "CPU", cpu);
            y += rowH;

            // Row 3: RAM
            string ram = s.RamPct >= 0 ? (s.RamPct + "%") : "--%";
            DrawHudRow(g, padL, padR, y, rowH, "RAM", ram);
            y += rowH;

            // Row 4: Display
            string res = (s.CurW > 0 && s.CurH > 0) ? (s.CurW + "\u00d7" + s.CurH) : "--\u00d7--";
            DrawHudRow(g, padL, padR, y, rowH, "DISP", res + " \u00b7 " + s.CurHz + "Hz");
            y += rowH;

            // Row 5: Power (v3.3.0.0 SE: real whole-system W + live USB V/A/W mode)
            string pwr = FormatSystemW(s) + " \u00b7 " + FormatPowerDetailed(s);
            DrawHudRow(g, padL, padR, y, rowH, "PWR", pwr);
            y += rowH;

            // Row 6: Battery
            string batt = s.BattPct >= 0 ? (s.BattPct + "%") : "--%";
            string battRight = batt + (s.BattAc ? " \u00b7 AC" : " \u00b7 DC");
            if (s.Sc8547 && s.QcomOk) battRight = battRight + " \u00b7 SC8547\u2713";
            string clBadge = FormatChargeLimitBadge(s);
            if (clBadge.Length > 0) battRight = battRight + " \u00b7 " + clBadge;
            DrawHudRow(g, padL, padR, y, rowH, "BATT", battRight);
        }
    }

// =========================================================================
    // 8. MODULE B: FULL ROG ARMOURY CRATE SE CONSOLE (TOP NAV + 4 PAGES)
    // =========================================================================

    internal sealed class ArmouryDashboardForm : Form
    {
        private const int WM_NCLBUTTONDOWN = 0x00A1;
        private const int HTCAPTION = 2;
        private const int HTBOTTOMRIGHT = 17;

        private readonly ControlCenterContext ctx;
        private readonly int[] HzOptions = new int[] { 60, 90, 120, 144 };
        private readonly int[] FcModes = new int[] { 1, 2, 0 };
        private readonly int[] KelvinPresets = new int[] { 5000, 4000, 3200 };

        // Chrome (top horizontal navigation bar - no left sidebar)
        private BufferedPanel headerPanel;
        private BufferedPanel resizeGrip;
        private ArmouryPillButton btnMin;
        private ArmouryPillButton btnClose;
        private ArmouryNavButton[] navButtons = new ArmouryNavButton[4];
        private Panel[] pages = new Panel[4];
        private bool syncing = false;
        private bool allowClose = false;
        private bool regionReady = false;
        private int lastRegionW = 0;
        private int lastRegionH = 0;

        private string pageTitle = "\u6982\u89c8";
        private string headHzText = "--Hz";
        private string headBattText = "--%";
        private string headPwrText = "--W";
        private string headClockText = "00:00";
        private bool headCharging = false;
        private string headerStateKey = "";   // dirty-check key for 1Hz header repaint

        // Page 0: Overview (v3.5.0.0 SE declutter: 3 unified hero telemetry cards)
        private ArmouryHeroGaugeCard[] heroCards = new ArmouryHeroGaugeCard[3];
        private ArmouryModeCard[] modeCards = new ArmouryModeCard[3];
        private ArmouryQuickToggle[] quickToggles = new ArmouryQuickToggle[8];
        private ArmouryCardPanel battCareCard;
        private ArmouryPillButton btnChargeLimitToggle;
        private ArmouryPillButton btnChargeLimitBypassOnce;
        private Label lblChargeLimitNote;
        // v3.7.6.0 SE: live profile power/cap strip + prominent one-click E-Bank card
        private ArmouryPerfLiveStrip perfStripOverview;
        private ArmouryPerfLiveStrip perfStripPage1;
        private ArmouryCardPanel ebankCard;
        private ArmouryPillButton btnEBankOverview;
        private Label lblEBankOverview;
        private ArmouryPillButton btnQuickCleanReboot;
        private ArmouryPillButton btnQuickExportStatus;

        // Page 1: Performance & Power
        private ArmourySegmentCard[] segPerf = new ArmourySegmentCard[3];
        private ArmourySegmentCard[] segFc = new ArmourySegmentCard[3];
        private ArmouryCardPanel teleCard;
        private ArmouryTelemetryStat[] teleStats = new ArmouryTelemetryStat[8];
        private Label lblTeleDetail;
        private Label lblFcStatus;
        private ArmourySegmentCard[] segHudMode = new ArmourySegmentCard[3];
        private ArmourySegmentCard[] segHudCorner = new ArmourySegmentCard[4];
        private ArmourySlider sliderHudOpacity;
        private ArmourySlider sliderHudInset;
        private Label lblHudOpacityVal;
        private Label lblHudInsetVal;
        private Label lblHudNote;

        // Page 2: Display & Audio (clean 2x2 grid; battery protection lives on Overview)
        private ArmourySegmentCard[] segHz = new ArmourySegmentCard[4];
        private ArmourySegmentCard[] segScenario = new ArmourySegmentCard[3];
        private TextBox txtScenarioWhitelist;
        private Label lblScenarioStatus;
        private ArmouryToggleSwitch togSwapLr;
        private Label lblAudioStatus;
        private ArmourySegmentCard[] segEq = new ArmourySegmentCard[4];
        private Label lblEqStatus;
        private ArmouryToggleSwitch togNight;
        private ArmourySlider sliderNight;
        private Label lblNightVal;
        private ArmourySegmentCard[] segKelvin = new ArmourySegmentCard[4];
        private Label lblNightStatus;
        private ArmourySlider sliderBright;
        private Label lblBrightVal;
        private ArmouryToggleSwitch togAutoBright;
        private Label lblBrightStatus;
        private ArmourySlider sliderVolume;
        private Label lblVolumeVal;
        private ArmouryPillButton btnVolMute;
        private Label lblVolumeStatus;
        private ArmourySegmentCard[] segDpi = new ArmourySegmentCard[3];
        private ArmouryToggleSwitch togSunset;
        private ArmourySlider sliderUltraDim;
        private Label lblUltraDimVal;
        private Label lblDpiStatus;

        // Page 3: Peripherals & System
        private Label lblPogoTitle;
        private Label lblPogoDetail;
        private Label lblBleTitle;
        private Label lblBleDetail;
        private Label lblPogoMac;
        private ArmouryToggleSwitch togAutoReconnect;
        private ArmouryToggleSwitch togKeepDesktop;
        private ArmouryToggleSwitch togTaskbar;
        private TextBox txtBtKeyword;
        private ArmouryPillButton btnScanBt;
        private Label lblTaskbarStatus;
        private Label lblTaskbarHint;
        private Label lblBootInfo;
        private ArmouryPillButton btnPowerOpenQuick;
        private ArmouryPillButton btnUefiBoot;
        private ArmouryPillButton btnCleanReboot;
        private Label lblBootNote;
        private ArmouryPillButton btnExport;
        private Label lblEBankStatus;
        private ArmouryPillButton btnEBankMode;
        private Label lblDiagInfo;
        private ArmouryPillButton btnOpenQuick;
        private ArmouryPillButton btnSaveCfg;
        private ArmouryToggleSwitch togPerApp;
        private ArmouryToggleSwitch togPerAppBypass;
        private ArmouryToggleSwitch togHotkeys;

        public ArmouryDashboardForm(ControlCenterContext context)
        {
            ctx = context;
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.CenterScreen;
            ShowInTaskbar = false;
            KeyPreview = true;
            DoubleBuffered = true;
            BackColor = ArmouryTheme.Bg;
            ForeColor = ArmouryTheme.TextMain;
            Text = "ARMOURY CRATE SE \u00b7 Caihong Control Center";
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            DoubleBuffered = true;
            Font = Ui.MakeFont(8.8f, false);
            ClientSize = new Size(Ui.S(1060), Ui.S(780));
            MinimumSize = new Size(Ui.S(1060), Ui.S(780));

            BuildTopBar();
            for (int i = 0; i < 4; i++)
            {
                BufferedPanel p = new BufferedPanel();
                p.SurfaceColor = ArmouryTheme.Bg;
                p.Location = new Point(0, Ui.S(58));
                p.Size = new Size(Ui.S(1060), Ui.S(722));
                p.Paint += delegate(object s, PaintEventArgs pe)
                {
                    Panel pp = s as Panel;
                    if (pp != null) ArmouryTheme.PaintCarbonBackdrop(pe.Graphics, new RectangleF(0f, 0f, pp.Width, pp.Height));
                };
                Controls.Add(p);
                pages[i] = p;
            }
            BuildPageOverview(pages[0]);
            BuildPagePerformance(pages[1]);
            BuildPageDisplayAudio(pages[2]);
            BuildPagePeripherals(pages[3]);

            resizeGrip = new BufferedPanel();
            resizeGrip.SurfaceColor = ArmouryTheme.Bg;
            resizeGrip.Cursor = Cursors.SizeNWSE;
            resizeGrip.Size = new Size(Ui.S(16), Ui.S(16));
            resizeGrip.MouseDown += delegate
            {
                try
                {
                    Native.ReleaseCapture();
                    Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTBOTTOMRIGHT), IntPtr.Zero);
                }
                catch { }
            };
            Controls.Add(resizeGrip);
            resizeGrip.BringToFront();

            LayoutChrome();
            SwitchPage(0);
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            ArmouryTheme.ApplyDwmFrame(Handle);
            ApplyRoundedRegion(true);
        }

        protected override void OnResize(EventArgs e)
        {
            base.OnResize(e);
            LayoutChrome();
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            // Intentionally no-op: eliminates WM_ERASEBKGND erase flicker.
            // Solid #0A0B0E canvas is cleared on the back-buffer at start of OnPaint.
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.Clear(ArmouryTheme.Bg);
            base.OnPaint(e);
        }

        protected override void OnShown(EventArgs e)
        {
            base.OnShown(e);
            try { ArmouryTheme.ApplyDwmFrame(Handle); } catch { }
            RefreshLive();
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (!allowClose)
            {
                e.Cancel = true;
                Hide();
                return;
            }
            base.OnFormClosing(e);
        }

        public void CloseForExit()
        {
            allowClose = true;
            try { if (IsHandleCreated) Close(); } catch { }
        }

        public void ShowDashboard()
        {
            if (allowClose) return;
            if (ctx != null) ctx.PokeTelemetryWorker();
            ApplyDpiLayoutOnce();
            Rectangle wa = Screen.PrimaryScreen.WorkingArea;
            int w = Ui.S(1060);
            int h = Ui.S(780);
            int maxW = Math.Max(Ui.S(860), wa.Width - Ui.S(16));
            int maxH = Math.Max(Ui.S(640), wa.Height - Ui.S(16));
            if (w > maxW) w = maxW;
            if (h > maxH) h = maxH;
            if (MinimumSize.Width > wa.Width || MinimumSize.Height > wa.Height)
            {
                MinimumSize = new Size(Math.Min(Ui.S(1060), wa.Width), Math.Min(Ui.S(780), wa.Height));
            }
            if (!Visible)
            {
                ClientSize = new Size(w, h);
                Location = new Point(wa.Left + (wa.Width - w) / 2, wa.Top + (wa.Height - h) / 2);
                ApplyRoundedRegion(true);
                Show();
            }
            try { Activate(); BringToFront(); } catch { }
            RefreshLive();
        }

        private void ApplyDpiLayoutOnce()
        {
            // Logical DIP layout was computed at startup with Ui.Scale; nothing extra required.
        }

        private void ApplyRoundedRegion(bool force)
        {
            if (Width <= 0 || Height <= 0) return;
            if (!force && regionReady && lastRegionW == Width && lastRegionH == Height) return;
            try
            {
                float cut = ArmouryTheme.SF(16f);
                using (GraphicsPath p = ArmouryTheme.ChamferedRect(new RectangleF(0f, 0f, Width, Height), cut))
                {
                    Region old = Region;
                    Region = new Region(p);
                    if (old != null) old.Dispose();
                }
                regionReady = true;
                lastRegionW = Width;
                lastRegionH = Height;
            }
            catch { }
        }

        private void LayoutChrome()
        {
            if (headerPanel == null) return;
            int w = ClientSize.Width;
            int h = ClientSize.Height;
            if (w < Ui.S(600) || h < Ui.S(400)) return;

            headerPanel.Location = new Point(0, 0);
            headerPanel.Size = new Size(w, Ui.S(58));

            for (int i = 0; i < navButtons.Length; i++)
            {
                if (navButtons[i] == null) continue;
                navButtons[i].Location = new Point(Ui.S(210 + i * 120), 0);
                navButtons[i].Size = new Size(Ui.S(120), Ui.S(58));
            }
            if (btnClose != null) btnClose.Location = new Point(w - Ui.S(14 + 30), Ui.S(14));
            if (btnMin != null) btnMin.Location = new Point(w - Ui.S(14 + 30 + 6 + 30), Ui.S(14));

            int py = Ui.S(58);
            int ph = Math.Max(Ui.S(400), h - py);
            for (int i = 0; i < pages.Length; i++)
            {
                if (pages[i] == null) continue;
                pages[i].Location = new Point(0, py);
                pages[i].Size = new Size(w, ph);
            }
            if (resizeGrip != null)
            {
                resizeGrip.Location = new Point(w - resizeGrip.Width, h - resizeGrip.Height);
                resizeGrip.BringToFront();
            }
            if (headerPanel != null) headerPanel.Invalidate();
            ApplyRoundedRegion(true);
        }

        private void BuildTopBar()
        {
            headerPanel = new BufferedPanel();
            headerPanel.SurfaceColor = ArmouryTheme.HeaderBg;
            headerPanel.Paint += delegate(object s, PaintEventArgs pe) { PaintTopBar(pe.Graphics); };
            headerPanel.MouseDown += delegate { BeginWindowDrag(); };
            Controls.Add(headerPanel);

            string[] labels = new string[] { "\u6982\u89c8", "\u6027\u80fd\u4e0e\u7535\u6e90", "\u663e\u793a\u4e0e\u97f3\u6548", "\u5916\u8bbe\u4e0e\u7cfb\u7edf" };
            ArmouryGlyph[] glyphs = new ArmouryGlyph[]
            {
                ArmouryGlyph.Grid,
                ArmouryGlyph.Gauge,
                ArmouryGlyph.Display,
                ArmouryGlyph.Keyboard
            };
            for (int i = 0; i < 4; i++)
            {
                ArmouryNavButton nb = new ArmouryNavButton();
                nb.Glyph = glyphs[i];
                nb.LabelText = labels[i];
                nb.Location = new Point(Ui.S(210 + i * 120), 0);
                nb.Size = new Size(Ui.S(120), Ui.S(58));
                int idx = i;
                nb.Click += delegate { SwitchPage(idx); };
                headerPanel.Controls.Add(nb);
                navButtons[i] = nb;
            }

            btnMin = new ArmouryPillButton();
            btnMin.Kind = ArmouryPillButton.PillKind.WindowBtn;
            btnMin.Glyph = ArmouryGlyph.Minimize;
            btnMin.Text = "";
            btnMin.Size = new Size(Ui.S(30), Ui.S(30));
            btnMin.Click += delegate { Hide(); };
            headerPanel.Controls.Add(btnMin);

            btnClose = new ArmouryPillButton();
            btnClose.Kind = ArmouryPillButton.PillKind.CloseBtn;
            btnClose.Glyph = ArmouryGlyph.Close;
            btnClose.Text = "";
            btnClose.Size = new Size(Ui.S(30), Ui.S(30));
            btnClose.Click += delegate { Hide(); };
            headerPanel.Controls.Add(btnClose);
        }

        private void PaintTopBar(Graphics g)
        {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TextRenderingHint = TextRenderingHint.ClearTypeGridFit;

            float hw = headerPanel != null ? headerPanel.Width : Width;
            float hh = headerPanel != null ? headerPanel.Height : Height;
            ArmouryTheme.PaintCarbonBackdrop(g, new RectangleF(0f, 0f, hw, hh));

            // Brand emblem: chamfered ROG crimson badge + ARMOURY CRATE + SE red chip
            RectangleF badge = new RectangleF(Ui.SF(22f), Ui.SF(15f), Ui.SF(28f), Ui.SF(28f));
            using (LinearGradientBrush lb = new LinearGradientBrush(badge, ArmouryTheme.CrimsonBright, ArmouryTheme.Crimson, LinearGradientMode.ForwardDiagonal))
            using (GraphicsPath bp = ArmouryTheme.ChamferedTile(badge, Ui.SF(7f)))
            {
                g.FillPath(lb, bp);
            }
            ArmouryTheme.DrawGlyph(g, new RectangleF(Ui.SF(29f), Ui.SF(22f), Ui.SF(14f), Ui.SF(14f)), ArmouryGlyph.Gauge, ArmouryTheme.TextMain, Ui.SF(1.8f));

            Font brandFont = ArmouryTheme.MakeDisplayFont(10.4f, true);
            string brand = "ARMOURY CRATE";
            Size bsz = ArmouryTheme.MeasureText(brand, brandFont);
            ArmouryTheme.DrawText(g, brand, brandFont, new RectangleF(Ui.SF(58f), Ui.SF(12f), bsz.Width + Ui.SF(6f), Ui.SF(22f)), ArmouryTheme.TextMain,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            float seX = Ui.SF(58f) + bsz.Width + Ui.SF(8f);
            RectangleF seRect = new RectangleF(seX, Ui.SF(18f), Ui.SF(26f), Ui.SF(16f));
            using (GraphicsPath sp = ArmouryTheme.ChamferedTile(seRect, Ui.SF(4f)))
            using (SolidBrush sb = new SolidBrush(ArmouryTheme.CrimsonBright))
            {
                g.FillPath(sb, sp);
            }
            ArmouryTheme.DrawText(g, "SE", Ui.MakeFont(7.2f, true), new RectangleF(seRect.X, seRect.Y, seRect.Width, seRect.Height), ArmouryTheme.TextMain,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            ArmouryTheme.DrawText(g, "ONEPLUS PAD PRO \u00b7 SM8650", Ui.MakeFont(6.0f, true), new RectangleF(Ui.SF(58f), Ui.SF(33f), Ui.SF(150f), Ui.SF(14f)), ArmouryTheme.TextSub,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis);

            // Real-time console status strip: 144Hz \u00b7 85% [bolt] 15.8W \u00b7 17:45
            Font sf = ArmouryTheme.MakeDisplayFont(8.8f, true);
            Size szHz = ArmouryTheme.MeasureText(headHzText, sf);
            Size szBatt = ArmouryTheme.MeasureText(headBattText, sf);
            Size szPwr = ArmouryTheme.MeasureText(headPwrText, sf);
            Size szClk = ArmouryTheme.MeasureText(headClockText, sf);
            float boltW = ArmouryTheme.SF(11f);
            float dotW = ArmouryTheme.SF(16f);
            float total = szHz.Width + dotW + szBatt.Width + ArmouryTheme.SF(5f) + boltW + ArmouryTheme.SF(5f) + szPwr.Width + dotW + szClk.Width;
            float rightLimit = (btnMin != null ? btnMin.Left : Width - Ui.SF(90f)) - Ui.SF(16f);
            float sx = rightLimit - total;
            float minX = Ui.SF(694f);
            if (sx < minX) sx = minX;
            float sy = Ui.SF(14f);
            float sh = Ui.SF(30f);
            GraphicsState clipState = g.Save();
            g.SetClip(new RectangleF(minX, 0f, Math.Max(4f, rightLimit - minX), Height));
            float cx2 = sx;
            ArmouryTheme.DrawText(g, headHzText, sf, new RectangleF(cx2, sy, szHz.Width + 2f, sh), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            cx2 += szHz.Width;
            DrawStatusDot(g, cx2 + dotW / 2f, sy + sh / 2f);
            cx2 += dotW;
            ArmouryTheme.DrawText(g, headBattText, sf, new RectangleF(cx2, sy, szBatt.Width + 2f, sh), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            cx2 += szBatt.Width + ArmouryTheme.SF(5f);
            ArmouryTheme.DrawGlyph(g, new RectangleF(cx2, sy + (sh - boltW) / 2f, boltW, boltW), ArmouryGlyph.Power, ArmouryTheme.CrimsonBright, ArmouryTheme.SF(1.6f));
            cx2 += boltW + ArmouryTheme.SF(5f);
            ArmouryTheme.DrawText(g, headPwrText, sf, new RectangleF(cx2, sy, szPwr.Width + 2f, sh), ArmouryTheme.TextMain, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            cx2 += szPwr.Width;
            DrawStatusDot(g, cx2 + dotW / 2f, sy + sh / 2f);
            cx2 += dotW;
            ArmouryTheme.DrawText(g, headClockText, sf, new RectangleF(cx2, sy, szClk.Width + 2f, sh), ArmouryTheme.TextSub, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            g.Restore(clipState);

            // Bottom hairline + crimson top notch
            using (Pen hp = new Pen(ArmouryTheme.Border, Ui.SF(1f)))
            {
                g.DrawLine(hp, 0f, hh - 1f, hw, hh - 1f);
            }
            using (SolidBrush nb = new SolidBrush(ArmouryTheme.CrimsonBright))
            {
                g.FillRectangle(nb, 0f, 0f, Ui.SF(92f), Ui.SF(2.5f));
            }
        }

        private void DrawStatusDot(Graphics g, float cx, float cy)
        {
            float d = ArmouryTheme.SF(3.5f);
            using (SolidBrush b = new SolidBrush(ArmouryTheme.BorderHi))
            {
                g.FillEllipse(b, cx - d / 2f, cy - d / 2f, d, d);
            }
        }

        private void BeginWindowDrag()
        {
            try
            {
                Native.ReleaseCapture();
                Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTCAPTION), IntPtr.Zero);
            }
            catch { }
        }

        private void SwitchPage(int idx)
        {
            idx = Utils.ClampInt(idx, 0, 3);
            for (int i = 0; i < 4; i++)
            {
                if (navButtons[i] != null) navButtons[i].Selected = (i == idx);
                if (pages[i] != null) pages[i].Visible = (i == idx);
            }
            string sub;
            if (idx == 0)
            {
                pageTitle = "\u6982\u89c8";
                sub = "\u5b9e\u65f6\u9065\u6d4b \u00b7 \u8fd0\u884c\u6a21\u5f0f \u00b7 \u5feb\u6377\u5f00\u5173";
            }
            else if (idx == 1)
            {
                pageTitle = "\u6027\u80fd\u4e0e\u7535\u6e90";
                sub = "\u8fd0\u884c\u6a21\u5f0f \u00b7 \u5b9e\u65f6\u786c\u4ef6\u9065\u6d4b \u00b7 \u5145\u7535\u7b56\u7565 \u00b7 \u76d1\u63a7\u60ac\u6d6e\u7a97";
            }
            else if (idx == 2)
            {
                pageTitle = "\u663e\u793a\u4e0e\u97f3\u6548";
                sub = "\u5237\u65b0\u7387 \u00b7 \u4eae\u5ea6 \u00b7 \u62a4\u773c\u8272\u6e29 \u00b7 \u626c\u58f0\u5668\u4e0e\u97f3\u91cf";
            }
            else
            {
                pageTitle = "\u5916\u8bbe\u4e0e\u7cfb\u7edf";
                sub = "\u952e\u76d8\u89e6\u63a7\u677f \u00b7 \u70ed\u952e\u4e0e\u81ea\u52a8\u5316 \u00b7 \u4e09\u7cfb\u7edf\u5207\u6362 \u00b7 \u8bca\u65ad\u4e0e\u914d\u7f6e";
            }
            Text = "ARMOURY CRATE SE \u00b7 " + pageTitle + " \u2014 " + sub;
            RefreshLive();
        }

        // ------------------------------------------------------------ UI helpers

        private Label AddLabel(Control parent, string text, int x, int y, int w, int h, float pt, Color color, bool bold, bool wrap)
        {
            Label l = new BufferedLabel();
            l.AutoSize = false;
            l.Location = new Point(Ui.S(x), Ui.S(y));
            l.Size = new Size(Ui.S(w), Ui.S(h));
            l.Text = text;
            l.Font = Ui.MakeFont(pt, bold);
            l.ForeColor = color;
            l.BackColor = parent.BackColor;
            l.TextAlign = ContentAlignment.MiddleLeft;
            l.UseMnemonic = false;
            l.AutoEllipsis = !wrap;
            l.Margin = new Padding(0);
            l.Padding = new Padding(0);
            parent.Controls.Add(l);
            return l;
        }

        private ArmourySectionLabel AddSection(Control parent, string text, int x, int y, int w)
        {
            ArmourySectionLabel s = new ArmourySectionLabel();
            s.Text = text;
            s.Location = new Point(Ui.S(x), Ui.S(y));
            s.Size = new Size(Ui.S(w), Ui.S(22));
            parent.Controls.Add(s);
            return s;
        }

        private ArmouryCardPanel AddCard(Control page, string title, string subtitle, int x, int y, int w, int h, Color accent, bool anchorRight)
        {
            ArmouryCardPanel c = new ArmouryCardPanel();
            c.Title = title;
            c.Subtitle = subtitle;
            c.AccentColor = accent;
            c.Location = new Point(Ui.S(x), Ui.S(y));
            c.Size = new Size(Ui.S(w), Ui.S(h));
            if (anchorRight) c.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            page.Controls.Add(c);
            return c;
        }

        private ArmourySegmentCard AddSegCard(Control parent, string title, string desc, string tag, Color accent, int x, int y, int w, int h, bool compact, bool anchorRight, EventHandler onClick)
        {
            ArmourySegmentCard c = new ArmourySegmentCard();
            c.Title = title;
            c.Description = desc;
            c.TagText = tag;
            c.AccentColor = accent;
            c.Compact = compact;
            c.Location = new Point(Ui.S(x), Ui.S(y));
            c.Size = new Size(Ui.S(w), Ui.S(h));
            if (anchorRight) c.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            if (onClick != null) c.Click += onClick;
            parent.Controls.Add(c);
            return c;
        }

        private ArmouryToggleSwitch AddSwitch(Control parent, int x, int y, Color accent, EventHandler onChanged)
        {
            ArmouryToggleSwitch t = new ArmouryToggleSwitch();
            t.AccentColor = accent;
            t.Location = new Point(Ui.S(x), Ui.S(y));
            t.Size = new Size(Ui.S(48), Ui.S(26));
            if (onChanged != null) t.CheckedChanged += onChanged;
            parent.Controls.Add(t);
            return t;
        }

        private ArmourySlider AddSlider(Control parent, int x, int y, int w, int min, int max, int step, int value, Color accent, EventHandler onChanged)
        {
            ArmourySlider s = new ArmourySlider();
            s.Minimum = min;
            s.Maximum = max;
            s.Step = step;
            s.AccentColor = accent;
            s.Location = new Point(Ui.S(x), Ui.S(y));
            s.Size = new Size(Ui.S(w), Ui.S(28));
            s.SetValueSilent(value);
            if (onChanged != null) s.ValueChanged += onChanged;
            parent.Controls.Add(s);
            return s;
        }

        private ArmouryTelemetryStat AddStat(Control parent, string label, string unit, Color accent, int x, int y, int w, int h, bool anchorRight)
        {
            ArmouryTelemetryStat st = new ArmouryTelemetryStat();
            st.Label = label;
            st.Value = "--";
            st.Unit = unit;
            st.AccentColor = accent;
            st.Location = new Point(Ui.S(x), Ui.S(y));
            st.Size = new Size(Ui.S(w), Ui.S(h));
            if (anchorRight) st.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            parent.Controls.Add(st);
            return st;
        }

        private ArmouryPillButton AddPill(Control parent, string text, ArmouryGlyph glyph, ArmouryPillButton.PillKind kind, float pt, int x, int y, int w, int h, bool anchorRight, EventHandler onClick)
        {
            ArmouryPillButton b = new ArmouryPillButton();
            b.Kind = kind;
            b.Glyph = glyph;
            b.Text = text;
            b.Font = Ui.MakeFont(pt, true);
            b.Location = new Point(Ui.S(x), Ui.S(y));
            b.Size = new Size(Ui.S(w), Ui.S(h));
            if (anchorRight) b.Anchor = AnchorStyles.Top | AnchorStyles.Right;
            if (onClick != null) b.Click += onClick;
            parent.Controls.Add(b);
            return b;
        }

        // ------------------------------------------------------------ Page 0: Overview

        private void BuildPageOverview(Panel p)
        {
            // Band 1 (y=14, h=92): 3 clean Operating Mode cards
            string[] modeTitles = new string[] { "\u9759\u97f3 \u7701\u7535", "\u6027\u80fd \u5747\u8861", "\u589e\u5f3a \u72c2\u66b4" };
            string[] modeSubs = new string[]
            {
                ArmouryPerfPolicy.ModeSubtitle(0),
                ArmouryPerfPolicy.ModeSubtitle(1),
                ArmouryPerfPolicy.ModeSubtitle(2)
            };
            ArmouryGlyph[] modeGlyphs = new ArmouryGlyph[] { ArmouryGlyph.Moon, ArmouryGlyph.Gauge, ArmouryGlyph.Power };
            for (int i = 0; i < 3; i++)
            {
                ArmouryModeCard mc = new ArmouryModeCard();
                mc.Title = modeTitles[i];
                mc.SubTitle = modeSubs[i];
                mc.Glyph = modeGlyphs[i];
                mc.AccentColor = ArmouryTheme.CrimsonBright;
                mc.Location = new Point(Ui.S(28 + i * 340), Ui.S(14));
                mc.Size = new Size(Ui.S(324), Ui.S(92));
                int prof = i;
                mc.Click += delegate
                {
                    if (ctx != null) ctx.SetPerfProfile(prof);
                    RefreshLive();
                };
                p.Controls.Add(mc);
                modeCards[i] = mc;
            }

            // v3.7.6.0 SE: live profile power + CPU/GPU frequency cap strip directly below
            // the 省电 / 均衡 / 性能 selector (y=112, h=36, full 1004 width).
            perfStripOverview = new ArmouryPerfLiveStrip();
            perfStripOverview.Location = new Point(Ui.S(28), Ui.S(112));
            perfStripOverview.Size = new Size(Ui.S(1004), Ui.S(36));
            perfStripOverview.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            perfStripOverview.AccentColor = ArmouryTheme.CrimsonBright;
            p.Controls.Add(perfStripOverview);

            // Band 2 (y=156, h=144): 3 unified Telemetry Hero cards (CPU / GPU / Battery & Power)
            string[] heroTitles = new string[] { "CPU \u5904\u7406\u5668", "GPU Adreno 750", "\u7535\u6c60\u4e0e\u4f9b\u7535" };
            ArmouryGlyph[] heroGlyphs = new ArmouryGlyph[] { ArmouryGlyph.Gauge, ArmouryGlyph.Chip, ArmouryGlyph.Battery };
            Color[] heroAccents = new Color[] { ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright };
            for (int i = 0; i < 3; i++)
            {
                ArmouryHeroGaugeCard h = new ArmouryHeroGaugeCard();
                h.Title = heroTitles[i];
                h.Glyph = heroGlyphs[i];
                h.AccentColor = heroAccents[i];
                h.Location = new Point(Ui.S(28 + i * 340), Ui.S(156));
                h.Size = new Size(Ui.S(324), Ui.S(144));
                p.Controls.Add(h);
                heroCards[i] = h;
            }

            // Band 3 (y=282, h=114): 2 equal-width cards (492px each, gap 20px)
            // Left: 80% battery health protection / bypass charging
            battCareCard = AddCard(p,
                "80% \u7535\u6c60\u5065\u5eb7\u4fdd\u62a4",
                "\u8fbe\u5230 80% \u81ea\u52a8\u65c1\u8def\u76f4\u4f9b\uff0c\u5ef6\u957f\u7535\u6c60\u5bff\u547d",
                28, 310, 492, 114, ArmouryTheme.CrimsonBright, false);
            battCareCard.BadgeText = "\u672a\u542f\u7528";
            btnChargeLimitToggle = AddPill(battCareCard, "80% \u65c1\u8def\u4fdd\u62a4", ArmouryGlyph.Battery, ArmouryPillButton.PillKind.Normal, 9.0f, 16, 51, 224, 40, false, delegate
            {
                if (ctx != null) ctx.ToggleChargeLimitEnabled();
                RefreshLive();
            });
            btnChargeLimitBypassOnce = AddPill(battCareCard, "\u5355\u6b21\u5145\u81f3 100%", ArmouryGlyph.Power, ArmouryPillButton.PillKind.Normal, 9.0f, 252, 51, 224, 40, false, delegate
            {
                if (ctx != null) ctx.ToggleChargeLimitBypassOnce();
                RefreshLive();
            });
            lblChargeLimitNote = AddLabel(battCareCard,
                "\u672c\u6b21\u63d2\u7535\u5145\u81f3 100%\uff0c\u62d4\u7ebf\u540e\u81ea\u52a8\u6062\u590d 80% \u65c1\u8def\u4fdd\u62a4",
                16, 93, 460, 17, 7.0f, ArmouryTheme.TextSub, false, false);

            // Right: 系统电源与诊断快捷操作（不提供跨系统一键切换）
            ArmouryCardPanel quickPowerCard = AddCard(p,
                "\u7cfb\u7edf\u7535\u6e90\u4e0e\u8bca\u65ad",
                "\u5e38\u89c4 Windows \u91cd\u542f\u4e0e\u72b6\u6001\u62a5\u544a\u5bfc\u51fa",
                540, 310, 492, 114, ArmouryTheme.CrimsonBright, true);
            btnQuickCleanReboot = AddPill(quickPowerCard, "\u6e05\u7406\u5e76\u91cd\u542f", ArmouryGlyph.Power, ArmouryPillButton.PillKind.Normal, 9.0f, 16, 54, 222, 44, false, delegate
            {
                if (ctx != null) ctx.ConfirmReboot();
            });
            btnQuickExportStatus = AddPill(quickPowerCard, "\u5bfc\u51fa\u72b6\u6001\u62a5\u544a", ArmouryGlyph.Export, ArmouryPillButton.PillKind.Normal, 9.0f, 254, 54, 222, 44, false, delegate
            {
                if (ctx != null) ctx.ExportStatusReport();
            });

            // Band 4 (y=434, h=160): \u5feb\u6377\u5f00\u5173 section label + 2x4 ArmouryQuickToggle (240x58, gap 14x12)
            AddSection(p, "\u5feb\u6377\u5f00\u5173", 28, 434, 400);

            string[] qTitles = new string[]
            {
                "\u667a\u80fd\u5237\u65b0\u7387", "\u81ea\u52a8\u4eae\u5ea6", "180\u00b0 \u58f0\u9053\u7ffb\u8f6c", "\u7f51\u94f6\u529e\u516c\u6a21\u5f0f",
                "\u81ea\u52a8\u65cb\u8f6c", "\u5b9e\u65f6\u76d1\u63a7 HUD", "80% \u7535\u6c60\u4fdd\u62a4", "\u62a4\u773c\u8272\u6e29"
            };
            ArmouryGlyph[] qGlyphs = new ArmouryGlyph[]
            {
                ArmouryGlyph.Monitor, ArmouryGlyph.Sun, ArmouryGlyph.Swap, ArmouryGlyph.Shield,
                ArmouryGlyph.Rotate, ArmouryGlyph.Hud, ArmouryGlyph.Battery, ArmouryGlyph.Moon
            };
            Color[] qAccents = new Color[]
            {
                ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright,
                ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright
            };
            for (int i = 0; i < 8; i++)
            {
                ArmouryQuickToggle qt = new ArmouryQuickToggle();
                qt.Title = qTitles[i];
                qt.Glyph = qGlyphs[i];
                qt.AccentColor = qAccents[i];
                int col = i % 4;
                int row = i / 4;
                qt.Location = new Point(Ui.S(28 + col * 254), Ui.S(460 + row * 70));
                qt.Size = new Size(Ui.S(240), Ui.S(58));
                int qidx = i;
                qt.Click += delegate { OnQuickToggleClick(qidx); };
                p.Controls.Add(qt);
                quickToggles[i] = qt;
            }

            // v3.7.6.0 SE: prominent full-width 一键网银模式 card on the main dashboard
            // (y=600, h=96; below quick toggles, inside the 722dp page area).
            ebankCard = AddCard(p,
                "\u4e00\u952e\u7f51\u94f6\u6a21\u5f0f",
                "\u519c\u884c \u00b7 \u5de5\u884c \u00b7 \u90ae\u50a8 U \u76fe \u00b7 Edge IE \u517c\u5bb9 \u00b7 \u7ba1\u7406\u5458\u81ea\u68c0",
                28, 600, 1004, 96, ArmouryTheme.CrimsonBright, true);
            ebankCard.BadgeText = "\u5df2\u4f11\u7720\u7701\u7535";
            btnEBankOverview = AddPill(ebankCard, "\u4e00\u952e\u5f00\u542f\u7f51\u94f6\u6a21\u5f0f", ArmouryGlyph.Shield, ArmouryPillButton.PillKind.Accent, 9.6f, 16, 52, 320, 36, false, delegate
            {
                if (ctx != null) ctx.ToggleEBankMode();
                RefreshLive();
            });
            lblEBankOverview = AddLabel(ebankCard,
                "\u670d\u52a1 \u5df2\u4f11\u7720\u7701\u7535 \u00b7 U \u76fe\uff1a\u672a\u63d2 U \u76fe \u00b7 \u7ba1\u7406\u5458\u81ea\u68c0\u4e2d\u2026",
                354, 48, 632, 44, 7.8f, ArmouryTheme.TextSub, false, true);
        }

        private void OnQuickToggleClick(int idx)
        {
            if (ctx == null) return;
            AppConfig cfg = ctx.Config;
            if (idx == 0) ctx.CycleScenarioRefreshMode();
            else if (idx == 1) ctx.SetAutoBrightnessEnabled(!cfg.AutoBrightnessEnabled);
            else if (idx == 2) ctx.SetAutoSwapAudio(!cfg.AutoSwapAudioOn180);
            else if (idx == 3) ctx.ToggleEBankMode();
            else if (idx == 4) ctx.ToggleAutoRotate();
            else if (idx == 5) ctx.CycleMonitorHudMode();
            else if (idx == 6) ctx.ToggleChargeLimitEnabled();
            else if (idx == 7) ctx.SetNightLightEnabled(!cfg.NightLightEnabled);
            RefreshLive();
        }

        // ------------------------------------------------------------ Page 1: Performance & Power

        private void BuildPagePerformance(Panel p)
        {
            AddSection(p, "\u8fd0\u884c\u6a21\u5f0f", 28, 14, 400);
            string[] perfDescs = new string[]
            {
                "X4 \u22641.8G \u00b7 \u7eed\u822a\u4f18\u5148 \u00b7 \u4f4e\u6e29\u9759\u97f3",
                "X4 \u22642.8G \u00b7 \u65e5\u5e38\u5747\u8861 \u00b7 \u667a\u80fd\u8c03\u5ea6",
                "X4 3.3G \u00b7 GPU 903MHz \u00b7 \u6ee1\u8840\u6027\u80fd"
            };
            for (int i = 0; i < 3; i++)
            {
                int prof = i;
                segPerf[i] = AddSegCard(p, ArmouryPerfPolicy.CardTitle(i), perfDescs[i], ArmouryPerfPolicy.Tag(i), ArmouryTheme.CrimsonBright, 28 + i * 340, 40, 324, 88, false, false, delegate
                {
                    if (ctx != null) ctx.SetPerfProfile(prof);
                    RefreshLive();
                });
            }

            // v3.7.6.0 SE: live profile power + CPU/GPU cap strip directly below the selector
            perfStripPage1 = new ArmouryPerfLiveStrip();
            perfStripPage1.Location = new Point(Ui.S(28), Ui.S(138));
            perfStripPage1.Size = new Size(Ui.S(1004), Ui.S(36));
            perfStripPage1.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            perfStripPage1.AccentColor = ArmouryTheme.CrimsonBright;
            p.Controls.Add(perfStripPage1);

            // Unified live hardware telemetry grid: CPU / GPU / \u6574\u673a\u529f\u8017 / \u7535\u6c60 / \u5feb\u5145\u7535\u538b\u7535\u6d41
            AddSection(p, "\u5b9e\u65f6\u786c\u4ef6\u9065\u6d4b", 28, 186, 400);
            teleCard = AddCard(p, "\u5b9e\u65f6\u786c\u4ef6\u9065\u6d4b", "CPU \u00b7 GPU \u00b7 \u6574\u673a\u529f\u8017 \u00b7 \u7535\u6c60 \u00b7 \u5feb\u5145\u7535\u538b\u7535\u6d41", 28, 214, 1004, 226, ArmouryTheme.CrimsonBright, false);
            string[] statLabels = new string[] { "CPU \u4f7f\u7528\u7387", "GPU \u4f7f\u7528\u7387", "\u6574\u673a\u529f\u8017", "\u7535\u6c60\u7535\u91cf", "\u5feb\u5145\u7535\u538b", "\u5feb\u5145\u7535\u6d41", "\u5145\u7535\u529f\u7387", "\u7535\u6c60\u6e29\u5ea6" };
            string[] statUnits = new string[] { "", "", "W", "%", "V", "A", "W", "\u00b0C" };
            Color[] statAccents = new Color[]
            {
                ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright,
                ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright
            };
            for (int i = 0; i < 8; i++)
            {
                int col = i % 4;
                int row = i / 4;
                teleStats[i] = AddStat(teleCard, statLabels[i], statUnits[i], statAccents[i], 16 + col * 246, 46 + row * 76, 234, 66, false);
            }
            lblTeleDetail = AddLabel(teleCard, "", 16, 196, 972, 22, 7.2f, ArmouryTheme.TextSub, false, false);

            // Bottom left: \u5145\u7535\u529f\u7387\u7b56\u7565 (\u81ea\u52a8 27W / \u5747\u8861 18W / \u4fdd\u5b88 5V)
            ArmouryCardPanel fcCard = AddCard(p, "\u5145\u7535\u529f\u7387\u7b56\u7565", "\u81ea\u52a8 27W \u00b7 \u5747\u8861 18W \u00b7 \u4fdd\u5b88 5V\uff0c\u6309\u573a\u666f\u9009\u62e9\u5feb\u5145\u4e0a\u9650", 28, 456, 492, 206, ArmouryTheme.CrimsonBright, false);
            string[] fcTitles = new string[] { "\u81ea\u52a8 27W", "\u5747\u8861 18W", "\u4fdd\u5b88 5V" };
            string[] fcDescs = new string[]
            {
                "PD/QC \u6ee1\u8840\u5feb\u5145 \u00b7 \u6700\u9ad8 27W",
                "9V/2A \u4e0a\u9650 \u00b7 \u66f4\u4f4e\u6e29\u66f4\u6e29\u548c",
                "\u5173\u95ed\u5347\u538b \u00b7 \u4ec5 5V \u6807\u51c6\u6162\u5145"
            };
            string[] fcTags = new string[] { "", "", "" };
            Color[] fcAccents = new Color[] { ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright, ArmouryTheme.CrimsonBright };
            for (int i = 0; i < 3; i++)
            {
                int mode = FcModes[i];
                segFc[i] = AddSegCard(fcCard, fcTitles[i], fcDescs[i], fcTags[i], fcAccents[i], 16 + i * 157, 54, 146, 100, false, false, delegate
                {
                    if (ctx != null) ctx.SetFastChargePolicy(mode);
                    RefreshLive();
                });
            }
            lblFcStatus = AddLabel(fcCard, "", 16, 164, 460, 28, 7.3f, ArmouryTheme.TextSub, false, true);

            // Bottom right: \u5b9e\u65f6\u76d1\u63a7\u60ac\u6d6e\u7a97 HUD (\u5173\u95ed / \u8ff7\u4f60\u6761 / \u8be6\u7ec6\u5361\u7247)
            ArmouryCardPanel hudCard = AddCard(p, "\u5b9e\u65f6\u76d1\u63a7\u60ac\u6d6e\u7a97 HUD", "\u6d6e\u7a97\u6a21\u5f0f \u00b7 \u505c\u9760\u89d2\u843d \u00b7 \u900f\u660e\u5ea6 \u00b7 \u5b89\u5168\u5185\u7f29", 540, 456, 492, 206, ArmouryTheme.CrimsonBright, true);
            string[] hmTitles = new string[] { "\u5173\u95ed", "\u8ff7\u4f60\u6761", "\u8be6\u7ec6\u5361\u7247" };
            for (int i = 0; i < 3; i++)
            {
                int mode = i;
                segHudMode[i] = AddSegCard(hudCard, hmTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 157, 52, 146, 40, true, false, delegate
                {
                    if (ctx != null) ctx.SetMonitorHudMode(mode);
                    RefreshLive();
                });
            }
            string[] cornerTitles = new string[] { "\u5de6\u4e0a", "\u53f3\u4e0a", "\u5de6\u4e0b", "\u53f3\u4e0b" };
            for (int i = 0; i < 4; i++)
            {
                int corner = i;
                segHudCorner[i] = AddSegCard(hudCard, cornerTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 117, 100, 109, 38, true, false, delegate
                {
                    if (ctx != null) ctx.SetMonitorHudCorner(corner);
                    RefreshLive();
                });
            }
            AddLabel(hudCard, "\u4e0d\u900f\u660e\u5ea6", 16, 148, 60, 24, 7.4f, ArmouryTheme.TextMain, false, false);
            sliderHudOpacity = AddSlider(hudCard, 76, 144, 130, 35, 100, 1, 90, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                lblHudOpacityVal.Text = sliderHudOpacity.Value + "%";
                ctx.SetMonitorHudOpacity(sliderHudOpacity.Value);
            });
            lblHudOpacityVal = AddLabel(hudCard, "90%", 210, 148, 44, 24, 7.4f, ArmouryTheme.TextMain, true, false);
            AddLabel(hudCard, "\u5b89\u5168\u5185\u7f29", 262, 148, 60, 24, 7.4f, ArmouryTheme.TextMain, false, false);
            sliderHudInset = AddSlider(hudCard, 326, 144, 106, 24, 140, 2, 36, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                lblHudInsetVal.Text = sliderHudInset.Value + " px";
                ctx.SetMonitorHudInsetPx(sliderHudInset.Value);
            });
            lblHudInsetVal = AddLabel(hudCard, "36 px", 436, 148, 40, 24, 7.4f, ArmouryTheme.TextMain, true, false);
            lblHudNote = AddLabel(hudCard, "HUD \u5b9e\u65f6\u6e32\u67d3 \u00b7 \u5b89\u5168\u5185\u7f29\u9ed8\u8ba4 36px", 16, 178, 460, 20, 7.0f, ArmouryTheme.TextSub, false, false);
        }

        // ------------------------------------------------------------ Page 2: Display & Audio

        private void BuildPageDisplayAudio(Panel p)
        {
            // Clean 2x2 grid: left x=28 w=492, right x=540 w=492, top y=16 h=300, bottom y=332 h=300
            // Left Top: \u5237\u65b0\u7387\u4e0e\u667a\u80fd\u53d8\u9891
            ArmouryCardPanel refreshCard = AddCard(p, "\u5237\u65b0\u7387\u4e0e\u667a\u80fd\u53d8\u9891", "60 / 90 / 120 / 144Hz \u00b7 \u667a\u80fd\u573a\u666f\u53d8\u9891", 28, 16, 492, 300, ArmouryTheme.CrimsonBright, false);
            for (int i = 0; i < 4; i++)
            {
                int hz = HzOptions[i];
                segHz[i] = AddSegCard(refreshCard, hz + " Hz", "", "", ArmouryTheme.CrimsonBright, 16 + i * 117, 50, 109, 42, true, false, delegate
                {
                    if (ctx != null) ctx.ApplyManualHz(hz);
                    RefreshLive();
                });
            }
            AddLabel(refreshCard, "\u573a\u666f\u667a\u80fd\u5237\u65b0\u7387", 16, 100, 320, 20, 7.6f, ArmouryTheme.TextMain, false, false);
            string[] scTitles = new string[] { "\u5173\u95ed", "\u7701\u7535\u53d8\u9891", "\u6d41\u7545\u53d8\u9891" };
            for (int i = 0; i < 3; i++)
            {
                int mode = i;
                segScenario[i] = AddSegCard(refreshCard, scTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 157, 122, 146, 42, true, false, delegate
                {
                    if (ctx != null) ctx.SetScenarioRefreshMode(mode);
                    RefreshLive();
                });
            }
            AddLabel(refreshCard, "\u6e38\u620f\u767d\u540d\u5355", 16, 172, 76, 24, 7.4f, ArmouryTheme.TextMain, false, false);
            txtScenarioWhitelist = new TextBox();
            txtScenarioWhitelist.Location = new Point(Ui.S(96), Ui.S(170));
            txtScenarioWhitelist.Size = new Size(Ui.S(380), Ui.S(26));
            txtScenarioWhitelist.BorderStyle = BorderStyle.FixedSingle;
            txtScenarioWhitelist.BackColor = Color.FromArgb(16, 18, 25);
            txtScenarioWhitelist.ForeColor = ArmouryTheme.TextMain;
            txtScenarioWhitelist.Font = Ui.MakeFont(7.4f, false);
            txtScenarioWhitelist.Leave += delegate
            {
                if (!syncing && ctx != null)
                {
                    ctx.SetScenarioGameWhitelist(txtScenarioWhitelist.Text);
                    RefreshLive();
                }
            };
            txtScenarioWhitelist.KeyDown += delegate(object s, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Enter)
                {
                    e.SuppressKeyPress = true;
                    if (ctx != null)
                    {
                        ctx.SetScenarioGameWhitelist(txtScenarioWhitelist.Text);
                        RefreshLive();
                    }
                }
            };
            refreshCard.Controls.Add(txtScenarioWhitelist);
            lblScenarioStatus = AddLabel(refreshCard, "", 16, 200, 460, 88, 7.1f, ArmouryTheme.TextSub, false, true);

            // Left Bottom: \u97f3\u9891\u4e0e\u626c\u58f0\u5668 EQ (180\u00b0 flip + EQ presets + volume slider + mute pill in ONE card)
            ArmouryCardPanel audioCard = AddCard(p, "\u97f3\u9891\u4e0e\u626c\u58f0\u5668 EQ", "6 \u626c\u58f0\u5668 \u00b7 180\u00b0 \u58f0\u9053\u7ffb\u8f6c \u00b7 \u5747\u8861 / \u4eba\u58f0 / \u5f71\u97f3 / \u591c\u95f4", 28, 332, 492, 300, ArmouryTheme.CrimsonBright, false);
            AddLabel(audioCard, "\u58f0\u9053\u968f\u5c4f\u7ffb\u8f6c (180\u00b0)", 16, 50, 300, 26, 8.6f, ArmouryTheme.TextMain, false, false);
            togSwapLr = AddSwitch(audioCard, 428, 51, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetAutoSwapAudio(togSwapLr.Checked);
                RefreshLive();
            });
            lblAudioStatus = AddLabel(audioCard, "", 16, 78, 460, 20, 7.2f, ArmouryTheme.TextSub, false, false);
            string[] eqTitles = new string[] { "\u5747\u8861", "\u4eba\u58f0", "\u5f71\u97f3", "\u591c\u95f4" };
            for (int i = 0; i < 4; i++)
            {
                int preset = i;
                segEq[i] = AddSegCard(audioCard, eqTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 117, 104, 109, 42, true, false, delegate
                {
                    if (ctx != null) ctx.SetEqPreset(preset);
                    RefreshLive();
                });
            }
            lblEqStatus = AddLabel(audioCard, "", 16, 152, 460, 34, 7.1f, ArmouryTheme.TextSub, false, true);
            AddLabel(audioCard, "\u4e3b\u97f3\u91cf", 16, 196, 56, 26, 8.6f, ArmouryTheme.TextMain, false, false);
            sliderVolume = AddSlider(audioCard, 76, 194, 240, 0, 100, 5, 65, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                lblVolumeVal.Text = sliderVolume.Value + "%";
                ctx.SetVolumePct(sliderVolume.Value);
            });
            lblVolumeVal = AddLabel(audioCard, "65%", 320, 196, 50, 26, 8.4f, ArmouryTheme.TextMain, true, false);
            btnVolMute = AddPill(audioCard, "\u9759\u97f3", ArmouryGlyph.VolumeMute, ArmouryPillButton.PillKind.Normal, 8.4f, 386, 192, 90, 36, false, delegate
            {
                if (ctx != null) ctx.ToggleVolumeMute();
                RefreshLive();
            });
            lblVolumeStatus = AddLabel(audioCard, "", 16, 240, 460, 40, 7.1f, ArmouryTheme.TextSub, false, true);

            // Right Top: \u4eae\u5ea6\u4e0e\u663e\u793a\u7f29\u653e
            ArmouryCardPanel brightCard = AddCard(p, "\u4eae\u5ea6\u4e0e\u663e\u793a\u7f29\u653e", "\u5c4f\u5e55\u4eae\u5ea6 \u00b7 \u81ea\u52a8\u611f\u5149 \u00b7 \u663e\u793a\u7f29\u653e 175% / 200% / 225%", 540, 16, 492, 300, ArmouryTheme.CrimsonBright, true);
            AddLabel(brightCard, "\u4eae\u5ea6", 16, 58, 44, 26, 8.6f, ArmouryTheme.TextMain, false, false);
            sliderBright = AddSlider(brightCard, 64, 54, 340, 5, 100, 1, 50, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                lblBrightVal.Text = sliderBright.Value + "%";
                ctx.SetManualBrightnessFromUser(sliderBright.Value);
            });
            lblBrightVal = AddLabel(brightCard, "50%", 408, 58, 68, 26, 8.4f, ArmouryTheme.TextMain, true, false);
            AddLabel(brightCard, "\u81ea\u52a8\u4eae\u5ea6 (\u73af\u5883\u5149)", 16, 96, 320, 26, 8.6f, ArmouryTheme.TextMain, false, false);
            togAutoBright = AddSwitch(brightCard, 428, 95, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetAutoBrightnessEnabled(togAutoBright.Checked);
                RefreshLive();
            });
            lblBrightStatus = AddLabel(brightCard, "", 16, 128, 460, 24, 7.2f, ArmouryTheme.TextSub, false, false);
            AddLabel(brightCard, "\u663e\u793a\u7f29\u653e\u9884\u8bbe (DPI)", 16, 168, 300, 20, 7.6f, ArmouryTheme.TextMain, false, false);
            string[] dpiTitles = new string[] { "175% \u529e\u516c\u591a\u7a97", "200% \u65e5\u7528\u5747\u8861", "225% \u7eaf\u89e6\u63a7\u62a4\u773c" };
            for (int i = 0; i < 3; i++)
            {
                int pct = i == 0 ? 175 : (i == 1 ? 200 : 225);
                segDpi[i] = AddSegCard(brightCard, dpiTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 157, 192, 146, 46, true, false, delegate
                {
                    if (ctx == null) return;
                    ctx.SetDpiPreset(pct);
                    RefreshLive();
                });
            }
            lblDpiStatus = AddLabel(brightCard, "", 16, 248, 460, 44, 7.1f, ArmouryTheme.TextSub, false, true);

            // Right Bottom: \u62a4\u773c\u8272\u6e29\u4e0e\u591c\u95f4\u6a21\u5f0f
            ArmouryCardPanel nightCard = AddCard(p, "\u62a4\u773c\u8272\u6e29\u4e0e\u591c\u95f4\u6a21\u5f0f", "\u786c\u4ef6\u8272\u6e29 \u00b7 \u65e5\u843d\u81ea\u52a8\u6696\u8272 \u00b7 \u591c\u95f4\u8d85\u6697\u906e\u7f69", 540, 332, 492, 300, ArmouryTheme.CrimsonBright, true);
            AddLabel(nightCard, "\u542f\u7528\u786c\u4ef6\u8272\u6e29", 16, 54, 320, 26, 8.6f, ArmouryTheme.TextMain, false, false);
            togNight = AddSwitch(nightCard, 428, 53, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetNightLightEnabled(togNight.Checked);
                RefreshLive();
            });
            AddLabel(nightCard, "\u8272\u6e29", 16, 94, 40, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            sliderNight = AddSlider(nightCard, 58, 90, 290, 3500, 7500, 100, 6500, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                int v = sliderNight.Value;
                lblNightVal.Text = v + "K";
                if (!ctx.Config.NightLightEnabled) ctx.SetPresetKelvin(v);
                else ctx.SetKelvinFromSlider(v);
            });
            lblNightVal = AddLabel(nightCard, "6500K", 352, 94, 116, 26, 8.4f, ArmouryTheme.TextMain, true, false);
            string[] kelvinTitles = new string[] { "6500K \u6807\u51c6", "6800K \u5f71\u9662", "4500K \u62a4\u773c", "3500K \u6df1\u591c" };
            for (int i = 0; i < 4; i++)
            {
                int idx = i;
                segKelvin[i] = AddSegCard(nightCard, kelvinTitles[i], "", "", ArmouryTheme.CrimsonBright, 16 + i * 117, 126, 109, 42, true, false, delegate
                {
                    if (ctx == null) return;
                    if (idx == 3) ctx.SetPresetKelvin(3500);
                    else ctx.SetColorPreset(idx);
                    RefreshLive();
                });
            }
            AddLabel(nightCard, "\u65e5\u843d\u81ea\u52a8\u6696\u8272", 16, 184, 320, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            togSunset = AddSwitch(nightCard, 428, 183, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetSunsetAutoWarmEnabled(togSunset.Checked);
                RefreshLive();
            });
            AddLabel(nightCard, "\u591c\u95f4\u8d85\u6697", 16, 218, 70, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            sliderUltraDim = AddSlider(nightCard, 88, 214, 280, 0, 65, 5, 0, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                int v = sliderUltraDim.Value;
                lblUltraDimVal.Text = v + "%";
                ctx.SetNightUltraDimPct(v);
            });
            lblUltraDimVal = AddLabel(nightCard, "0%", 372, 218, 104, 26, 8.4f, ArmouryTheme.TextMain, true, false);
            lblNightStatus = AddLabel(nightCard, "", 16, 250, 460, 44, 7.0f, ArmouryTheme.TextSub, false, true);
        }

        // ------------------------------------------------------------ Page 3: Peripherals & System

        private void BuildPagePeripherals(Panel p)
        {
            // Clean 2x2 grid: left x=28 w=492, right x=540 w=492, top y=16 h=356, bottom y=388 h=268

            // Left Top: \u78c1\u5438\u952e\u76d8\u4e0e\u84dd\u7259\u89e6\u63a7\u677f
            ArmouryCardPanel pogoCard = AddCard(p, "\u78c1\u5438\u952e\u76d8\u4e0e\u84dd\u7259\u89e6\u63a7\u677f", "\u78c1\u5438\u952e\u76d8\u72b6\u6001 \u00b7 \u84dd\u7259\u89e6\u63a7\u677f\u6865\u63a5 \u00b7 \u81ea\u52a8\u56de\u8fde", 28, 16, 492, 356, ArmouryTheme.CrimsonBright, false);
            lblPogoTitle = AddLabel(pogoCard, "\u78c1\u5438\u952e\u76d8\uff1a\u68c0\u6d4b\u4e2d\u2026", 16, 44, 460, 22, 8.8f, ArmouryTheme.TextMain, true, false);
            lblPogoDetail = AddLabel(pogoCard, "", 16, 66, 460, 18, 7.1f, ArmouryTheme.TextSub, false, false);
            lblBleTitle = AddLabel(pogoCard, "\u84dd\u7259\u89e6\u63a7\u677f\uff1a\u68c0\u6d4b\u4e2d\u2026", 16, 88, 460, 22, 8.8f, ArmouryTheme.TextMain, true, false);
            lblBleDetail = AddLabel(pogoCard, "", 16, 110, 460, 40, 7.1f, ArmouryTheme.TextSub, false, true);
            lblPogoMac = AddLabel(pogoCard, "", 16, 150, 460, 18, 7.1f, ArmouryTheme.TextSub, false, false);
            AddLabel(pogoCard, "\u62d4\u4e0b\u81ea\u52a8\u56de\u8fde\u84dd\u7259\u952e\u76d8", 16, 174, 360, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            togAutoReconnect = AddSwitch(pogoCard, 428, 173, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetAutoReconnectBt(togAutoReconnect.Checked);
            });
            AddLabel(pogoCard, "\u84dd\u7259\u952e\u76d8\u8fde\u63a5\u65f6\u4fdd\u6301\u684c\u9762\u6a21\u5f0f", 16, 202, 360, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            togKeepDesktop = AddSwitch(pogoCard, 428, 201, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetKeepDesktopBt(togKeepDesktop.Checked);
            });
            AddLabel(pogoCard, "\u5e73\u677f\u6a21\u5f0f\u81ea\u52a8\u6536\u8d77\u4efb\u52a1\u680f", 16, 230, 360, 26, 8.4f, ArmouryTheme.TextMain, false, false);
            togTaskbar = AddSwitch(pogoCard, 428, 229, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetAutoCollapseTaskbar(togTaskbar.Checked);
                RefreshLive();
            });
            AddLabel(pogoCard, "\u84dd\u7259\u952e\u76d8\u540d\u79f0\u5173\u952e\u8bcd (\u7559\u7a7a\u5339\u914d\u5168\u90e8)", 16, 258, 460, 18, 7.2f, ArmouryTheme.TextSub, false, false);
            txtBtKeyword = new TextBox();
            txtBtKeyword.Location = new Point(Ui.S(16), Ui.S(276));
            txtBtKeyword.Size = new Size(Ui.S(460), Ui.S(26));
            txtBtKeyword.BorderStyle = BorderStyle.FixedSingle;
            txtBtKeyword.BackColor = Color.FromArgb(16, 18, 25);
            txtBtKeyword.ForeColor = ArmouryTheme.TextMain;
            txtBtKeyword.Font = Ui.MakeFont(8.8f, false);
            txtBtKeyword.TextChanged += delegate { if (!syncing && ctx != null) ctx.SetBtKeyboardName(txtBtKeyword.Text.Trim()); };
            pogoCard.Controls.Add(txtBtKeyword);
            btnScanBt = AddPill(pogoCard, "\u91cd\u65b0\u8fde\u63a5\u84dd\u7259\u952e\u76d8", ArmouryGlyph.Keyboard, ArmouryPillButton.PillKind.Normal, 8.8f, 16, 310, 460, 36, false, delegate
            {
                if (ctx != null) ctx.RequestManualBtHandoff();
                RefreshLive();
            });

            // Left Bottom: \u70ed\u952e\u4e0e\u81ea\u52a8\u573a\u666f (3 clean switches + Win11 \u5e73\u677f\u4efb\u52a1\u680f\u72b6\u6001\u7b80\u8ff0)
            ArmouryCardPanel smartCard = AddCard(p, "\u70ed\u952e\u4e0e\u81ea\u52a8\u573a\u666f", "\u5e94\u7528\u81ea\u52a8\u914d\u7f6e \u00b7 \u6e38\u620f\u63d2\u7535\u65c1\u8def \u00b7 \u5168\u5c40\u70ed\u952e", 28, 388, 492, 268, ArmouryTheme.CrimsonBright, false);
            AddLabel(smartCard, "\u6e38\u620f\u63d2\u7535 80% \u65c1\u8def", 16, 54, 150, 26, 8.2f, ArmouryTheme.TextMain, false, false);
            togPerAppBypass = AddSwitch(smartCard, 172, 53, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetPerAppGameAutoBypass(togPerAppBypass.Checked);
                RefreshLive();
            });
            AddLabel(smartCard, "\u5e94\u7528\u81ea\u52a8\u914d\u7f6e (Per-App)", 244, 54, 176, 26, 8.2f, ArmouryTheme.TextMain, false, false);
            togPerApp = AddSwitch(smartCard, 428, 53, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetPerAppAutoProfileEnabled(togPerApp.Checked);
                RefreshLive();
            });
            AddLabel(smartCard, "\u5168\u5c40\u70ed\u952e", 16, 88, 150, 26, 8.2f, ArmouryTheme.TextMain, false, false);
            togHotkeys = AddSwitch(smartCard, 172, 87, ArmouryTheme.CrimsonBright, delegate
            {
                if (syncing || ctx == null) return;
                ctx.SetHotkeysEnabled(togHotkeys.Checked);
                RefreshLive();
            });
            AddLabel(smartCard, "Win11 \u5e73\u677f\u4efb\u52a1\u680f", 16, 132, 300, 20, 7.8f, ArmouryTheme.TextMain, true, false);
            lblTaskbarStatus = AddLabel(smartCard, "", 16, 154, 460, 24, 7.2f, ArmouryTheme.TextMain, false, false);
            lblTaskbarHint = AddLabel(smartCard, "\u5f00\u542f\u540e\uff1a\u672a\u5438\u9644 Pogo \u952e\u76d8\u7684\u5e73\u677f\u6a21\u5f0f\u81ea\u52a8\u542f\u7528\u4efb\u52a1\u680f\u81ea\u52a8\u9690\u85cf\u4e0e\u7d27\u51d1\u7ec6\u6761\uff1b\u5438\u9644 Pogo \u952e\u76d8\u540e\u81ea\u52a8\u6062\u590d\u684c\u9762\u5b8c\u6574\u4efb\u52a1\u680f\u3002", 16, 182, 460, 70, 7.1f, ArmouryTheme.TextSub, false, true);

            // Right Top: 电源与重启控制（不内置跨系统一键切换）
            ArmouryCardPanel bootCard = AddCard(p, "\u7535\u6e90\u4e0e\u91cd\u542f", "\u5e38\u89c4 Windows \u91cd\u542f\u4e0e\u5feb\u6377\u6d6e\u5c42\u5165\u53e3", 540, 16, 492, 356, ArmouryTheme.CrimsonBright, true);
            lblBootInfo = AddLabel(bootCard, "\u516c\u5f00\u7248\u63a7\u5236\u9762\u677f\u4e0d\u5185\u7f6e\u8de8\u7cfb\u7edf\u4e00\u952e\u5207\u6362\u529f\u80fd\uff0c\u4ec5\u63d0\u4f9b\u5e38\u89c4\u91cd\u542f\u4e0e\u5e73\u677f\u786c\u4ef6\u7ba1\u7406\u3002", 16, 52, 460, 44, 7.2f, ArmouryTheme.TextSub, false, true);
            btnCleanReboot = AddPill(bootCard, "\u6e05\u7406\u5e76\u91cd\u542f", ArmouryGlyph.Power, ArmouryPillButton.PillKind.Normal, 9.0f, 16, 112, 222, 46, false, delegate
            {
                if (ctx != null) ctx.ConfirmReboot();
            });
            btnPowerOpenQuick = AddPill(bootCard, "\u5feb\u6377\u63a7\u5236\u6d6e\u5c42", ArmouryGlyph.Grid, ArmouryPillButton.PillKind.Normal, 9.0f, 254, 112, 222, 46, false, delegate
            {
                Hide();
                if (ctx != null) ctx.ShowQuickCommandCenter();
            });
            btnUefiBoot = btnPowerOpenQuick;
            lblBootNote = AddLabel(bootCard, "\u63d0\u793a\uff1a\u5982\u5df2\u90e8\u7f72\u591a\u7cfb\u7edf\u5f15\u5bfc\u83dc\u5355\uff0c\u8bf7\u5728\u5e38\u89c4\u91cd\u542f\u540e\u4e8e\u5f00\u673a\u5f15\u5bfc\u754c\u9762\u624b\u52a8\u9009\u62e9\u7cfb\u7edf\u3002", 16, 182, 460, 56, 7.2f, ArmouryTheme.TextSub, false, true);

            // Right Bottom: \u8bca\u65ad\u4e0e\u914d\u7f6e
            ArmouryCardPanel diagCard = AddCard(p, "\u8bca\u65ad\u4e0e\u914d\u7f6e", "\u7cfb\u7edf\u72b6\u6001\u62a5\u544a \u00b7 \u8fd0\u884c\u6458\u8981 \u00b7 \u5feb\u6377\u63a7\u5236\u6d6e\u5c42\u4e0e\u914d\u7f6e\u4fdd\u5b58", 540, 388, 492, 268, ArmouryTheme.CrimsonBright, true);
            btnExport = AddPill(diagCard, "\u5bfc\u51fa\u7cfb\u7edf\u72b6\u6001\u62a5\u544a", ArmouryGlyph.Export, ArmouryPillButton.PillKind.Accent, 8.8f, 16, 48, 460, 38, false, delegate
            {
                if (ctx != null) ctx.ExportStatusReport();
            });
            // v3.6.0.0 SE: live enterprise E-Bank service + USB U-Key line + 网银模式 toggle pill
            // Geometry inside 492x268 card: export 48..86, e-bank row 88..118 (label 16..338, pill 344..476),
            // diag info 122..212, twin pills 220..256 -> zero overlap, symmetric 16px side margins.
            lblEBankStatus = AddLabel(diagCard, "\u4f01\u4e1a\u7f51\u94f6\u4e0e U \u76fe\uff1a\u670d\u52a1 \u5df2\u4f11\u7720\u7701\u7535 \u00b7 U \u76fe\uff1a\u672a\u63d2 U \u76fe", 16, 88, 322, 30, 7.0f, ArmouryTheme.TextSub, false, false);
            btnEBankMode = AddPill(diagCard, "\u7f51\u94f6\u6a21\u5f0f", ArmouryGlyph.Shield, ArmouryPillButton.PillKind.Normal, 8.4f, 344, 88, 132, 30, false, delegate
            {
                if (ctx != null) ctx.ToggleEBankMode();
                RefreshLive();
            });
            lblDiagInfo = AddLabel(diagCard, "", 16, 122, 460, 90, 7.1f, ArmouryTheme.TextSub, false, true);
            btnOpenQuick = AddPill(diagCard, "\u5feb\u6377\u63a7\u5236\u6d6e\u5c42", ArmouryGlyph.Grid, ArmouryPillButton.PillKind.Normal, 8.4f, 16, 220, 222, 36, false, delegate
            {
                Hide();
                if (ctx != null) ctx.ShowQuickCommandCenter();
            });
            btnSaveCfg = AddPill(diagCard, "\u4fdd\u5b58\u914d\u7f6e", ArmouryGlyph.None, ArmouryPillButton.PillKind.Normal, 8.4f, 254, 220, 222, 36, false, delegate
            {
                if (ctx != null) ctx.SaveConfigPublic();
            });
        }

        // ------------------------------------------------------------ Live refresh

        public void RefreshLive()
        {
            if (ctx == null || allowClose) return;
            syncing = true;
            try
            {
                AppConfig cfg = ctx.Config;
                int pp = ctx.PerfProfileValue;
                int fcPolicy = ctx.FastChargePolicyValue;
                int volPct = ctx.VolumePctValue;
                bool volMuted = ctx.VolumeMutedValue;

                // Top status strip
                int scMode = ctx.ScenarioRefreshModeValue;
                headHzText = ctx.CurrentHz + "Hz" + (scMode != ScenarioRefresh.ModeOff ? (" " + ScenarioRefresh.ModeShortLabel(scMode)) : (cfg.AutoDrrEnabled ? " DRR" : ""));
                headClockText = DateTime.Now.ToString("HH:mm", CultureInfo.InvariantCulture);
                if (ctx.QcomPowerOk && ctx.QcomUsbPowerMw > 0u)
                {
                    double watts = ctx.QcomUsbPowerMw / 1000.0;
                    headBattText = ctx.BattPctValue >= 0 ? (ctx.BattPctValue + "%") : "--%";
                    headPwrText = watts.ToString("0.0", CultureInfo.InvariantCulture) + "W " + QcomPowerState.FastChargeModeLabel(ctx.QcomFastChargeMode);
                    headCharging = true;
                }
                else if (ctx.BattPctValue >= 0)
                {
                    headBattText = ctx.BattPctValue + "%";
                    headPwrText = ctx.BattAcOnline ? "AC" : "DC";
                    headCharging = ctx.BattAcOnline;
                }
                else
                {
                    headBattText = "--%";
                    headPwrText = "--";
                    headCharging = false;
                }

                // ---------- Page 0: Overview
                for (int i = 0; i < 3; i++) modeCards[i].Selected = (pp == i);

                LiveTelemetrySnapshot ts = ctx.Telemetry;

                // v3.7.6.0 SE: live profile strip on Overview + Page 1 — active profile
                // CPU/GPU frequency cap summary + live whole-system power draw (QcomPower W).
                string perfCapLine = "\u5f53\u524d " + ArmouryPerfPolicy.CardTitle(pp) + " \u00b7 \u9891\u7387\u4e0a\u9650 " + ArmouryPerfPolicy.CapSummary(pp);
                string perfPowerText;
                string perfPowerDetail;
                if (ts.SystemPowerValid)
                {
                    perfPowerText = "\u6574\u673a\u529f\u8017 " + ts.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W";
                    perfPowerDetail = "QcomPower \u7535\u6c60 " + FormatSignedWatts(ts.QcomBattPowerMw) + "W \u00b7 USB " + (ts.QcomUsbPowerMw / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + "W";
                }
                else
                {
                    perfPowerText = "\u6574\u673a\u529f\u8017 --W";
                    perfPowerDetail = "\u7b49\u5f85 QcomPower \u7535\u6c60/\u529f\u7387\u9065\u6d4b";
                }
                if (perfStripOverview != null)
                {
                    perfStripOverview.ModeText = perfCapLine;
                    perfStripOverview.PowerText = perfPowerText;
                    perfStripOverview.PowerDetail = perfPowerDetail;
                    perfStripOverview.PowerValid = ts.SystemPowerValid;
                }
                if (perfStripPage1 != null)
                {
                    perfStripPage1.ModeText = perfCapLine;
                    perfStripPage1.PowerText = perfPowerText;
                    perfStripPage1.PowerDetail = perfPowerDetail;
                    perfStripPage1.PowerValid = ts.SystemPowerValid;
                }

                // Hero 0: CPU \u5904\u7406\u5668 (live % + MHz \u00b7 \u00b0C / W)
                ArmouryHeroGaugeCard h0 = heroCards[0];
                h0.Headline = ts.CpuPct >= 0 ? (ts.CpuPct + "%") : "--%";
                h0.SubValue = (ts.CpuMhz > 0 ? ((ts.CpuMhz / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + " GHz") : "-- GHz")
                    + (ts.CpuTempC > 0 ? (" \u00b7 " + ts.CpuTempC + "\u00b0C") : " \u00b7 --\u00b0C");
                h0.Fraction = ts.CpuPct >= 0 ? ((float)ts.CpuPct / 100f) : 0f;
                h0.Line1 = "\u529f\u8017 " + ts.CpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W \u00b7 X4 " + (ts.X4Mhz > 0 ? (ts.X4Mhz + "MHz") : "--");
                h0.Line2 = "A720 " + (ts.A720HMhz > 0 ? (ts.A720HMhz + "MHz") : "--") + " \u00b7 A520 " + (ts.A520Mhz > 0 ? (ts.A520Mhz + "MHz") : "--");

                // Hero 1: GPU Adreno 750 (live % + MHz \u00b7 \u00b0C / W)
                ArmouryHeroGaugeCard h1 = heroCards[1];
                if (ts.GpuValid)
                {
                    h1.Headline = ts.GpuPct >= 0 ? (ts.GpuPct + "%") : "--%";
                    h1.SubValue = (ts.GpuHasFreq && ts.GpuMhz > 0 ? (ts.GpuMhz + " MHz") : "-- MHz")
                        + (ts.GpuHasTemp ? (" \u00b7 " + ts.GpuTempC + "\u00b0C") : " \u00b7 --\u00b0C");
                    h1.Fraction = (ts.GpuHasFreq && ts.GpuMhz > 0) ? ((float)ts.GpuMhz / 903f) : (ts.GpuPct >= 0 ? ((float)ts.GpuPct / 100f) : 0f);
                    h1.Line1 = "\u529f\u8017 " + ts.GpuPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W \u00b7 \u5cf0\u503c 903MHz";
                    h1.Line2 = ts.GpuThrottleCount > 0 ? ("\u5df2\u89e6\u53d1\u8282\u6d41 " + ts.GpuThrottleCount + " \u6b21") : "\u8fd0\u884c\u6b63\u5e38 \u00b7 \u65e0\u8282\u6d41";
                }
                else
                {
                    h1.Headline = "--%";
                    h1.SubValue = "-- MHz \u00b7 --\u00b0C";
                    h1.Fraction = 0f;
                    h1.Line1 = "\u7b49\u5f85 Adreno 750 \u9065\u6d4b\u6570\u636e";
                    h1.Line2 = "GPU \u65e5\u5fd7\u5c31\u7eea\u540e\u81ea\u52a8\u663e\u793a";
                }

                // Hero 2: \u7535\u6c60\u4e0e\u4f9b\u7535 (live \u7535\u91cf % + \u6574\u673a\u529f\u8017 W / \u5feb\u5145\u72b6\u6001 / \u65c1\u8def\u72b6\u6001)
                ArmouryHeroGaugeCard h2 = heroCards[2];
                int bp = ctx.BattPctValue;
                h2.Headline = bp >= 0 ? (bp + "%") : "--%";
                h2.Fraction = bp >= 0 ? ((float)bp / 100f) : 0f;
                if (ts.SystemPowerValid)
                {
                    h2.SubValue = "\u6574\u673a " + ts.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) + "W \u00b7 " + (ts.BattAc ? "AC" : "DC");
                }
                else if (ctx.QcomPowerOk && ctx.QcomUsbPowerMw > 0u)
                {
                    h2.SubValue = "\u6574\u673a " + (ctx.QcomUsbPowerMw / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + "W";
                }
                else
                {
                    h2.SubValue = ctx.BattAcOnline ? "\u7535\u6e90\u5df2\u63a5\u5165" : "\u7535\u6c60\u4f9b\u7535";
                }
                if (ctx.QcomPowerOk)
                {
                    h2.Line1 = "\u5feb\u5145 " + QcomPowerState.FormatUsbPowerSummary(ctx.QcomUsbVoltMv, ctx.QcomUsbCurrMa, ctx.QcomUsbPowerMw, ctx.QcomFastChargeMode);
                }
                else
                {
                    h2.Line1 = "\u5145\u7535\u7b56\u7565\uff1a" + QcomPowerPolicy.ShortLabel(fcPolicy) + (ctx.BattAcOnline ? " \u00b7 \u7535\u6e90\u5df2\u63a5\u5165" : " \u00b7 \u7535\u6c60\u4f9b\u7535");
                }
                h2.Line2 = ctx.ChargeLimitBadgeText + " \u00b7 \u5feb\u5145\u4e0a\u9650 " + ctx.QcomPowerMaxW + "W";

                quickToggles[0].Checked = scMode != ScenarioRefresh.ModeOff || cfg.AutoDrrEnabled;
                quickToggles[1].Checked = cfg.AutoBrightnessEnabled;
                quickToggles[2].Checked = cfg.AutoSwapAudioOn180;
                quickToggles[3].Checked = ctx.EBankModeActiveValue;
                quickToggles[4].Checked = ctx.AutoRotateOn;
                quickToggles[5].Checked = cfg.MonitorHudMode > 0;
                quickToggles[6].Checked = ctx.ChargeLimitEnabledValue;
                quickToggles[7].Checked = cfg.NightLightEnabled;

                // 80% battery health protection / bypass charging card live state
                if (battCareCard != null)
                {
                    string clBadgeText = ctx.ChargeLimitBadgeText;
                    if (battCareCard.BadgeText != clBadgeText) battCareCard.BadgeText = clBadgeText;
                }
                if (btnChargeLimitToggle != null)
                {
                    btnChargeLimitToggle.Selected = ctx.ChargeLimitEnabledValue;
                }
                if (btnChargeLimitBypassOnce != null)
                {
                    bool clCanUse = ctx.ChargeLimitEnabledValue;
                    if (btnChargeLimitBypassOnce.Enabled != clCanUse) btnChargeLimitBypassOnce.Enabled = clCanUse;
                    btnChargeLimitBypassOnce.Selected = ctx.ChargeLimitBypassOnceActive;
                }
                if (lblChargeLimitNote != null)
                {
                    Color clNoteColor = ctx.ChargeLimitBypassOnceActive ? ArmouryTheme.TextMain : ArmouryTheme.TextSub;
                    if (lblChargeLimitNote.ForeColor != clNoteColor) lblChargeLimitNote.ForeColor = clNoteColor;
                }

                // v3.7.6.0 SE: prominent 一键网银模式 Overview card live state (busy lock,
                // service / U-Key / admin self-check / Edge IE script self-check).
                bool ebOn = ctx.EBankModeActiveValue;
                bool ebBusy = ctx.EBankBusyValue;
                if (ebankCard != null)
                {
                    string ebBadge = ebOn ? ctx.EBankServiceSummaryValue : ArmouryEBankManager.SummarySleepText;
                    if (ebankCard.BadgeText != ebBadge) ebankCard.BadgeText = ebBadge;
                }
                if (btnEBankOverview != null)
                {
                    string ebBtnText = ebBusy ? "\u6b63\u5728\u5207\u6362\u7f51\u94f6\u6a21\u5f0f\u2026" : (ebOn ? "\u5173\u95ed\u7f51\u94f6\u6a21\u5f0f" : "\u4e00\u952e\u5f00\u542f\u7f51\u94f6\u6a21\u5f0f");
                    if (btnEBankOverview.Text != ebBtnText) btnEBankOverview.Text = ebBtnText;
                    btnEBankOverview.Selected = ebOn;
                    if (btnEBankOverview.Enabled == ebBusy) btnEBankOverview.Enabled = !ebBusy;
                }
                if (lblEBankOverview != null)
                {
                    string ebAdmin = ctx.EBankAdminOkValue ? "\u7ba1\u7406\u5458\u2713" : "\u9700\u7ba1\u7406\u5458";
                    string ebScript = ctx.EBankScriptAvailableValue ? "Edge IE \u517c\u5bb9\u2713" : "Edge IE \u811a\u672c\u672a\u5c31\u7eea";
                    string ebLine = "\u670d\u52a1 " + ctx.EBankServiceSummaryValue
                        + " \u00b7 U \u76fe\uff1a" + ctx.EBankUKeySummaryValue
                        + " \u00b7 " + ebAdmin + " \u00b7 " + ebScript
                        + (ebBusy ? " \u00b7 \u6b63\u5728\u5e94\u7528\u81ea\u52a8\u914d\u7f6e\u2026" : "");
                    if (lblEBankOverview.Text != ebLine) lblEBankOverview.Text = ebLine;
                }

                // ---------- Page 1: Performance & Power
                for (int i = 0; i < 3; i++) segPerf[i].Selected = (pp == i);
                for (int i = 0; i < 3; i++) segFc[i].Selected = (fcPolicy == FcModes[i]);

                teleStats[0].Value = ts.CpuPct >= 0 ? (ts.CpuPct + "%") : "--%";
                teleStats[0].Unit = ts.CpuMhz > 0 ? ((ts.CpuMhz / 1000.0).ToString("0.0", CultureInfo.InvariantCulture) + " GHz") : "";
                teleStats[1].Value = ts.GpuValid ? (ts.GpuPct >= 0 ? (ts.GpuPct + "%") : "--%") : "--";
                teleStats[1].Unit = (ts.GpuValid && ts.GpuHasFreq && ts.GpuMhz > 0) ? (ts.GpuMhz + " MHz") : "";
                teleStats[2].Value = ts.SystemPowerValid ? ts.SystemPowerW.ToString("0.0", CultureInfo.InvariantCulture) : "--";
                teleStats[2].Unit = "W";
                teleStats[3].Value = ctx.BattPctValue >= 0 ? ctx.BattPctValue.ToString(CultureInfo.InvariantCulture) : "--";
                teleStats[3].Unit = "%";
                if (ctx.QcomPowerOk)
                {
                    teleStats[4].Value = (ctx.QcomUsbVoltMv / 1000.0).ToString("0.00", CultureInfo.InvariantCulture);
                    teleStats[5].Value = (ctx.QcomUsbCurrMa / 1000.0).ToString("0.00", CultureInfo.InvariantCulture);
                    teleStats[6].Value = (ctx.QcomUsbPowerMw / 1000.0).ToString("0.0", CultureInfo.InvariantCulture);
                    teleStats[7].Value = (ctx.QcomBattTempDeciC / 10.0).ToString("0.0", CultureInfo.InvariantCulture);
                }
                else
                {
                    for (int i = 4; i < 8; i++) teleStats[i].Value = "--";
                }
                teleCard.BadgeText = ctx.QcomPowerOk
                    ? ("\u5feb\u5145\u82af\u7247 " + (ctx.QcomSc8547Ready ? "\u6b63\u5e38" : "\u79bb\u7ebf") + " \u00b7 " + QcomPowerState.FastChargeModeLabel(ctx.QcomFastChargeMode))
                    : "\u7b49\u5f85\u9065\u6d4b";
                lblTeleDetail.Text = "\u5feb\u5145\u4e0a\u9650 " + ctx.QcomPowerMaxW + "W \u00b7 PD \u8bf7\u6c42 " + ctx.QcomPdRequestedMv + "mV \u00b7 QC \u8bf7\u6c42 " + ctx.QcomQcRequestedMv + "mV \u00b7 \u8f93\u5165\u9650\u6d41 " + ctx.QcomAppliedIclMa + "/" + ctx.QcomTargetIclMa + "mA \u00b7 \u5145\u7535\u9650\u6d41 " + ctx.QcomAppliedFccMa + "/" + ctx.QcomTargetFccMa + "mA \u00b7 \u6d6e\u5145 " + ctx.QcomAppliedFvMv + "mV" + (ctx.QcomThermalSuspended ? " \u00b7 \u6e29\u63a7\u6682\u505c\u4e2d" : "");
                lblFcStatus.Text = "\u5f53\u524d\u7b56\u7565\uff1a" + QcomPowerPolicy.ShortLabel(fcPolicy) + " \u00b7 " + (ctx.QcomPowerOk ? QcomPowerState.FastChargeModeLabel(ctx.QcomFastChargeMode) : "\u7b49\u5f85\u5feb\u5145\u9065\u6d4b");

                for (int i = 0; i < 3; i++) segHudMode[i].Selected = (cfg.MonitorHudMode == i);
                for (int i = 0; i < 4; i++) segHudCorner[i].Selected = (cfg.MonitorHudCorner == i);
                if (!sliderHudOpacity.Dragging)
                {
                    sliderHudOpacity.SetValueSilent(cfg.MonitorHudOpacity);
                    lblHudOpacityVal.Text = cfg.MonitorHudOpacity + "%";
                }
                if (!sliderHudInset.Dragging)
                {
                    sliderHudInset.SetValueSilent(cfg.MonitorHudInsetPx);
                    lblHudInsetVal.Text = cfg.MonitorHudInsetPx + " px";
                }
                lblHudNote.Text = cfg.MonitorHudMode == 0 ? "HUD \u5df2\u5173\u95ed \u00b7 \u5b89\u5168\u5185\u7f29 " + cfg.MonitorHudInsetPx + "px" : ("HUD " + (cfg.MonitorHudMode == 1 ? "\u8ff7\u4f60\u6761" : "\u8be6\u7ec6\u5361\u7247") + " \u00b7 1Hz \u5b9e\u65f6\u5237\u65b0");

                // ---------- Page 2: Display & Audio
                for (int i = 0; i < 4; i++) segHz[i].Selected = (scMode == ScenarioRefresh.ModeOff && !cfg.AutoDrrEnabled && ctx.CurrentHz == HzOptions[i]);
                for (int i = 0; i < 3; i++) segScenario[i].Selected = (scMode == i);
                if (!txtScenarioWhitelist.Focused)
                {
                    string wantWl = ctx.ScenarioGameWhitelistValue == null ? "" : ctx.ScenarioGameWhitelistValue;
                    if (txtScenarioWhitelist.Text != wantWl) txtScenarioWhitelist.Text = wantWl;
                }
                int scTarget = ctx.ScenarioTargetHzValue;
                lblScenarioStatus.Text = "\u72b6\u6001\uff1a" + ScenarioRefresh.ModeLabel(scMode)
                    + " \u00b7 " + (ctx.ScenarioAcOnlineValue ? "\u63d2\u7535" : "\u7535\u6c60")
                    + " \u00b7 \u5168\u5c4f\u6e38\u620f\uff1a" + (ctx.ScenarioFullscreenGameValue ? "\u662f" : "\u5426")
                    + (ctx.ScenarioForegroundProcValue.Length > 0 ? (" (" + ctx.ScenarioForegroundProcValue + ")") : "")
                    + " \u00b7 \u76ee\u6807 " + (scTarget > 0 ? (scTarget + "Hz") : "--")
                    + " \u00b7 \u5f53\u524d " + ctx.CurrentHz + "Hz\r\n3 \u79d2\u9632\u6296\u5207\u6362 \u00b7 \u4ec5\u5728\u76ee\u6807\u5237\u65b0\u7387\u4e0d\u540c\u65f6\u5207\u6362 \u00b7 \u767d\u540d\u5355\u5373\u65f6\u751f\u6548";

                togNight.Checked = cfg.NightLightEnabled;
                int nightK = cfg.NightLightEnabled ? cfg.NightLightKelvin : 6500;
                if (!sliderNight.Dragging) sliderNight.SetValueSilent(nightK);
                lblNightVal.Text = nightK + "K";
                int colorPreset = ctx.ColorPresetValue;
                segKelvin[0].Selected = (!cfg.NightLightEnabled || colorPreset == 0);
                segKelvin[1].Selected = (cfg.NightLightEnabled && colorPreset == 1);
                segKelvin[2].Selected = (cfg.NightLightEnabled && colorPreset == 2);
                segKelvin[3].Selected = (cfg.NightLightEnabled && colorPreset == 3);
                lblNightStatus.Text = "\u72b6\u6001\uff1a" + ctx.NightStatus + " \u00b7 \u5f53\u524d\u8272\u6e29 " + ctx.AppliedKelvinValue + "K"
                    + (ctx.NightContrastPctValue > 0 ? (" \u00b7 \u5bf9\u6bd4 +" + ctx.NightContrastPctValue + "%") : "")
                    + (ctx.SunsetWarmActive ? " \u00b7 \u65e5\u843d\u6696\u8272\u4e2d" : "");
                togSunset.Checked = ctx.SunsetAutoWarmEnabledValue;
                if (!sliderUltraDim.Dragging)
                {
                    int udPct = ctx.NightUltraDimPctValue;
                    sliderUltraDim.SetValueSilent(udPct);
                    lblUltraDimVal.Text = udPct + "%";
                }

                int br = ctx.CurrentBrightnessPctValue >= 0 ? ctx.CurrentBrightnessPctValue : cfg.ManualBrightness;
                if (!sliderBright.Dragging)
                {
                    sliderBright.SetValueSilent(br);
                    lblBrightVal.Text = br + "%";
                }
                togAutoBright.Checked = cfg.AutoBrightnessEnabled;
                lblBrightStatus.Text = "\u6765\u6e90\uff1a" + ctx.BrightnessSourceText + " \u00b7 \u624b\u52a8\u8bbe\u5b9a " + cfg.ManualBrightness + "% \u00b7 \u81ea\u52a8\u611f\u5149 " + (cfg.AutoBrightnessEnabled ? "\u8c03\u8282\u4e2d" : "\u5df2\u5173\u95ed");
                int dpiPct = ctx.DpiScalePctValue;
                segDpi[0].Selected = (dpiPct == 175);
                segDpi[1].Selected = (dpiPct == 200);
                segDpi[2].Selected = (dpiPct == 225);
                lblDpiStatus.Text = "\u5f53\u524d\u7f29\u653e\uff1a" + dpiPct + "% \u00b7 " + ctx.DpiStatusText;

                for (int i = 0; i < 4; i++) segEq[i].Selected = (cfg.EqPreset == i);
                togSwapLr.Checked = cfg.AutoSwapAudioOn180;
                lblAudioStatus.Text = "\u626c\u58f0\u5668\u65b9\u5411\uff1a" + ctx.AudioOrientationText + " \u00b7 \u786c\u4ef6\u58f0\u9053\u7ffb\u8f6c\uff1a" + (AudioTuning.ReadSwapLR() != 0 ? "\u5df2\u5f00\u542f" : "\u672a\u5f00\u542f");
                lblEqStatus.Text = "\u5f53\u524d\u9884\u8bbe\uff1a" + AudioTuning.EqLabel(cfg.EqPreset) + " \u00b7 \u626c\u58f0\u5668\u65b9\u5411\uff1a" + ctx.AudioOrientationText;

                if (!sliderVolume.Dragging)
                {
                    sliderVolume.SetValueSilent(volPct);
                    lblVolumeVal.Text = volMuted ? "\u9759\u97f3" : (volPct + "%");
                }
                btnVolMute.Selected = volMuted;
                btnVolMute.Text = volMuted ? "\u53d6\u6d88\u9759\u97f3" : "\u9759\u97f3";
                btnVolMute.Glyph = volMuted ? ArmouryGlyph.Speaker : ArmouryGlyph.VolumeMute;
                lblVolumeStatus.Text = "\u5f53\u524d\u97f3\u91cf\uff1a" + (volMuted ? ("\u5df2\u9759\u97f3 (" + volPct + "%)") : (volPct + "%")) + " \u00b7 \u626c\u58f0\u5668\u65b9\u5411\uff1a" + ctx.AudioOrientationText;

                // ---------- Page 3: Peripherals & System
                if (ctx.PogoAttached)
                {
                    lblPogoTitle.Text = "\u78c1\u5438\u952e\u76d8\uff1a\u5df2\u5438\u9644 (" + ctx.FormatKeyboardBattery(ctx.PogoBattRaw) + ")";
                    lblPogoDetail.Text = "\u89e6\u63a7\u677f\u76f4\u8fde Windows 11 \u7cbe\u51c6\u89e6\u63a7 \u00b7 \u952e\u76d8\u7535\u91cf\u5b9e\u65f6\u8bfb\u53d6";
                }
                else
                {
                    lblPogoTitle.Text = "\u78c1\u5438\u952e\u76d8\uff1a\u672a\u5438\u9644";
                    lblPogoDetail.Text = "\u7b49\u5f85\u5438\u9644\uff0c\u6216\u901a\u8fc7\u84dd\u7259\u89e6\u63a7\u677f\u6865\u63a5\u8fde\u63a5\u84dd\u7259\u952e\u76d8";
                }
                if (BleTouchpadBridge.IsBridging)
                {
                    lblBleTitle.Text = "\u84dd\u7259\u89e6\u63a7\u677f\uff1a\u4e2d\u7ee7\u4e2d (" + BleTouchpadBridge.ForwardedFrames + " \u5e27)";
                }
                else if (BleTouchpadBridge.Running)
                {
                    lblBleTitle.Text = "\u84dd\u7259\u89e6\u63a7\u677f\uff1a\u76d1\u542c\u4e2d";
                }
                else
                {
                    lblBleTitle.Text = "\u84dd\u7259\u89e6\u63a7\u677f\uff1a\u5df2\u505c\u6b62";
                }
                lblBleDetail.Text = "\u8fd0\u884c\u72b6\u6001\uff1a" + (BleTouchpadBridge.Running ? "\u8fd0\u884c\u4e2d" : "\u5df2\u505c\u6b62")
                    + " \u00b7 \u4fe1\u53f7\u6e90\uff1a" + (BleTouchpadBridge.SourceOpen ? "\u5df2\u8fde\u63a5" : "\u672a\u8fde\u63a5")
                    + " \u00b7 \u8f93\u51fa\u7aef\uff1a" + (BleTouchpadBridge.SinkOpen ? "\u5df2\u5c31\u7eea" : "\u672a\u8fde\u63a5")
                    + " \u00b7 \u5199\u5165\u65b9\u5f0f\uff1a" + (BleTouchpadBridge.WriteMethod.Length > 0 ? BleTouchpadBridge.WriteMethod : "PTP HID")
                    + "\r\n\u6700\u8fd1\u9519\u8bef\uff1a" + (BleTouchpadBridge.LastError.Length > 0 ? BleTouchpadBridge.LastError : "\u65e0");
                lblPogoMac.Text = "\u84dd\u7259\u952e\u76d8\uff1a" + (ctx.BtConnectedValue ? (ctx.BtNameText + (ctx.BtViaBleValue ? " [BLE]" : "")) : "\u672a\u8fde\u63a5") + " \u00b7 " + ctx.HostBtMacText;

                togAutoReconnect.Checked = cfg.AutoReconnectBtKeyboard;
                togKeepDesktop.Checked = cfg.KeepDesktopModeWhenBtKeyboardConnected;
                togTaskbar.Checked = cfg.AutoCollapseTaskbarInTabletMode;
                if (!txtBtKeyword.Focused)
                {
                    string want = cfg.BluetoothKeyboardName == null ? "" : cfg.BluetoothKeyboardName;
                    if (txtBtKeyword.Text != want) txtBtKeyword.Text = want;
                }

                lblTaskbarStatus.Text = "\u4efb\u52a1\u680f\u81ea\u52a8\u9690\u85cf\uff1a" + (cfg.AutoCollapseTaskbarInTabletMode ? "\u5df2\u542f\u7528" : "\u5df2\u5173\u95ed") + " \u00b7 \u5f53\u524d\u6a21\u5f0f\uff1a" + (ctx.PogoAttached ? "\u684c\u9762\u6a21\u5f0f" : "\u5e73\u677f\u6a21\u5f0f") + (TabletTaskbar.FallbackHidByUs ? " \u00b7 \u540e\u5907\u9690\u85cf\u5df2\u751f\u6548" : " \u00b7 \u539f\u751f\u72b6\u6001\u680f");

                togPerApp.Checked = ctx.PerAppAutoProfileEnabledValue;
                togPerAppBypass.Checked = ctx.PerAppGameAutoBypassValue;
                togHotkeys.Checked = ctx.HotkeysEnabledValue;

                // v3.6.0.0 SE: live E-Bank / USB U-Key status + 网银模式 toggle state (snapshot-backed)
                if (lblEBankStatus != null) lblEBankStatus.Text = ctx.EBankStatusLineValue;
                if (btnEBankMode != null) btnEBankMode.Selected = ctx.EBankModeActiveValue;

                lblDiagInfo.Text = "\u7248\u672c\uff1aCaihong Control Center v" + Program.AppVersion + " SE\r\n" +
                    "\u5168\u5c40\u70ed\u952e\uff1aCtrl+Alt+Space " + (ctx.HotkeyRegistered ? "\u5df2\u6ce8\u518c" : "\u672a\u6ce8\u518c") + " \u00b7 Win+Alt+C/R/B " + (ctx.HotkeysWinAltRegistered ? "\u5df2\u6ce8\u518c" : "\u672a\u6ce8\u518c") + "\r\n" +
                    "\u5e94\u7528\u81ea\u52a8\u914d\u7f6e (Per-App)\uff1a" + ctx.PerAppStatusText + "\r\n" +
                    "\u5f53\u524d\u6a21\u5f0f\uff1a" + ArmouryPerfPolicy.ShortLabel(pp) + " \u00b7 \u5145\u7535 " + QcomPowerPolicy.ShortLabel(fcPolicy) + " \u00b7 \u7535\u6c60\u4fdd\u62a4\uff1a" + ctx.ChargeLimitBadgeText + "\r\n" +
                    "\u76d1\u63a7\u6d6e\u7a97\uff1a" + (cfg.MonitorHudMode == 0 ? "\u5173\u95ed" : (cfg.MonitorHudMode == 1 ? "\u8ff7\u4f60\u6761" : "\u8be6\u7ec6\u5361\u7247")) + " \u00b7 \u573a\u666f\u5237\u65b0\uff1a" + ScenarioRefresh.ModeShortLabel(scMode) + (scTarget > 0 ? (" \u00b7 \u76ee\u6807 " + scTarget + "Hz") : "");
            }
            catch (Exception ex)
            {
                AppLog.Write("ArmouryDashboard RefreshLive error: " + ex.Message);
            }
            finally
            {
                syncing = false;
            }
            // Dirty-checked header repaint: the 1Hz tick only repaints the top bar
            // when a displayed status value actually changed (zero header blink).
            string newHeaderKey = headHzText + "|" + headBattText + "|" + headPwrText + "|" + headClockText + "|" + (headCharging ? "1" : "0");
            if (!string.Equals(headerStateKey, newHeaderKey, StringComparison.Ordinal))
            {
                headerStateKey = newHeaderKey;
                if (headerPanel != null) headerPanel.Invalidate();
            }
        }

        private static string FormatSignedWatts(int powerMw)
        {
            double w = powerMw / 1000.0;
            if (w > 0.0) return "+" + w.ToString("0.0", CultureInfo.InvariantCulture);
            return w.ToString("0.0", CultureInfo.InvariantCulture);
        }
    }
    // =========================================================================
    // v3.3.0.0 SE: night ultra-dim veil (0..65% extra dimming below hardware 1%
    // brightness). Topmost click-through: WS_EX_TRANSPARENT | WS_EX_LAYERED |
    // WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE.
    // =========================================================================
    internal sealed class UltraDimOverlayForm : Form
    {
        private const int WM_MOUSEACTIVATE = 0x0021;
        private const int WM_NCHITTEST = 0x0084;
        private const int MA_NOACTIVATE = 3;
        private const int HTTRANSPARENT = -1;
        private const int WS_EX_TRANSPARENT = 0x00000020;
        private const int WS_EX_TOOLWINDOW = 0x00000080;
        private const int WS_EX_LAYERED = 0x00080000;
        private const int WS_EX_NOACTIVATE = 0x08000000;

        public UltraDimOverlayForm()
        {
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            TopMost = true;
            StartPosition = FormStartPosition.Manual;
            BackColor = Color.FromArgb(0, 0, 0);
            Opacity = 0.0;
            Bounds = Screen.PrimaryScreen.Bounds;
            Cursor = Cursors.Default;
        }

        protected override bool ShowWithoutActivation { get { return true; } }

        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams cp = base.CreateParams;
                cp.ExStyle |= WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
                return cp;
            }
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WM_MOUSEACTIVATE)
            {
                m.Result = (IntPtr)MA_NOACTIVATE;
                return;
            }
            if (m.Msg == WM_NCHITTEST)
            {
                m.Result = (IntPtr)HTTRANSPARENT;
                return;
            }
            base.WndProc(ref m);
        }

        public void ShowVeil(int pct)
        {
            pct = Utils.ClampInt(pct, 0, 65);
            try
            {
                Bounds = Screen.PrimaryScreen.Bounds;
                Opacity = Math.Max(0.0, Math.Min(0.65, (double)pct / 100.0));
                if (pct > 0 && !Visible) Show();
            }
            catch { }
        }

        public void HideVeil()
        {
            try { if (Visible) Hide(); } catch { }
        }

        public void CloseForExit()
        {
            try { Hide(); } catch { }
        }
    }

}
