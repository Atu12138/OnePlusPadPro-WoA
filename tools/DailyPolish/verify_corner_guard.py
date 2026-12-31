#!/usr/bin/env python3
"""
verify_corner_guard.py
Static verification suite for CaihongCornerGuard v1.2.0 deliverables:
  1. tools/DailyPolish/CaihongCornerGuard.cs
     - strict C# 5.0 / .NET 4.0 syntax (no C# 6+ constructs, no '=>', no '$"', '?.', nameof, out var)
     - ShowItemToolTips capitalization check
     - pure ASCII (safe for csc.exe /noconfig under any codepage)
     - balanced braces / parentheses / brackets (lexer-aware)
     - required P/Invoke signatures and Win32 API coverage
     - v1.2.0: numeric 0/1/2 + string off/workarea-only/smart modes accepted in CLI --mode and HKCU Mode
     - v1.2.0: default action for --mode/--inset = immediate ApplyOnce + daemon notify/spawn
     - v1.2.0: named event Local\\CaihongCornerGuard_Reload (plus legacy v1.1.0 event)
     - v1.2.0: zero-flicker SetWindowPos maximized-window nudge (wa +/- borderPad, SWP_FRAMECHANGED)
     - v1.2.0: timestamped log at C:\\WinCaihong\\CaihongCornerGuard.log
     - default safe mode workarea-only (32 px auto @ 3000x2120), smart 36 px + 12 px top default
     - zero AppBar registration, zero default Shell_TrayWnd SetWindowPos
     - debounced SPI_GETWORKAREA/SPI_SETWORKAREA (>= 2000ms cooldown + backoff), no watchdog nudging
     - clean restore rect (0,0,fullW,fullH-taskbarH) with exact Win32 error logging
  2. tools/DailyPolish/InstallCornerGuard.ps1
     - Windows PowerShell 5.1 compatible syntax checks
     - accepts numeric -Mode 0/1/2 and off/workarea-only/smart names
     - installs to C:\\WinCaihong (same path Control Center invokes), stops old daemon first
     - csc.exe /noconfig compile flow, default workarea-only (32/36/12), opt-in -ResizeTaskbar
     - startup registration, daemon start, restore/uninstall/status
     - balanced braces / parentheses / brackets (lexer-aware, handles here-strings)
  3. /tmp/corner_safe_viewport_design.md
     - exists and contains DPU10 register/math/touch design sections

Exit code 0 only when all checks pass; prints 100% PASS summary.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Iterable, List, Tuple


class Checker:
    def __init__(self) -> None:
        self.passed: List[str] = []
        self.failed: List[str] = []

    def check(self, condition: bool, name: str, detail: str = "") -> bool:
        if condition:
            self.passed.append(name)
            print(f"[PASS] {name}")
            return True
        self.failed.append(name)
        msg = f"[FAIL] {name}"
        if detail:
            msg += f" -- {detail}"
        print(msg)
        return False

    def summary(self) -> int:
        total = len(self.passed) + len(self.failed)
        print("")
        print("=" * 72)
        print(f"Checks: {len(self.passed)}/{total} passed, {len(self.failed)} failed")
        if self.failed:
            print("FAILED CHECKS:")
            for f in self.failed:
                print(f"  - {f}")
            print("RESULT: FAIL")
            return 1
        print("RESULT: 100% PASS")
        return 0


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def strip_csharp_comments_strings(src: str) -> Tuple[str, List[Tuple[str, int]]]:
    """Return code-only text (comments/strings blanked) and bracket pairs (char, line)."""
    out: List[str] = []
    brackets: List[Tuple[str, int]] = []
    i = 0
    n = len(src)
    line = 1
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            out.append(c)
            i += 1
            continue
        # line comment
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                i += 1
            continue
        # block comment
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            i += 2
            while i + 1 < n and not (src[i] == "*" and src[i + 1] == "/"):
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            i += 2
            continue
        # verbatim string
        if c == "@" and i + 1 < n and src[i + 1] == '"':
            i += 2
            while i < n:
                if src[i] == '"':
                    if i + 1 < n and src[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    break
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            continue
        # normal string
        if c == '"':
            i += 1
            while i < n:
                if src[i] == "\\":
                    i += 2
                    continue
                if src[i] == '"':
                    i += 1
                    break
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            continue
        # char literal
        if c == "'":
            i += 1
            while i < n:
                if src[i] == "\\":
                    i += 2
                    continue
                if src[i] == "'":
                    i += 1
                    break
                i += 1
            continue
        out.append(c)
        if c in "{([":
            brackets.append((c, line))
        elif c in "})]":
            brackets.append((c, line))
        i += 1
    return "".join(out), brackets


def check_bracket_balance(brackets: Iterable[Tuple[str, int]], pairs: dict) -> Tuple[bool, str]:
    stack: List[Tuple[str, int]] = []
    for ch, line in brackets:
        if ch in "{([":
            stack.append((ch, line))
        else:
            if not stack:
                return False, f"unexpected closing '{ch}' at line {line}"
            top_ch, top_line = stack.pop()
            if pairs[top_ch] != ch:
                return False, f"mismatched '{top_ch}' (line {top_line}) closed by '{ch}' (line {line})"
    if stack:
        ch, line = stack[-1]
        return False, f"unclosed '{ch}' from line {line}"
    return True, ""


def strip_powershell_literals(src: str) -> Tuple[str, List[Tuple[str, int]]]:
    """Blank comments/strings (including here-strings) and collect bracket pairs."""
    out: List[str] = []
    brackets: List[Tuple[str, int]] = []
    i = 0
    n = len(src)
    line = 1
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            out.append(c)
            i += 1
            continue
        # block comment <# ... #>
        if c == "<" and i + 1 < n and src[i + 1] == "#":
            i += 2
            while i + 1 < n and not (src[i] == "#" and src[i + 1] == ">"):
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            i += 2
            continue
        # line comment #
        if c == "#":
            while i < n and src[i] != "\n":
                i += 1
            continue
        # here-string @' ... '@ or @" ... "@
        if c == "@" and i + 2 < n and src[i + 1] in ("'", '"') and src[i + 2] == "\n":
            quote = src[i + 1]
            i += 3
            line += 1
            out.append("\n")
            terminator = "\n" + quote + "@"
            while i < n:
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                    if src.startswith(terminator, i):
                        # consume \n'@
                        i += 3
                        break
                i += 1
            continue
        # single-quoted string (PS doubles quotes)
        if c == "'":
            i += 1
            while i < n:
                if src[i] == "'":
                    if i + 1 < n and src[i + 1] == "'":
                        i += 2
                        continue
                    i += 1
                    break
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            continue
        # double-quoted string (backtick escape)
        if c == '"':
            i += 1
            while i < n:
                if src[i] == "`" and i + 1 < n:
                    i += 2
                    continue
                if src[i] == '"':
                    i += 1
                    break
                if src[i] == "\n":
                    line += 1
                    out.append("\n")
                i += 1
            continue
        out.append(c)
        if c in "{([":
            brackets.append((c, line))
        elif c in "})]":
            brackets.append((c, line))
        i += 1
    return "".join(out), brackets


def verify_csharp(chk: Checker, path: Path) -> None:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return
    src = read_text(path)
    code_only, brackets = strip_csharp_comments_strings(src)

    # Pure ASCII for csc codepage independence
    non_ascii = [(idx + 1, ch) for idx, ch in enumerate(src) if ord(ch) > 127]
    chk.check(len(non_ascii) == 0, f"{path.name}: pure ASCII source", f"{len(non_ascii)} non-ASCII chars")

    # Forbidden C# 6+ / non-C#5 syntax
    forbidden = [
        (r'\$"', 'interpolated string ($")'),
        (r'\?\.', 'null-conditional operator (?.)'),
        (r'nameof\s*\(', 'nameof()'),
        (r'\bout\s+var\b', 'out var'),
        (r'=>', 'arrow token (=>) forbidden by strict C# 5.0 rule'),
        (r'\?\?', 'null-coalescing (??)'),
        (r'\busing\s+var\b', 'using var'),
        (r'\bis\s+not\b', 'is not pattern'),
        (r'\bswitch\s*\{', 'switch expression'),
        (r'\bnew\s*\(\s*\)', 'target-typed new()'),
    ]
    for pat, label in forbidden:
        matches = list(re.finditer(pat, src))
        if matches:
            first = matches[0]
            line_no = src[: first.start()].count("\n") + 1
            chk.check(False, f"{path.name}: no {label}", f"found at line {line_no}")
        else:
            chk.check(True, f"{path.name}: no {label}")

    # Inline out declarations in method bodies (exclude extern declarations / method signatures)
    inline_out = []
    for m in re.finditer(r'\bout\s+(?:string|int|uint|bool|long|double)\s+[A-Za-z_]\w*', src):
        line_start = src.rfind("\n", 0, m.start()) + 1
        line_end = src.find("\n", m.start())
        if line_end < 0:
            line_end = len(src)
        line_text = src[line_start:line_end]
        if "extern " in line_text or "delegate " in line_text:
            continue
        if re.search(r'\b(?:internal|private|public|protected)\s+static\b', line_text):
            continue
        inline_out.append(src[: m.start()].count("\n") + 1)
    chk.check(len(inline_out) == 0, f"{path.name}: no inline out variable declarations", f"lines {inline_out}")

    # ShowItemToolTips capitalization
    chk.check("ShowItemTooltips" not in src, f"{path.name}: no lowercase ShowItemTooltips")
    if "ShowItemToolTips" in src:
        chk.check(True, f"{path.name}: ShowItemToolTips uses capital T")
    else:
        chk.check(True, f"{path.name}: pure Win32 tray (ShowItemToolTips not needed, lowercase absent)")

    # Balanced brackets (lexer aware)
    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets", err)

    # No WinForms / external framework dependency (pure mscorlib + System.dll)
    chk.check("System.Windows.Forms" not in src and "System.Drawing" not in src,
              f"{path.name}: no WinForms/Drawing dependency (csc /noconfig + /r:System.dll only)")
    chk.check("System.Threading" not in src, f"{path.name}: no System.Threading dependency (Win32 sync primitives only)")

    # Required P/Invoke signatures
    required = {
        "SystemParametersInfoW": r'extern\s+bool\s+SystemParametersInfoW\s*\(\s*uint\s+uiAction\s*,\s*uint\s+uiParam\s*,\s*ref\s+RECT\s+pvParam\s*,\s*uint\s+fWinIni\s*\)',
        "SPI_SETWORKAREA": r'SPI_SETWORKAREA\s*=\s*0x002F',
        "SetWindowPos": r'extern\s+bool\s+SetWindowPos\s*\(\s*IntPtr\s+hWnd\s*,\s*IntPtr\s+hWndInsertAfter\s*,\s*int\s+X\s*,\s*int\s+Y\s*,\s*int\s+cx\s*,\s*int\s+cy\s*,\s*uint\s+uFlags\s*\)',
        "FindWindowW": r'extern\s+IntPtr\s+FindWindowW\s*\(\s*string\s+lpClassName\s*,\s*string\s+lpWindowName\s*\)',
        "EnumWindows": r'extern\s+bool\s+EnumWindows\s*\(\s*EnumWindowsProc\s+lpEnumFunc\s*,\s*IntPtr\s+lParam\s*\)',
        "IsZoomed": r'extern\s+bool\s+IsZoomed\s*\(\s*IntPtr\s+hWnd\s*\)',
        "ShowWindow": r'extern\s+bool\s+ShowWindow\s*\(\s*IntPtr\s+hWnd\s*,\s*int\s+nCmdShow\s*\)',
        "GetWindowRect": r'extern\s+bool\s+GetWindowRect\s*\(\s*IntPtr\s+hWnd\s*,\s*out\s+RECT\s+lpRect\s*\)',
        "SHAppBarMessage": r'extern\s+UIntPtr\s+SHAppBarMessage\s*\(\s*uint\s+dwMessage\s*,\s*ref\s+APPBARDATA\s+pData\s*\)',
        "SHQueryUserNotificationState": r'extern\s+int\s+SHQueryUserNotificationState\s*\(\s*out\s+int\s+pState\s*\)',
        "Shell_NotifyIconW": r'extern\s+bool\s+Shell_NotifyIconW\s*\(\s*uint\s+dwMessage\s*,\s*ref\s+NOTIFYICONDATAW\s+lpData\s*\)',
        "GetDpiForSystem": r'extern\s+uint\s+GetDpiForSystem\s*\(\s*\)',
        "GetDpiForMonitor": r'extern\s+int\s+GetDpiForMonitor\s*\(\s*IntPtr\s+hmonitor\s*,\s*int\s+dpiType\s*,\s*out\s+uint\s+dpiX\s*,\s*out\s+uint\s+dpiY\s*\)',
        "SetProcessDpiAwarenessContext": r'extern\s+bool\s+SetProcessDpiAwarenessContext\s*\(\s*IntPtr\s+dpiContext\s*\)',
        "DwmGetWindowAttribute": r'extern\s+int\s+DwmGetWindowAttribute\s*\(\s*IntPtr\s+hwnd\s*,\s*uint\s+dwAttribute\s*,\s*out\s+int\s+pvAttribute\s*,\s*int\s+cbAttribute\s*\)',
        "CreateMutexW": r'extern\s+IntPtr\s+CreateMutexW\s*\(\s*IntPtr\s+lpMutexAttributes\s*,\s*bool\s+bInitialOwner\s*,\s*string\s+lpName\s*\)',
        "OpenMutexW": r'extern\s+IntPtr\s+OpenMutexW\s*\(\s*uint\s+dwDesiredAccess\s*,\s*bool\s+bInheritHandle\s*,\s*string\s+lpName\s*\)',
        "CreateEventW": r'extern\s+IntPtr\s+CreateEventW\s*\(\s*IntPtr\s+lpEventAttributes\s*,\s*bool\s+bManualReset\s*,\s*bool\s+bInitialState\s*,\s*string\s+lpName\s*\)',
        "MsgWaitForMultipleObjectsEx": r'extern\s+uint\s+MsgWaitForMultipleObjectsEx\s*\(\s*uint\s+nCount\s*,\s*IntPtr\[\]\s+pHandles\s*,\s*uint\s+dwMilliseconds\s*,\s*uint\s+dwWakeMask\s*,\s*uint\s+dwFlags\s*\)',
        "RegisterClassExW": r'extern\s+ushort\s+RegisterClassExW\s*\(\s*ref\s+WNDCLASSEXW\s+lpwcx\s*\)',
        "CreateWindowExW": r'extern\s+IntPtr\s+CreateWindowExW\s*\(\s*uint\s+dwExStyle\s*,\s*string\s+lpClassName\s*,\s*string\s+lpWindowName\s*,\s*uint\s+dwStyle\s*,\s*int\s+x\s*,\s*int\s+y\s*,\s*int\s+nWidth\s*,\s*int\s+nHeight\s*,\s*IntPtr\s+hWndParent\s*,\s*IntPtr\s+hMenu\s*,\s*IntPtr\s+hInstance\s*,\s*IntPtr\s+lpParam\s*\)',
    }
    for name, pattern in required.items():
        chk.check(re.search(pattern, src) is not None, f"{path.name}: P/Invoke signature {name}")

    # Struct definitions
    for struct_name in ("RECT", "POINT", "MONITORINFOEXW", "APPBARDATA", "NOTIFYICONDATAW", "WNDCLASSEXW", "MSG"):
        chk.check(re.search(r'struct\s+' + struct_name + r'\b', src) is not None,
                  f"{path.name}: struct {struct_name} defined")

    # Feature checks
    feature_checks = [
        ("three modes smart/workarea-only/off", [r'MODE_SMART\s*=\s*2', r'MODE_WORKAREA_ONLY\s*=\s*1', r'MODE_OFF\s*=\s*0', r'"smart"', r'"workarea-only"', r'"off"']),
        ("CLI flags --mode/--inset/--top-inset/--monitor/--once/--daemon/--restore/--status/--resize-taskbar",
         [r'"--mode"', r'"--inset"', r'"--top-inset"', r'"--monitor"', r'"--once"', r'"--daemon"', r'"--restore"', r'"--status"',
          r'"--resize-taskbar"', r'"--no-resize-taskbar"']),
        ("default safe mode workarea-only + ResizeTaskbar OFF by default",
         [r'internal\s+int\s+Mode\s*=\s*Native\.MODE_WORKAREA_ONLY\s*;', r'internal\s+bool\s+ResizeTaskbar\s*=\s*false\s*;',
          r'cfg\.ResizeTaskbar\s*=\s*true', r'if\s*\(\s*!cfg\.ResizeTaskbar\s*\)\s*return\s+0\s*;']),
        ("v1.2.0 version string",
         [r'VERSION\s*=\s*"1\.2\.0"']),
        ("auto-scaled defaults: 32 px workarea-only + 36 px smart + 12 px smart top",
         [r'32\.0\s*\*\s*\(double\)longEdge\s*/\s*3000\.0', r'36\.0\s*\*\s*\(double\)longEdge\s*/\s*3000\.0',
          r'longEdge\s*=\s*3000', r'InsetPx\s*=\s*32',
          r'cfg\.Mode\s*==\s*Native\.MODE_SMART\s*&&\s*topInsetPx\s*==\s*0\s*\)\s*topInsetPx\s*=\s*12']),
        ("numeric 0/1/2 + string off/workarea-only/smart mode parsing (CLI --mode)",
         [r't\s*==\s*"smart"[^\n]*\|\|\s*t\s*==\s*"2"',
          r't\s*==\s*"workarea-only"[^\n]*\|\|\s*t\s*==\s*"1"',
          r't\s*==\s*"off"[^\n]*\|\|\s*t\s*==\s*"0"']),
        ("HKCU Mode accepts BOTH DWORD 0/1/2 and REG_SZ off/workarea-only/smart",
         [r'internal\s+static\s+int\s+ReadMode\s*\(\s*RegistryKey\s+key\s*,\s*string\s+name\s*,\s*int\s+defaultValue\s*\)',
          r'o\s+is\s+int', r'o\s+is\s+long', r'o\s+as\s+string', r'ParseMode\(s\)',
          r'c\.Mode\s*=\s*ReadMode\(k,\s*"Mode",\s*c\.Mode\)']),
        ("named event Local\\\\CaihongCornerGuard_Reload + legacy v1.1.0 event",
         [r'RELOAD_EVENT_NAME\s*=\s*"Local\\\\CaihongCornerGuard_Reload"',
          r'LEGACY_RELOAD_EVENT_NAME\s*=\s*"Local\\\\CaihongCornerGuardReloadEvent"',
          r'SignalNamedEvent\(Native\.RELOAD_EVENT_NAME\)',
          r'SignalNamedEvent\(Native\.LEGACY_RELOAD_EVENT_NAME\)']),
        ("default CLI action: --mode 0/off restores immediately; --mode 1/2 applies --once then reloads/spawns daemon",
         [r'wantRestore\s*\|\|\s*\(cfg\.Mode\s*==\s*Native\.MODE_OFF\s*&&\s*\(hasConfigOverride\s*\|\|\s*wantOnce\)\)',
          r'CornerGuardEngine\.ApplyOnce\(cfg,\s*out\s+summary\)',
          r'CornerGuardEngine\.IsDaemonRunning\(\)',
          r'CornerGuardEngine\.TryReloadDaemon\(1500\)',
          r'CornerGuardEngine\.SpawnDaemonProcess\(\)',
          r'internal\s+static\s+int\s+SpawnDaemonProcess\s*\(\s*\)',
          r'psi\.Arguments\s*=\s*"--daemon"',
          r'psi\.UseShellExecute\s*=\s*false', r'psi\.CreateNoWindow\s*=\s*true']),
        ("zero-flicker SetWindowPos maximized-window apply (wa +/- borderPad, SWP_FRAMECHANGED)",
         [r'SWP_FRAMECHANGED', r'SM_CXSIZEFRAME\s*=\s*32', r'SM_CXPADDEDBORDER\s*=\s*92', r'GetSystemMetrics',
          r's_NudgeTarget\.Left\s*=\s*desiredWork\.Left\s*-\s*borderPad',
          r's_NudgeTarget\.Top\s*=\s*desiredWork\.Top\s*-\s*borderPad',
          r's_NudgeTarget\.Right\s*=\s*desiredWork\.Right\s*\+\s*borderPad',
          r's_NudgeTarget\.Bottom\s*=\s*desiredWork\.Bottom\s*\+\s*borderPad',
          r'Native\.SetWindowPos\(hWnd,\s*IntPtr\.Zero,\s*s_NudgeTarget\.Left,\s*s_NudgeTarget\.Top,\s*s_NudgeTarget\.Width,\s*s_NudgeTarget\.Height,\s*flags\)',
          r'SWP_NOZORDER\s*\|\s*Native\.SWP_NOACTIVATE\s*\|\s*Native\.SWP_FRAMECHANGED',
          r'Native\.WM_SYSCOMMAND', r'Native\.SC_MAXIMIZE',
          r'nudged\s*=\s*NudgeMaximizedWindows\(mon,\s*safe\)']),
        ("timestamped log to C:\\\\WinCaihong\\\\CaihongCornerGuard.log on apply/restore/reload",
         [r'LOG_PATH\s*=\s*"C:\\\\WinCaihong\\\\CaihongCornerGuard\.log"',
          r'class\s+CornerLog', r'DateTime\.Now\.ToString\("yyyy-MM-dd HH:mm:ss\.fff"',
          r'new\s+FileStream\(Native\.LOG_PATH,\s*FileMode\.Append,\s*FileAccess\.Write,\s*FileShare\.ReadWrite\)',
          r'new\s+StreamWriter\(fs,\s*new\s+UTF8Encoding\(false\)\)',
          r'"APPLY mode=', r'CornerLog\.Write\("RESTORE ', r'"RELOAD event=',
          r'"DAEMON-START ', r'"CLI SPAWN ', r'"CLI NOTIFY ']),
        ("WorkArea safe insets via SPI_GETWORKAREA/SPI_SETWORKAREA + debounce >= 2000ms",
         [r'SPI_GETWORKAREA\s*=\s*0x0030', r'SPI_SETWORKAREA', r'SPIF_SENDCHANGE', r'WORKAREA_COOLDOWN_MS\s*=\s*2000',
          r'WORKAREA_BACKOFF_MAX_MS\s*=\s*30000', r'internal\s+static\s+bool\s+GetWorkArea\s*\(\s*out\s+Native\.RECT\s+rc\s*\)',
          r'SetWorkAreaChecked', r'unchecked\(now - m_LastWorkAreaFixTick\)', r'm_WorkAreaRetryBackoffMs > CornerGuardEngine\.WORKAREA_BACKOFF_MAX_MS',
          r'GetWorkArea\(out\s+live\)']),
        ("exponential backoff anti-loop in watchdog",
         [r'm_WorkAreaRetryBackoffMs\s*\*=\s*2', r'm_LastStateApplyTick', r'unchecked\(now - m_LastStateApplyTick\)', r'm_WorkAreaMismatchStreak\s*<\s*2\s*\)\s*return\s*;']),
        ("TaskbarAl=1 central alignment + opt-in TaskbarDa=0 widgets",
         [r'"TaskbarAl"', r'TaskbarAl\s*=\s*1', r'"TaskbarDa"', r'TaskbarDa\s*=\s*0', r'HideWidgets']),
        ("TaskbarAl=1 applied in both safe workarea-only and smart modes",
         [r'ApplyExplorerPreferences\(cfg,\s*out\s+prefNote\)', r'ApplyExplorerPreferences\(m_Cfg,\s*out\s+prefNote\)']),
        ("tracked Explorer preference backup/restore",
         [r'PrevTaskbarAl', r'PrevTaskbarDa', r'ChangedByUs', r'RestoreTrackedPrevValue', r'RestoreExplorerPreferences']),
        ("taskbar window SetWindowPos tracked + opt-in restore only",
         [r'HasResizedTaskbar', r'MarkTaskbarResized', r'"TaskbarResizedByUs"', r'restoreCfg\.ResizeTaskbar\s*=\s*taskbarWasResized']),
        ("fullscreen auto-bypass",
         [r'QUNS_RUNNING_D3D_FULL_SCREEN', r'SHQueryUserNotificationState', r'IsFullscreenAppActive', r'WS_CAPTION', r'AutoBypassFullscreen', r'EnterBypass', r'm_BypassActive']),
        ("auto-reposition maximized windows (one-shot only + cooldown)",
         [r'IsZoomed', r'SW_MAXIMIZE', r'DWMWA_CLOAKED', r'NudgeMaximizedWindows', r'EnumWindowsNudgeCallback',
          r'NUDGE_COOLDOWN_MS\s*=\s*2000', r's_LastNudgeTick', r'unchecked\(now - s_LastNudgeTick\)']),
        ("restore builds valid (0,0,fullW,fullH-taskbarH) RECT and logs exact Win32 error",
         [r'--restore', r'RestoreAll', r'BuildRestoreWorkArea', r'r\.Left\s*=\s*m\.Left', r'r\.Right\s*=\s*m\.Left \+ fullW',
          r'r\.Bottom\s*=\s*m\.Top \+ fullH - taskbarH', r'Marshal\.GetLastWin32Error', r'FormatWin32Error', r'Win32Exception',
          r'workAreaRestored=', r'userInteractive=', r'Environment\.UserInteractive', r'NIM_DELETE', r'StopDaemonAndWait']),
        ("registry config root",
         [r'REG_ROOT\s*=\s*"Software\\\\CaihongWoA\\\\CornerGuard"', r'REG_EXPLORER_ADV\s*=\s*"Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Explorer\\\\Advanced"']),
        ("daemon + tray icon + watchdog",
         [r'Shell_NotifyIconW', r'NIM_ADD', r'NIM_SETVERSION', r'TrayIconHost', r'MsgWaitForMultipleObjectsEx', r'WatchdogStep', r'DaemonWndProc']),
        ("ignore self SPI_SETWORKAREA broadcast",
         [r'wp\s*!=\s*\(long\)Native\.SPI_SETWORKAREA', r'WM_SETTINGCHANGE']),
        ("WS_POPUP cast survives csc /noconfig",
         [r'unchecked\(\(uint\)Native\.WS_POPUP\)']),
    ]
    for label, patterns in feature_checks:
        missing = [p for p in patterns if re.search(p, src) is None]
        chk.check(len(missing) == 0, f"{path.name}: {label}", f"missing {missing}" if missing else "")

    # Anti-loop structural invariants (live silicon fix)
    chk.check(re.search(r'\b(?:ABM_NEW|ABM_REMOVE|ABM_QUERYPOS|ABM_SETPOS)\b', src) is None,
              f"{path.name}: zero AppBar registration (no ABM_NEW/REMOVE/QUERYPOS/SETPOS)")
    chk.check("AppBarManager" not in src,
              f"{path.name}: AppBarManager removed (zero hidden popup AppBars)")
    abm_used = sorted(set(re.findall(r'\bABM_[A-Z]+\b', src)))
    chk.check(abm_used == ["ABM_GETSTATE", "ABM_GETTASKBARPOS"],
              f"{path.name}: only read-only ABM queries (GETSTATE/GETTASKBARPOS)", f"found {abm_used}")

    sync_start = src.find("internal static int SyncAllTaskbars")
    sync_end = src.find("internal static bool HasResizedTaskbar", sync_start)
    sync_src = src[sync_start:sync_end] if sync_start >= 0 and sync_end > sync_start else ""
    gate_pos = sync_src.find("if (!cfg.ResizeTaskbar) return 0;")
    setpos_pos = sync_src.find("SetWindowPos")
    chk.check(gate_pos >= 0 and setpos_pos > gate_pos,
              f"{path.name}: SyncAllTaskbars gates SetWindowPos behind ResizeTaskbar opt-in")

    watchdog_start = src.find("private void WatchdogStep()")
    watchdog_end = src.find("private void HandleMenuCommand", watchdog_start)
    watchdog_src = src[watchdog_start:watchdog_end] if watchdog_start >= 0 and watchdog_end > watchdog_start else ""
    chk.check(len(watchdog_src) > 800, f"{path.name}: WatchdogStep body located")
    for forbidden_call in ("SetWindowPos", "SyncAllTaskbars", "NudgeMaximizedWindows", "SHAppBarMessage", "ShowWindow", "ApplyAppBars"):
        chk.check(forbidden_call not in watchdog_src,
                  f"{path.name}: WatchdogStep never calls {forbidden_call}")
    chk.check("ApplyState(false)" in watchdog_src,
              f"{path.name}: WatchdogStep re-applies without nudging windows")

    # v1.2.0 structural invariants: zero-flicker SetWindowPos maximize nudge + immediate default action
    nudge_start = src.find("private static bool EnumWindowsNudgeCallback")
    nudge_end = src.find("internal static void ApplyNaturalWorkArea", nudge_start)
    nudge_src = src[nudge_start:nudge_end] if nudge_start >= 0 and nudge_end > nudge_start else ""
    chk.check(len(nudge_src) > 500, f"{path.name}: EnumWindowsNudgeCallback body located")
    nudge_setpos = nudge_src.find("SetWindowPos")
    nudge_showwin = nudge_src.find("ShowWindow")
    chk.check(nudge_setpos >= 0 and (nudge_showwin < 0 or nudge_setpos < nudge_showwin),
              f"{path.name}: zero-flicker SetWindowPos is primary nudge (ShowWindow only fallback)")
    chk.check("Native.SW_RESTORE" not in src and "SC_RESTORE" not in src,
              f"{path.name}: no synchronous restore/maximize cycle (avoids maximize flicker)")
    chk.check(re.search(r'if\s*\(\s*!moved\s*\)\s*Native\.ShowWindow\(hWnd,\s*Native\.SW_MAXIMIZE\)', nudge_src) is not None,
              f"{path.name}: SW_MAXIMIZE only as last-resort fallback when SetWindowPos fails")

    apply_start = src.find("internal static bool ApplyOnce")
    apply_end = src.find("internal static bool RestoreAll", apply_start)
    apply_src = src[apply_start:apply_end] if apply_start >= 0 and apply_end > apply_start else ""
    chk.check(re.search(r'if\s*\(\s*mon\.IsPrimary\s*\)\s*\{\s*nudged\s*=\s*NudgeMaximizedWindows\(mon,\s*safe\);\s*examined\s*=\s*LastNudgeExamined;', apply_src) is not None,
              f"{path.name}: ApplyOnce nudges maximized windows immediately on every apply (not only when WorkArea changed)")

    default_idx = src.find("v1.2.0 default action for --mode / --inset")
    tail = src[default_idx:] if default_idx >= 0 else ""
    apply_pos = tail.find("CornerGuardEngine.ApplyOnce(cfg, out summary)")
    notify_pos = tail.find("CornerGuardEngine.TryReloadDaemon(1500)")
    spawn_pos = tail.find("CornerGuardEngine.SpawnDaemonProcess()")
    chk.check(default_idx >= 0 and apply_pos >= 0 and notify_pos > apply_pos and spawn_pos > apply_pos,
              f"{path.name}: CLI default action applies immediately before daemon notify (Reload) or spawn")
    chk.check('"CLI SPAWN daemon --daemon pid="' in src,
              f"{path.name}: CLI logs detached daemon spawn pid")

    # Braces in code-only blanked string should not hide 'class' definitions
    for cls in ("Native", "CornerConfig", "CornerGuardEngine", "TrayIconHost", "CornerGuardDaemon", "Program"):
        chk.check(re.search(r'class\s+' + cls + r'\b', src) is not None, f"{path.name}: class {cls} present")


def verify_ps1(chk: Checker, path: Path) -> None:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return
    src = read_text(path)
    code_only, brackets = strip_powershell_literals(src)

    non_ascii = [(idx + 1, ch) for idx, ch in enumerate(src) if ord(ch) > 127]
    chk.check(len(non_ascii) == 0, f"{path.name}: pure ASCII source", f"{len(non_ascii)} non-ASCII chars")

    # PowerShell 7-only constructs (not compatible with PS 5.1)
    ps7_forbidden = [
        (r'\?\?', 'null-coalescing (??)'),
        (r'\?\.', 'null-conditional (?.)'),
        (r'&&', 'pipeline chain (&&)'),
        (r'\|\|', 'pipeline chain (||)'),
    ]
    for pat, label in ps7_forbidden:
        if re.search(pat, src):
            chk.check(False, f"{path.name}: no {label}")
        else:
            chk.check(True, f"{path.name}: no {label}")

    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets", err)

    required = {
        "CmdletBinding + param block": r'\[CmdletBinding\(\)\]\s*param\s*\(',
        "Mode default workarea-only + Inset/TopInset params": r'\[string\]\$Mode\s*=\s*\'workarea-only\'[\s\S]*?\[int\]\$Inset\s*=\s*-1[\s\S]*?\[int\]\$TopInset\s*=\s*-1',
        "ResizeTaskbar opt-in switch -> --resize-taskbar only when set": r'\[switch\]\$ResizeTaskbar[\s\S]*?if\s*\(\$ResizeTaskbar\)\s*\{[\s\S]*?\$cfgArgs\.Add\(\'--resize-taskbar\'\)',
        "Once/NoStartup/Restore/Uninstall/Status switches": r'\[switch\]\$Once[\s\S]*?\[switch\]\$NoStartup[\s\S]*?\[switch\]\$Restore[\s\S]*?\[switch\]\$Uninstall[\s\S]*?\[switch\]\$Status',
        "csc.exe discovery (Framework64/Framework/FrameworkArm64)": r'Framework64\\v4\.0\.30319\\csc\.exe[\s\S]*?Framework\\v4\.0\.30319\\csc\.exe',
        "legacy compiler flags /noconfig /target:exe /optimize+ /r:System.dll": r'/noconfig[\s\S]*?/nologo[\s\S]*?/target:exe[\s\S]*?/optimize\+[\s\S]*?/r:System\.dll',
        "compiles CaihongCornerGuard.cs": r'CaihongCornerGuard\.cs',
        "checks compile exit code": r'\$LASTEXITCODE',
        "HKCU Run hidden logon launcher": r'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Run[\s\S]*?wscript\.exe',
        "starts hidden daemon": r'Start-Process\s+-FilePath\s+\$exePath\s+-ArgumentList\s+@\(\'--daemon\'\)\s+-WindowStyle\s+Hidden',
        "applies once configured args": r'--once',
        "restore/uninstall/status actions": r'--restore[\s\S]*?--status',
        "VBS hidden wrapper here-string": r"@'\s*\r?\nSet fso = CreateObject",
        "idempotent HKCU config/restore": r'--mode[\s\S]*?--inset[\s\S]*?--top-inset[\s\S]*?--monitor',
        "v1.2.0 header + numeric -Mode 0/1/2 accepted": r"CaihongCornerGuard v1\.2\.0[\s\S]*?ValidateSet\('smart',\s*'workarea-only',\s*'off',\s*'0',\s*'1',\s*'2'\)",
        "normalizes numeric modes 0=off / 1=workarea-only / 2=smart": r"switch\s*\(\$Mode\)\s*\{[\s\S]*?'0'\s*\{\s*\$Mode\s*=\s*'off'\s*\}[\s\S]*?'1'\s*\{\s*\$Mode\s*=\s*'workarea-only'\s*\}[\s\S]*?'2'\s*\{\s*\$Mode\s*=\s*'smart'\s*\}",
        "documents Control Center numeric CLI (--mode <0|1|2> --inset <px>)": r'--mode\s+<0\|1\|2>\s+--inset\s+<px>',
        "documents v1.2.0 log path": r'C:\\WinCaihong\\CaihongCornerGuard\.log',
        "default install dir C:\\WinCaihong (matches Control Center CLI path)": r"\[string\]\$InstallDir\s*=\s*'C:\\WinCaihong'",
        "stops old running daemon (--restore + Stop-Process) before csc overwrite": r"function Stop-RunningCornerGuard[\s\S]*?--restore[\s\S]*?Get-Process -Name 'CaihongCornerGuard'[\s\S]*?Stop-Process -Id \$p\.Id -Force",
        "calls Stop-RunningCornerGuard before compiling": r"Stop-RunningCornerGuard\s*\r?\n[\s\S]*?\$cscArgs\s*=\s*@\(",
    }
    for label, pat in required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: {label}")

    # ensure no force-kill explorer
    chk.check(re.search(r'Stop-Process\s+.*explorer', src, re.IGNORECASE) is None,
              f"{path.name}: never force-kills explorer.exe")


def verify_design_doc(chk: Checker, path: Path) -> None:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return
    src = read_text(path)
    chk.check(len(src) > 4000, f"{path.name}: substantial design document ({len(src)} bytes)")
    keywords = [
        ("panel geometry 3000x2120", [r'3000', r'2120']),
        ("safe viewport 2944x2064 pad 28", [r'2944', r'2064', r'PAD_X\s*=\s*28', r'PAD_Y\s*=\s*28']),
        ("alternate 2944x2120", [r'2944\s*x\s*2120']),
        ("4-slice table 722/750 widths & 1472 pair split", [r'722', r'1472', r'0x081002D2', r'0x081002EE', r'0x08100B80', r'11776']),
        ("SSPP register offsets", [r'SRC_XY', r'SRC_SIZE', r'OUT_XY', r'OUT_SIZE', r'SRC_IMG_SIZE', r'SRC_YSTRIDE0', r'SRC_OP_MODE', r'PE_C0_REQ', r'QSEED_SRC_Y_RGB']),
        ("LM / CTL / border / DSC unchanged", [r'LM_OUT_SIZE', r'LM_OP_MODE', r'LM_BORDER_COLOR', r'BORDER_OUT', r'CTL_LAYER', r'A740_D10_SLICE_SZ', r'DSC']),
        ("MPO integration", [r'a740_d10_build_plan_ex', r'd10_req_geom', r'dst_x\s*\+=\s*28']),
        ("cursor integration", [r'a740_cursor_plan', r'1472\s*\+\s*28\s*=\s*1500', r'dx\s*\+=\s*28']),
        ("touch coordinate mapping", [r'CaihongTouch', r'29439', r'20639', r'raw_y', r'21199\s*-\s*.*raw_x', r'280']),
        ("registry opt-in + roadmap + comparison", [r'EnableDpu10SafeViewport', r'SafeViewportPadX', r'SafeViewportPadY', r'CaihongCornerGuard', r'144\s*Hz', r'Roadmap']),
    ]
    for label, patterns in keywords:
        missing = [p for p in patterns if re.search(p, src) is None]
        chk.check(len(missing) == 0, f"{path.name}: {label}", f"missing {missing}" if missing else "")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify CaihongCornerGuard C#/PS1 and DPU10 safe viewport design doc")
    default_root = Path(__file__).resolve().parents[2]
    parser.add_argument("--root", default=str(default_root), help="Repository root (SharkyWoA-caihong)")
    parser.add_argument("--design-doc", default="/tmp/corner_safe_viewport_design.md", help="Design doc path")
    args = parser.parse_args()

    root = Path(args.root)
    cs_path = root / "tools" / "DailyPolish" / "CaihongCornerGuard.cs"
    ps1_path = root / "tools" / "DailyPolish" / "InstallCornerGuard.ps1"
    design_path = Path(args.design_doc)

    chk = Checker()
    verify_csharp(chk, cs_path)
    verify_ps1(chk, ps1_path)
    verify_design_doc(chk, design_path)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())